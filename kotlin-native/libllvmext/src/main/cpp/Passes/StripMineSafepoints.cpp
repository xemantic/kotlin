// Copyright 2010-2026 JetBrains s.r.o. and Kotlin Programming Language
// contributors. Use of this source code is governed by the Apache 2.0 license
// that can be found in the license/LICENSE.txt file.

#include "StripMineSafepoints.h"

#include "llvm/ADT/SmallVector.h"
#include "llvm/ADT/Statistic.h"
#include "llvm/Analysis/LoopInfo.h"
#include "llvm/Analysis/ScalarEvolution.h"
#include "llvm/IR/Dominators.h"
#include "llvm/IR/IRBuilder.h"
#include "llvm/IR/InstrTypes.h"
#include "llvm/IR/IntrinsicInst.h"
#include "llvm/IR/Module.h"
#include "llvm/Transforms/Utils/Cloning.h"
#include "llvm/Transforms/Utils/LoopSimplify.h"
#include "llvm/Transforms/Utils/ModuleUtils.h"

using namespace llvm;
using namespace llvm::kotlin;

#define DEBUG_TYPE "kotlin-strip-mine-sp"

STATISTIC(NumLoops, "Number of loops with safepoints");
STATISTIC(NumRemoved, "Number of short loops that need no safepoint");
STATISTIC(NumStripMined, "Number of loops with a safepoint moved outside");

static constexpr StringRef LoopSafepointName =
    "Kotlin_mm_safePointWhileLoopBody";
static constexpr StringRef PrologueSafepointName =
    "Kotlin_mm_safePointFunctionPrologue";

/// GC waits for this much between two safepoints. It is mostly microseconds,
/// but some tens of these if every iteration misses the cache. With less, the
/// outer loop starts to cost something.
static constexpr unsigned MaxInstructions = 16 * 1024;
static constexpr unsigned MaxIterations = 256;
static constexpr unsigned MinIterations = 32;

static CallBase *asCallTo(Instruction &I, StringRef Name) {
  auto *Call = dyn_cast<CallBase>(&I);
  return Call && Call->getCalledOperand()->getName() == Name ? Call : nullptr;
}

/// Whether the time the instruction takes is limited.
static bool isShort(const Instruction &I) {
  auto *Call = dyn_cast<CallBase>(&I);
  if (!Call)
    return true;
  if (auto *Mem = dyn_cast<AnyMemIntrinsic>(Call)) {
    auto *Length = dyn_cast<ConstantInt>(Mem->getLength());
    return Length && Length->getValue().ule(256);
  }
  return isa<IntrinsicInst>(Call);
}

/// Makes the loop leave for a new outer loop, which has the safepoint, after
/// `Iterations`.
static void stripMine(Loop &L, CallBase *Safepoint, unsigned Iterations) {
  auto *Header = L.getHeader();
  auto *Preheader = L.getLoopPreheader();
  auto *Latch = L.getLoopLatch();
  auto *F = Header->getParent();
  auto &C = F->getContext();
  auto Loc = Safepoint->getDebugLoc();

  // Preheader -> OuterHeader -> Header -> ... -> Latch -> Check -> Header
  //                  ^------------- OuterLatch <------------|
  auto *OuterHeader = BasicBlock::Create(C, "strip", F, Header);
  auto *Check =
      BasicBlock::Create(C, "strip.check", F, Latch->getNextNode());
  auto *OuterLatch =
      BasicBlock::Create(C, "strip.safepoint", F, Check->getNextNode());

  IRBuilder<> Outer(OuterHeader);
  for (auto &Phi : Header->phis()) {
    auto *OuterPhi = Outer.CreatePHI(Phi.getType(), 2, Phi.getName());
    OuterPhi->addIncoming(Phi.getIncomingValueForBlock(Preheader), Preheader);
    OuterPhi->addIncoming(Phi.getIncomingValueForBlock(Latch), OuterLatch);
    Phi.setIncomingValueForBlock(Preheader, OuterPhi);
    Phi.replaceIncomingBlockWith(Preheader, OuterHeader);
    Phi.replaceIncomingBlockWith(Latch, Check);
  }
  Outer.CreateBr(Header)->setDebugLoc(Loc);
  Preheader->getTerminator()->replaceSuccessorWith(Header, OuterHeader);

  IRBuilder<> Inner(Header, Header->begin());
  auto *Count = Inner.CreatePHI(Inner.getInt32Ty(), 2, "strip.count");
  IRBuilder<> AtCheck(Check);
  AtCheck.SetCurrentDebugLocation(Loc);
  auto *Next = AtCheck.CreateAdd(Count, AtCheck.getInt32(1), "strip.next",
                                 /*HasNUW=*/true, /*HasNSW=*/true);
  Count->addIncoming(Inner.getInt32(0), OuterHeader);
  Count->addIncoming(Next, Check);
  auto *Latching = Latch->getTerminator();
  auto *Metadata = Latching->getMetadata(LLVMContext::MD_loop);
  Latching->setMetadata(LLVMContext::MD_loop, nullptr);
  Latching->replaceSuccessorWith(Header, Check);
  auto *Branch = AtCheck.CreateCondBr(
      AtCheck.CreateICmpEQ(Next, AtCheck.getInt32(Iterations)), OuterLatch,
      Header);
  Branch->setMetadata(LLVMContext::MD_loop, Metadata);

  IRBuilder<> AtOuterLatch(OuterLatch);
  AtOuterLatch.SetCurrentDebugLocation(Loc);
  Safepoint->moveBefore(*OuterLatch, OuterLatch->end());
  AtOuterLatch.CreateBr(OuterHeader);
}

