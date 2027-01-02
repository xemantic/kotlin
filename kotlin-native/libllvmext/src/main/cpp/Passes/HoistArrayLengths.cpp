// Copyright 2010-2026 JetBrains s.r.o. and Kotlin Programming Language
// contributors. Use of this source code is governed by the Apache 2.0 license
// that can be found in the license/LICENSE.txt file.

#include "HoistArrayLengths.h"

#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/Analysis/LoopInfo.h"
#include "llvm/Analysis/ValueTracking.h"
#include "llvm/IR/Dominators.h"
#include "llvm/IR/InstrTypes.h"
#include "llvm/IR/Instructions.h"
#include "llvm/Transforms/Utils/LoopSimplify.h"

using namespace llvm;
using namespace llvm::kotlin;

#define DEBUG_TYPE "kotlin-hoist-array-lengths"

static constexpr StringRef SafepointPrefix = "Kotlin_mm_safePoint";
static constexpr StringRef ThrowName = "ThrowArrayIndexOutOfBoundsException";
static constexpr StringRef ArrayHeaderTypeName = "_ZTS11ArrayHeader";

/// Whether this loads `ArrayHeader::count_`, which never changes once there is
/// a reference to the array. Its type is known from TBAA: the first field is
/// the `TypeInfo`, which can change.
static bool isArrayLength(const LoadInst &Load) {
  if (!Load.isSimple() || !Load.getType()->isIntegerTy(32))
    return false;
  auto *Tag = Load.getMetadata(LLVMContext::MD_tbaa);
  if (!Tag || Tag->getNumOperands() < 3)
    return false;
  auto *Base = dyn_cast<MDNode>(Tag->getOperand(0));
  auto *Offset = mdconst::dyn_extract<ConstantInt>(Tag->getOperand(2));
  if (!Base || Base->getNumOperands() == 0 || !Offset || Offset->isZero())
    return false;
  auto *Name = dyn_cast<MDString>(Base->getOperand(0));
  return Name && Name->getString() == ArrayHeaderTypeName;
}

static bool isCallTo(const Instruction &I, StringRef Prefix) {
  auto *Call = dyn_cast<CallBase>(&I);
  return Call && Call->getCalledOperand()->getName().starts_with(Prefix);
}

/// Whether the block does nothing but throw `ArrayIndexOutOfBoundsException`.
static bool isRangeCheckFailure(const BasicBlock &BB) {
  for (auto &I : BB)
    if (isCallTo(I, ThrowName))
      return true;
    else if (!isa<PHINode>(I) && !I.isDebugOrPseudoInst())
      return false;
  return false;
}

/// Whether each iteration reaches the load, unless a range check fails before
/// it. Then nothing that the type of the pointer depends on is checked inside
/// of the loop, so the pointer is a valid array before the loop, too.
static bool isReachedByEachIteration(const LoadInst &Load, const Loop &L) {
  auto *Header = L.getHeader();
  auto *Target = Load.getParent();
  SmallPtrSet<const BasicBlock *, 16> Before{Target};
  SmallVector<const BasicBlock *> Worklist{Target};
  while (!Worklist.empty()) {
    auto *BB = Worklist.pop_back_val();
    if (BB == Header)
      continue;
    for (auto *Pred : predecessors(BB)) {
      if (!L.contains(Pred))
        return false;
      if (Before.insert(Pred).second)
        Worklist.push_back(Pred);
    }
  }
  for (auto *BB : Before) {
    for (auto &I : *BB) {
      if (&I == &Load)
        break;
      if (!I.isTerminator() && !isCallTo(I, SafepointPrefix) &&
          !isGuaranteedToTransferExecutionToSuccessor(&I))
        return false;
    }
    if (BB == Target)
      continue;
    auto *Terminator = BB->getTerminator();
    if (!isa<BranchInst>(Terminator) && !isa<SwitchInst>(Terminator))
      return false;
    for (auto *Successor : successors(BB))
      if (!Before.contains(Successor) && !isRangeCheckFailure(*Successor))
        return false;
  }
  return true;
}

PreservedAnalyses HoistArrayLengthsPass::run(Function &F,
                                             FunctionAnalysisManager &AM) {
  if (F.hasOptNone())
    return PreservedAnalyses::all();
  auto &LI = AM.getResult<LoopAnalysis>(F);
  auto &DT = AM.getResult<DominatorTreeAnalysis>(F);

  bool Changed = false;
  for (auto *L : LI.getLoopsInPreorder()) {
    if (!L->isInnermost())
      continue;
    SmallVector<LoadInst *> Loads;
    for (auto *BB : L->blocks())
      for (auto &I : *BB)
        if (auto *Load = dyn_cast<LoadInst>(&I))
          if (isArrayLength(*Load) && isReachedByEachIteration(*Load, *L))
            Loads.push_back(Load);
    if (Loads.empty())
      continue;
    Changed |= simplifyLoop(L, &DT, &LI, nullptr, nullptr, nullptr,
                            /*PreserveLCSSA=*/false);
    auto *Preheader = L->getLoopPreheader();
    if (!Preheader || !L->isInnermost())
      continue;
    for (auto *Load : Loads) {
      // Moves the address out of the loop if that is possible.
      if (!L->contains(Load) ||
          !L->makeLoopInvariant(Load->getPointerOperand(), Changed,
                                Preheader->getTerminator()))
        continue;
      Load->moveBefore(Preheader->getTerminator()->getIterator());
      // The rest of the metadata might be valid only where the load was.
      Load->dropUnknownNonDebugMetadata({LLVMContext::MD_tbaa});
      Changed = true;
    }
  }
  return Changed ? PreservedAnalyses::none() : PreservedAnalyses::all();
}
