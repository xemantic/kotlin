// Copyright 2010-2026 JetBrains s.r.o. and Kotlin Programming Language
// contributors. Use of this source code is governed by the Apache 2.0 license
// that can be found in the license/LICENSE.txt file.

#include "RemoveShortInteropSwitches.h"

#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/ADT/Statistic.h"
#include "llvm/Analysis/CFG.h"
#include "llvm/IR/InstIterator.h"
#include "llvm/IR/InstrTypes.h"
#include "llvm/IR/IntrinsicInst.h"
#include "llvm/IR/Module.h"
#include "llvm/Transforms/Utils/Local.h"

using namespace llvm;
using namespace llvm::kotlin;

#define DEBUG_TYPE "kotlin-remove-short-interop-switches"

STATISTIC(NumRemoved, "Number of interop calls that need no state switches");

static constexpr StringRef SwitchToNativeName =
    "Kotlin_mm_switchThreadStateNative";
static constexpr StringRef SwitchToRunnableName =
    "Kotlin_mm_switchThreadStateRunnable";
/// Variables of cinterop, each with the address of the C function to call.
static constexpr StringRef FunctionPointerPrefix = "knifunptr_";

static constexpr unsigned MaxInstructions = 64;
static constexpr uint64_t MaxBytes = 1024;

static Function *getCallee(const CallBase &Call) {
  if (auto *F = Call.getCalledFunction())
    return F;
  auto *Load = dyn_cast<LoadInst>(Call.getCalledOperand());
  if (!Load)
    return nullptr;
  auto *Pointer = dyn_cast<GlobalVariable>(Load->getPointerOperand());
  if (!Pointer || !Pointer->getName().starts_with(FunctionPointerPrefix) ||
      !Pointer->hasInitializer())
    return nullptr;
  // Generated code only reads it.
  if (!all_of(Pointer->users(), [](User *U) { return isa<LoadInst>(U); }))
    return nullptr;
  auto *F = dyn_cast<Function>(Pointer->getInitializer());
  return F && F->getFunctionType() == Call.getFunctionType() ? F : nullptr;
}

static bool isShortIntrinsic(const IntrinsicInst &I) {
  if (I.isAssumeLikeIntrinsic())
    return true;
  if (auto *Mem = dyn_cast<MemIntrinsic>(&I)) {
    auto *Length = dyn_cast<ConstantInt>(Mem->getLength());
    return Length && Length->getValue().ule(MaxBytes);
  }
  switch (I.getIntrinsicID()) {
  case Intrinsic::frameaddress:
  case Intrinsic::returnaddress:
  case Intrinsic::bswap:
  case Intrinsic::bitreverse:
  case Intrinsic::ctpop:
  case Intrinsic::ctlz:
  case Intrinsic::cttz:
  case Intrinsic::fshl:
  case Intrinsic::fshr:
  case Intrinsic::abs:
  case Intrinsic::smax:
  case Intrinsic::smin:
  case Intrinsic::umax:
  case Intrinsic::umin:
  case Intrinsic::fabs:
  case Intrinsic::copysign:
    return true;
  default:
    return false;
  }
}

/// Whether the function ends soon, without throwing or calling anything else.
static bool isShort(const Function &F, unsigned &Budget,
                    SmallPtrSetImpl<const Function *> &Active) {
  if (F.isDeclaration() || F.isInterposable() || F.isPresplitCoroutine())
    return false;
  if (!Active.insert(&F).second)
    return false;
  SmallVector<std::pair<const BasicBlock *, const BasicBlock *>> Backedges;
  FindFunctionBackedges(F, Backedges);
  if (!Backedges.empty())
    return false;
  for (auto &I : instructions(F)) {
    if (I.isDebugOrPseudoInst())
      continue;
    if (Budget-- == 0)
      return false;
    if (isa<IndirectBrInst, ResumeInst>(I) || I.isEHPad())
      return false;
    if (auto *Intrinsic = dyn_cast<IntrinsicInst>(&I)) {
      if (!isShortIntrinsic(*Intrinsic))
        return false;
      continue;
    }
    if (auto *Call = dyn_cast<CallBase>(&I)) {
      auto *Callee = isa<CallInst>(Call) ? getCallee(*Call) : nullptr;
      if (!Callee || !isShort(*Callee, Budget, Active))
        return false;
    }
  }
  Active.erase(&F);
  return true;
}

/// The call at `I`, or after instructions that call nothing and leave nothing.
static CallBase *findCall(Instruction *I) {
  for (; I; I = I->getNextNode()) {
    auto *Call = dyn_cast<CallBase>(I);
    if (Call && !(isa<IntrinsicInst>(Call) &&
                  cast<IntrinsicInst>(Call)->isAssumeLikeIntrinsic()))
      return Call;
  }
  return nullptr;
}

PreservedAnalyses
RemoveShortInteropSwitchesPass::run(Module &M, ModuleAnalysisManager &AM) {
  auto *ToNative = M.getFunction(SwitchToNativeName);
  auto *ToRunnable = M.getFunction(SwitchToRunnableName);
  if (!ToNative || !ToRunnable)
    return PreservedAnalyses::all();

  SmallVector<CallInst *> Switches;
  for (auto *U : ToNative->users())
    if (auto *Call = dyn_cast<CallInst>(U))
      if (Call->getCalledFunction() == ToNative)
        Switches.push_back(Call);

  DenseMap<Function *, bool> Known;
  bool Changed = false;
  for (auto *Switch : Switches) {
    auto *Call = findCall(Switch->getNextNode());
    if (!Call)
      continue;
    auto *Callee = getCallee(*Call);
    if (!Callee)
      continue;
    Instruction *Next = Call->getNextNode();
    auto *Invoke = dyn_cast<InvokeInst>(Call);
    if (Invoke) {
      auto *Normal = Invoke->getNormalDest();
      if (!Normal->getSinglePredecessor())
        continue;
      Next = &Normal->front();
    } else if (!isa<CallInst>(Call)) {
      continue;
    }
    auto *Back = dyn_cast_or_null<CallInst>(findCall(Next));
    if (!Back || Back->getCalledFunction() != ToRunnable)
      continue;
    auto [It, New] = Known.try_emplace(Callee, false);
    if (New) {
      unsigned Budget = MaxInstructions;
      SmallPtrSet<const Function *, 4> Active;
      It->second = isShort(*Callee, Budget, Active);
    }
    if (!It->second)
      continue;
    Switch->eraseFromParent();
    Back->eraseFromParent();
    // The handler would switch the state back. It is never entered, as the
    // function doesn't throw.
    if (Invoke)
      changeToCall(Invoke);
    ++NumRemoved;
    Changed = true;
  }
  return Changed ? PreservedAnalyses::none() : PreservedAnalyses::all();
}