PreservedAnalyses StripMineSafepointsPass::run(Function &F,
                                               FunctionAnalysisManager &AM) {
  auto *Callee = F.getParent()->getFunction(LoopSafepointName);
  if (!Callee || &F == Callee || F.hasOptNone())
    return PreservedAnalyses::all();
  bool HasSafepoint = any_of(Callee->users(), [&](User *U) {
    auto *I = dyn_cast<Instruction>(U);
    return I && I->getFunction() == &F && asCallTo(*I, LoopSafepointName);
  });
  if (!HasSafepoint)
    return PreservedAnalyses::all();

  auto &DT = AM.getResult<DominatorTreeAnalysis>(F);
  auto &LI = AM.getResult<LoopAnalysis>(F);
  auto &SE = AM.getResult<ScalarEvolutionAnalysis>(F);

  struct Candidate {
    Loop *L;
    SmallVector<CallBase *> Safepoints;
    unsigned Iterations;
    bool IsShort;
  };
  SmallVector<Candidate> Candidates;
  bool Changed = false;
  for (auto *L : LI.getLoopsInPreorder()) {
    if (!L->isInnermost())
      continue;
    // Inlined functions leave the safepoints of their prologues, which are there
    // for recursion. A loop that calls nothing needs just one safepoint.
    SmallVector<CallBase *> Safepoints, Prologues;
    unsigned Size = 0;
    bool AllShort = true;
    for (auto *BB : L->blocks()) {
      for (auto &I : *BB) {
        ++Size;
        if (auto *Call = asCallTo(I, LoopSafepointName))
          Safepoints.push_back(Call);
        else if (auto *Call = asCallTo(I, PrologueSafepointName))
          Prologues.push_back(Call);
        else
          AllShort &= isShort(I);
      }
    }
    if (Safepoints.empty())
      continue;
    ++NumLoops;
    unsigned Iterations = std::min(MaxIterations, MaxInstructions / Size);
    if (!AllShort || Iterations < MinIterations)
      continue;
    Safepoints.append(Prologues);
    // Before the loop changes.
    unsigned MaxTripCount = SE.getSmallConstantMaxTripCount(L);
    Candidates.push_back({L, std::move(Safepoints), Iterations,
                          MaxTripCount && MaxTripCount <= Iterations});
  }
  // First all of these, as the analyses are not updated after that.
  for (auto &Loop : Candidates)
    if (!Loop.IsShort)
      Changed |= simplifyLoop(Loop.L, &DT, &LI, &SE, nullptr, nullptr,
                              /*PreserveLCSSA=*/false);
  // Simplification can split a loop into nested ones.
  erase_if(Candidates, [](Candidate &Loop) {
    return !Loop.IsShort &&
           (!Loop.L->isLoopSimplifyForm() || !Loop.L->isInnermost() ||
            any_of(Loop.Safepoints, [&](CallBase *Call) {
              return !Loop.L->contains(Call);
            }));
  });
  for (auto &[L, Safepoints, Iterations, IsShort] : Candidates) {
    for (auto *Call : drop_begin(Safepoints))
      Call->eraseFromParent();
    Changed = true;
    if (IsShort) {
      Safepoints.front()->eraseFromParent();
      ++NumRemoved;
    } else {
      stripMine(*L, Safepoints.front(), Iterations);
      ++NumStripMined;
    }
  }
  return Changed ? PreservedAnalyses::none() : PreservedAnalyses::all();
}

PreservedAnalyses KeepLoopSafepointsPass::run(Module &M,
                                              ModuleAnalysisManager &AM) {
  auto *F = M.getFunction(LoopSafepointName);
  if (!F || F->isDeclaration())
    return PreservedAnalyses::all();
  F->removeFnAttr(Attribute::AlwaysInline);
  F->removeFnAttr(Attribute::InlineHint);
  F->addFnAttr(Attribute::NoInline);
  // Interprocedural optimizations may not change the signature.
  appendToCompilerUsed(M, {F});
  return PreservedAnalyses::none();
}

PreservedAnalyses InlineLoopSafepointsPass::run(Module &M,
                                                ModuleAnalysisManager &AM) {
#ifndef NDEBUG
  errs() << "loops with safepoints " << NumLoops.getValue() << ", removed "
         << NumRemoved.getValue() << ", strip-mined "
         << NumStripMined.getValue() << "\n";
#endif
  auto *F = M.getFunction(LoopSafepointName);
  if (!F || F->isDeclaration())
    return PreservedAnalyses::all();
  removeFromUsedLists(
      M, [&](Constant *C) { return C->stripPointerCasts() == F; });
  F->removeFnAttr(Attribute::NoInline);
  SmallVector<CallBase *> Calls;
  for (auto *U : F->users())
    if (auto *Call = dyn_cast<CallBase>(U))
      if (Call->getCalledOperand() == F && Call->getFunction() != F)
        Calls.push_back(Call);
  for (auto *Call : Calls) {
    InlineFunctionInfo IFI;
    InlineFunction(*Call, IFI);
  }
  return PreservedAnalyses::none();
}
