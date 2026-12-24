// Copyright 2010-2026 JetBrains s.r.o. and Kotlin Programming Language
// contributors. Use of this source code is governed by the Apache 2.0 license
// that can be found in the license/LICENSE.txt file.

#include "ShrinkFrames.h"

#include "llvm/ADT/BitVector.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/ADT/Statistic.h"
#include "llvm/Analysis/CFG.h"
#include "llvm/Analysis/LoopInfo.h"
#include "llvm/IR/Dominators.h"
#include "llvm/IR/IRBuilder.h"
#include "llvm/IR/InstIterator.h"
#include "llvm/IR/IntrinsicInst.h"
#include "llvm/IR/Module.h"
#include "llvm/Transforms/Utils/BasicBlockUtils.h"
#include "llvm/Transforms/Utils/Cloning.h"
#include "llvm/Transforms/Utils/ModuleUtils.h"

#include <memory>
#include <optional>

using namespace llvm;
using namespace llvm::kotlin;

#define DEBUG_TYPE "kotlin-shrink-frames"

STATISTIC(NumFrames, "Number of shadow stack frames seen");
STATISTIC(NumRemoved, "Number of frames removed");
STATISTIC(NumNoReturn, "Number of frames added for paths that throw");
STATISTIC(NumSunk, "Number of frames moved down");
STATISTIC(NumCompacted, "Number of frames that became smaller");
STATISTIC(NumSlots, "Number of slots seen");
STATISTIC(NumSlotsRemoved, "Number of slots removed");
STATISTIC(NumStoresRemoved, "Number of stores without GC after them removed");
STATISTIC(NumStoresSunk, "Number of stores moved to the paths with GC");
STATISTIC(NumUnknown, "Number of frames not understood");
STATISTIC(NumMixedLeave, "Number of frames kept: leaving them is shared");

static constexpr StringRef EnterName = "EnterFrame";
static constexpr StringRef LeaveName = "LeaveFrame";
static constexpr StringRef SetCurrentName = "SetCurrentFrame";
static constexpr StringRef GetCurrentName = "getCurrentFrame";

/// While a thread is in the native state, GC may look at its frames at any
/// moment. So they may only change in the runnable state.
static constexpr StringRef ToNativeName = "Kotlin_mm_switchThreadStateNative";
static constexpr StringRef ToRunnableName =
    "Kotlin_mm_switchThreadStateRunnable";

static CallBase *asCallTo(Value *V, StringRef Name) {
  auto *Call = dyn_cast<CallBase>(V);
  if (!Call)
    return nullptr;
  auto *Callee = Call->getCalledFunction();
  return Callee && Callee->getName() == Name ? Call : nullptr;
}

static bool isFrameFunctionCall(Instruction &I) {
  return asCallTo(&I, EnterName) || asCallTo(&I, LeaveName) ||
         asCallTo(&I, SetCurrentName) || asCallTo(&I, GetCurrentName);
}

/// May the state of the thread change here? The runtime's own functions, which
/// may have been inlined, switch it with `std::atomic<ThreadState>::exchange`,
/// where `ThreadState` is an `int`. References are written atomically as well,
/// but they are wider.
static bool maySwitchState(const Instruction &I) {
  if (auto *Call = dyn_cast<CallBase>(&I)) {
    auto *Callee = Call->getCalledFunction();
    return Callee && (Callee->getName() == ToNativeName ||
                      Callee->getName() == ToRunnableName);
  }
  if (auto *Store = dyn_cast<StoreInst>(&I))
    return Store->isAtomic() &&
           Store->getValueOperand()->getType()->isIntegerTy(32);
  if (auto *RMW = dyn_cast<AtomicRMWInst>(&I))
    return RMW->getOperation() == AtomicRMWInst::Xchg &&
           RMW->getType()->isIntegerTy(32);
  return false;
}

namespace {

/// A read or write of the slots, or a call that gets the address of one.
struct SlotUse {
  Instruction *User;
  /// First slot and the number of them; unknown when `Count` is 0.
  uint64_t First = 0, Count = 0;
};

struct Frame {
  AllocaInst *Slots;
  CallBase *Enter = nullptr;
  uint64_t Size = 0; // in slots, the overlay included.
  SmallVector<CallBase *> Leaves;
  SmallVector<CallBase *> SetCurrents;
  SmallVector<Instruction *> Inits;
  SmallVector<SlotUse> Uses;
  SmallVector<IntrinsicInst *> Lifetimes;
  /// Constant offsets only: (instruction that computes the address, offset).
  SmallVector<GetElementPtrInst *> Addresses;
  bool CanCompact = true;
};

/// Gives slots that can't be used during the same activation one place.
/// A slot is taken from its first use on, as the value in it stays a root.
class SlotSharing {
public:
  /// Returns the place for a slot that is used in these blocks.
  unsigned place(const SmallPtrSetImpl<BasicBlock *> &Blocks);
  unsigned size() const { return Places.size(); }

private:
  using BlockSet = SmallPtrSet<BasicBlock *, 16>;
  struct Place {
    BlockSet Used, Later;
  };
  const BlockSet &reachableFrom(BasicBlock *BB);

  SmallVector<Place, 0> Places;
  DenseMap<BasicBlock *, std::unique_ptr<BlockSet>> Reachable;
};

class FrameShrinker {
public:
  FrameShrinker(Function &F, DominatorTree &DT, LoopInfo &LI)
      : F(F), DL(F.getDataLayout()), DT(DT), LI(LI) {}

  bool run();

private:
  bool analyze(Frame &Fr);
  bool collectUses(Frame &Fr);
  bool isZeroInit(Instruction *I) const;
  void dropConstants(Frame &Fr);
  void dropUnneededStores(Frame &Fr);
  void sinkStores(Frame &Fr);
  std::optional<bool> rootsNeededWithin(const Frame &Fr, BasicBlock::iterator I,
                                        BasicBlock::iterator E);
  SmallPtrSet<BasicBlock *, 32> findBlocksNeedingRoots(const Frame &Fr);
  void splitNoReturnPaths();
  bool sink(Frame &Fr);
  void compact(Frame &Fr);
  void remove(Frame &Fr);
  void emitEnter(Frame &Fr, Instruction *Before);
  bool addPointsBeforeLandingPads(CallBase *SetCurrent, const Frame &Fr,
                                  SmallVectorImpl<Instruction *> &Points);
  bool isActiveAt(const Frame &Other, Instruction *Point);
  void findNative();

  Function &F;
  const DataLayout &DL;
  DominatorTree &DT;
  LoopInfo &LI;
  uint64_t OverlaySlots = 0;
  SmallVector<Frame, 0> Frames;
  static uint64_t slotOf(const Frame &Fr, const Instruction *User) {
    for (auto &Use : Fr.Uses)
      if (Use.User == User)
        return Use.First;
    return ~uint64_t(0);
  }
  /// Blocks at whose start the thread may be in the native state.
  SmallPtrSet<BasicBlock *, 16> MaybeNative;
};

} // namespace

const SlotSharing::BlockSet &SlotSharing::reachableFrom(BasicBlock *BB) {
  auto &Result = Reachable[BB];
  if (!Result) {
    Result = std::make_unique<BlockSet>();
    SmallVector<BasicBlock *> Worklist{BB};
    // The block itself: it uses the slot more than once, or shares it.
    while (!Worklist.empty()) {
      auto *Next = Worklist.pop_back_val();
      if (Result->insert(Next).second)
        append_range(Worklist, successors(Next));
    }
  }
  return *Result;
}

unsigned SlotSharing::place(const SmallPtrSetImpl<BasicBlock *> &Blocks) {
  BlockSet Later;
  for (auto *BB : Blocks) {
    auto &FromBB = reachableFrom(BB);
    Later.insert(FromBB.begin(), FromBB.end());
  }
  auto Intersect = [](const SmallPtrSetImpl<BasicBlock *> &A,
                      const SmallPtrSetImpl<BasicBlock *> &B) {
    return any_of(A, [&](BasicBlock *BB) { return B.contains(BB); });
  };
  unsigned Index = 0;
  for (; Index < Places.size(); ++Index)
    if (!Intersect(Blocks, Places[Index].Later) &&
        !Intersect(Places[Index].Used, Later))
      break;
  if (Index == Places.size())
    Places.emplace_back();
  Places[Index].Used.insert(Blocks.begin(), Blocks.end());
  Places[Index].Later.insert(Later.begin(), Later.end());
  return Index;
}

bool FrameShrinker::isZeroInit(Instruction *I) const {
  if (auto *Set = dyn_cast<MemSetInst>(I))
    return !Set->isVolatile() && isa<ConstantInt>(Set->getValue()) &&
           cast<ConstantInt>(Set->getValue())->isZero();
  if (auto *Store = dyn_cast<StoreInst>(I))
    return isa<Constant>(Store->getValueOperand()) &&
           cast<Constant>(Store->getValueOperand())->isNullValue() &&
           !Store->isVolatile();
  return false;
}

bool FrameShrinker::collectUses(Frame &Fr) {
  // Every pointer derived from the frame, with its offset when it's constant.
  SmallVector<std::pair<Value *, std::optional<uint64_t>>> Worklist;
  SmallPtrSet<Value *, 16> Visited;
  Worklist.push_back({Fr.Slots, 0});
  uint64_t PtrSize = DL.getPointerSize();
  while (!Worklist.empty()) {
    Value *Ptr = Worklist.back().first;
    std::optional<uint64_t> Offset = Worklist.pop_back_val().second;
    if (!Visited.insert(Ptr).second)
      continue;
    for (User *U : Ptr->users()) {
      auto *I = dyn_cast<Instruction>(U);
      if (!I)
        return false;
      if (auto *Gep = dyn_cast<GetElementPtrInst>(I)) {
        APInt GepOffset(DL.getIndexTypeSizeInBits(Gep->getType()), 0);
        if (Offset && Gep->accumulateConstantOffset(DL, GepOffset) &&
            !GepOffset.isNegative()) {
          Worklist.push_back({Gep, *Offset + GepOffset.getZExtValue()});
          if (Ptr != Fr.Slots)
            Fr.CanCompact = false; // Simple addresses only.
          else
            Fr.Addresses.push_back(Gep);
        } else {
          Fr.CanCompact = false;
          Worklist.push_back({Gep, std::nullopt});
        }
        continue;
      }
      if (isa<PHINode>(I) || isa<SelectInst>(I)) {
        Fr.CanCompact = false;
        Worklist.push_back({I, std::nullopt});
        continue;
      }
      if (auto *Intr = dyn_cast<IntrinsicInst>(I)) {
        if (Intr->isLifetimeStartOrEnd()) {
          Fr.Lifetimes.push_back(Intr);
          continue;
        }
      }
      if (Ptr == Fr.Slots) {
        if (asCallTo(I, EnterName)) {
          if (Fr.Enter && Fr.Enter != I)
            return false;
          Fr.Enter = cast<CallBase>(I);
          continue;
        }
        if (asCallTo(I, LeaveName)) {
          Fr.Leaves.push_back(cast<CallBase>(I));
          continue;
        }
        if (asCallTo(I, SetCurrentName)) {
          Fr.SetCurrents.push_back(cast<CallBase>(I));
          continue;
        }
      }
      if (isFrameFunctionCall(*I))
        return false;
      SlotUse Use{I};
      auto SetRange = [&](uint64_t Bytes) {
        if (!Offset)
          return;
        Use.First = *Offset / PtrSize;
        Use.Count = divideCeil(*Offset + Bytes, PtrSize) - Use.First;
      };
      if (auto *Load = dyn_cast<LoadInst>(I)) {
        SetRange(DL.getTypeStoreSize(Load->getType()));
      } else if (auto *Store = dyn_cast<StoreInst>(I)) {
        if (Store->getValueOperand() == Ptr)
          return false; // The address escapes.
        SetRange(DL.getTypeStoreSize(Store->getValueOperand()->getType()));
      } else if (auto *Mem = dyn_cast<MemIntrinsic>(I)) {
        if (auto *Length = dyn_cast<ConstantInt>(Mem->getLength()))
          SetRange(Length->getZExtValue());
      } else if (isa<CallBase>(I)) {
        // By convention a callee gets the address of one slot, for its result.
        // Stay careful with the whole frame, which nobody should pass.
        if (Offset && *Offset >= OverlaySlots * PtrSize)
          SetRange(PtrSize);
        else
          return false;
      } else if (isa<ICmpInst>(I)) {
        SetRange(PtrSize);
      } else {
        return false;
      }
      if (Use.Count == 0)
        Fr.CanCompact = false;
      Fr.Uses.push_back(Use);
    }
  }
  return true;
}

bool FrameShrinker::analyze(Frame &Fr) {
  if (!Fr.Slots->isStaticAlloca())
    return false;
  auto Bytes = Fr.Slots->getAllocationSize(DL);
  if (!Bytes || Bytes->isScalable())
    return false;
  if (!Fr.Slots->getAllocatedType()->isPointerTy()) {
    auto *Array = dyn_cast<ArrayType>(Fr.Slots->getAllocatedType());
    if (!Array || !Array->getElementType()->isPointerTy())
      return false;
  }
  Fr.Size = Bytes->getFixedValue() / DL.getPointerSize();
  if (!collectUses(Fr) || !Fr.Enter || isa<InvokeInst>(Fr.Enter))
    return false;
  auto *Parameters = dyn_cast<ConstantInt>(Fr.Enter->getArgOperand(1));
  auto *Count = dyn_cast<ConstantInt>(Fr.Enter->getArgOperand(2));
  if (!Parameters || !Count || Count->getZExtValue() != Fr.Size ||
      Fr.Size < OverlaySlots)
    return false;
  if (!Parameters->isZero())
    Fr.CanCompact = false;
  for (auto *Leave : Fr.Leaves)
    if (isa<InvokeInst>(Leave) || !DT.dominates(Fr.Enter, Leave))
      return false;
  for (auto *Set : Fr.SetCurrents)
    if (isa<InvokeInst>(Set) || !DT.dominates(Fr.Enter, Set))
      return false;
  // Before entering, slots may only be zeroed.
  SmallVector<SlotUse> Uses;
  for (auto &Use : Fr.Uses) {
    if (DT.dominates(Fr.Enter, Use.User))
      Uses.push_back(Use);
    else if (isZeroInit(Use.User))
      Fr.Inits.push_back(Use.User);
    else
      return false;
  }
  Fr.Uses = std::move(Uses);
  return true;
}

/// An exception leaves the current frame of the thread pointing to a frame of
/// some callee. So, a frame that is restored by a landing pad must be entered
/// before all the calls that lead to this pad.
bool FrameShrinker::addPointsBeforeLandingPads(
    CallBase *SetCurrent, const Frame &Fr,
    SmallVectorImpl<Instruction *> &Points) {
  SmallVector<BasicBlock *> Worklist{SetCurrent->getParent()};
  SmallPtrSet<BasicBlock *, 8> Visited;
  while (!Worklist.empty()) {
    auto *BB = Worklist.pop_back_val();
    if (!Visited.insert(BB).second)
      continue;
    if (BB == Fr.Enter->getParent())
      return false;
    for (auto *Pred : predecessors(BB)) {
      if (!DT.isReachableFromEntry(Pred))
        continue;
      if (BB->isLandingPad())
        Points.push_back(Pred->getTerminator());
      else
        Worklist.push_back(Pred);
    }
  }
  return true;
}

/// Conservative: whether the frame may be entered and not left at the point.
bool FrameShrinker::isActiveAt(const Frame &Other, Instruction *Point) {
  if (Other.Enter->getParent() == Point->getParent()) {
    bool Active = false;
    for (auto &I : *Point->getParent()) {
      if (&I == Point)
        return Active;
      if (&I == Other.Enter)
        Active = true;
      else if (asCallTo(&I, LeaveName) && is_contained(Other.Leaves, &I))
        Active = false;
    }
  }
  SmallPtrSet<BasicBlock *, 8> LeavingBlocks;
  for (auto *Leave : Other.Leaves) {
    if (Leave->getParent() == Other.Enter->getParent() &&
        Other.Enter->comesBefore(Leave))
      return false;
    if (Leave->getParent() == Point->getParent()) {
      if (Point->comesBefore(Leave))
        continue;
    }
    LeavingBlocks.insert(Leave->getParent());
  }
  if (LeavingBlocks.contains(Point->getParent()))
    return false;
  SmallVector<BasicBlock *> Worklist(successors(Other.Enter->getParent()));
  SmallPtrSet<BasicBlock *, 32> Visited;
  while (!Worklist.empty()) {
    auto *BB = Worklist.pop_back_val();
    if (!Visited.insert(BB).second)
      continue;
    if (BB == Point->getParent())
      return true;
    if (LeavingBlocks.contains(BB))
      continue;
    append_range(Worklist, successors(BB));
  }
  return false;
}

void FrameShrinker::emitEnter(Frame &Fr, Instruction *Before) {
  for (auto *Init : Fr.Inits)
    Init->eraseFromParent();
  Fr.Inits.clear();
  if (Before != Fr.Enter)
    Fr.Enter->moveBefore(Before->getIterator());
  IRBuilder<> B(Fr.Enter);
  Fr.Inits.push_back(B.CreateMemSet(Fr.Slots, B.getInt8(0),
                                    Fr.Size * DL.getPointerSize(),
                                    Fr.Slots->getAlign()));
}

void FrameShrinker::remove(Frame &Fr) {
  for (auto *Init : Fr.Inits)
    Init->eraseFromParent();
  for (auto *Leave : Fr.Leaves)
    Leave->eraseFromParent();
  Fr.Enter->eraseFromParent();
  Fr.Inits.clear();
  Fr.Leaves.clear();
  Fr.Enter = nullptr;
}

/// A function starts in the runnable state.
void FrameShrinker::findNative() {
  SmallVector<BasicBlock *> Worklist;
  SmallPtrSet<BasicBlock *, 16> Unchanged;
  for (auto &BB : F) {
    std::optional<bool> AtEnd;
    for (auto &I : BB)
      if (maySwitchState(I))
        AtEnd = !asCallTo(&I, ToRunnableName);
    if (!AtEnd)
      Unchanged.insert(&BB);
    else if (*AtEnd)
      append_range(Worklist, successors(&BB));
  }
  while (!Worklist.empty()) {
    auto *BB = Worklist.pop_back_val();
    if (MaybeNative.insert(BB).second && Unchanged.contains(BB))
      append_range(Worklist, successors(BB));
  }
}

bool FrameShrinker::sink(Frame &Fr) {
  SmallVector<Instruction *> Points;
  for (auto &Use : Fr.Uses)
    Points.push_back(Use.User);
  for (auto *Set : Fr.SetCurrents)
    if (!addPointsBeforeLandingPads(Set, Fr, Points))
      return false;

  auto *OldBB = Fr.Enter->getParent();
  BasicBlock *BB = nullptr;
  Instruction *Before = nullptr;
  while (true) {
    BB = nullptr;
    for (auto *Point : Points) {
      if (!DT.isReachableFromEntry(Point->getParent()))
        continue;
      BB = BB ? DT.findNearestCommonDominator(BB, Point->getParent())
              : Point->getParent();
    }
    if (!BB)
      return false;
    // Enter only once.
    while (BB != OldBB) {
      auto *L = LI.getLoopFor(BB);
      if (!L || L->contains(OldBB))
        break;
      while (L->getParentLoop() && !L->getParentLoop()->contains(OldBB))
        L = L->getParentLoop();
      BB = DT.getNode(L->getHeader())->getIDom()->getBlock();
    }
    // A pad starts with a stale current frame.
    while (BB != OldBB && (BB->isEHPad() || MaybeNative.contains(BB) ||
                           !DT.dominates(OldBB, BB)))
      BB = DT.getNode(BB)->getIDom()->getBlock();
    if (BB == OldBB)
      return false;
    Before = BB->getTerminator();
    for (auto *Point : Points)
      if (Point->getParent() == BB && Point->comesBefore(Before))
        Before = Point;
    for (auto &I : *BB) {
      if (&I == Before)
        break;
      if (maySwitchState(I)) {
        Before = &I;
        break;
      }
    }
    if (isa<PHINode>(Before))
      return false;
    // Frames form a stack: don't enter this one inside of another that used to
    // be entered later.
    Instruction *Blocker = nullptr;
    for (auto &Other : Frames)
      if (&Other != &Fr && Other.Enter &&
          DT.dominates(Fr.Enter, Other.Enter) && isActiveAt(Other, Before))
        Blocker = Other.Enter;
    if (!Blocker)
      break;
    if (is_contained(Points, Blocker))
      return false;
    Points.push_back(Blocker);
  }

  // Entering again without entering the function's old point first would make
  // the frame its own predecessor. `LoopInfo` doesn't know irreducible loops.
  SmallPtrSet<BasicBlock *, 32> FromNew;
  SmallVector<BasicBlock *> Worklist(successors(BB));
  while (!Worklist.empty()) {
    auto *Next = Worklist.pop_back_val();
    if (Next == OldBB || !FromNew.insert(Next).second)
      continue;
    if (Next == BB)
      return false;
    append_range(Worklist, successors(Next));
  }

  // Leave only where the frame has been entered.
  SmallVector<CallBase *> Dead, Shared;
  for (auto *Leave : Fr.Leaves) {
    auto *LeaveBB = Leave->getParent();
    if (LeaveBB == BB ? Before->comesBefore(Leave) : DT.dominates(BB, LeaveBB))
      continue;
    if (LeaveBB != BB && !FromNew.contains(LeaveBB)) {
      Dead.push_back(Leave);
      continue;
    }
    if (LeaveBB == BB || LeaveBB->isEHPad())
      return false;
    // The frame may get left earlier, at the start of the block, only if
    // nothing there can notice.
    for (auto &I : *LeaveBB) {
      if (&I == Leave)
        break;
      if (maySwitchState(I))
        return false;
      if (auto *Call = dyn_cast<CallBase>(&I))
        if (!isa<IntrinsicInst>(Call)) {
          ++NumMixedLeave;
          return false;
        }
    }
    for (auto *Pred : predecessors(LeaveBB)) {
      bool After = Pred == BB || DT.dominates(BB, Pred);
      if ((!After && FromNew.contains(Pred)) ||
          !(isa<BranchInst>(Pred->getTerminator()) ||
            isa<SwitchInst>(Pred->getTerminator()) ||
            (isa<InvokeInst>(Pred->getTerminator())))) {
        ++NumMixedLeave;
        return false;
      }
    }
    Shared.push_back(Leave);
  }

  // From here on the function changes.
  emitEnter(Fr, Before);
  for (auto *Leave : Dead) {
    erase(Fr.Leaves, Leave);
    Leave->eraseFromParent();
  }
  for (auto *Leave : Shared) {
    auto *LeaveBB = Leave->getParent();
    SmallVector<BasicBlock *> Preds;
    for (auto *Pred : predecessors(LeaveBB))
      if ((Pred == BB || DT.dominates(BB, Pred)) && !is_contained(Preds, Pred))
        Preds.push_back(Pred);
    auto *NewBB = SplitBlockPredecessors(LeaveBB, Preds, ".leave", &DT, &LI);
    Leave->moveBefore(NewBB->getTerminator()->getIterator());
  }
  ++NumSunk;
  return true;
}

/// Static objects are not in the heap: GC doesn't look for them on the stack.
void FrameShrinker::dropConstants(Frame &Fr) {
  if (!Fr.CanCompact)
    return;
  auto IsConstantStore = [](const SlotUse &Use) {
    auto *Store = dyn_cast<StoreInst>(Use.User);
    return Store && Use.Count == 1 &&
           (isa<ConstantPointerNull>(Store->getValueOperand()) ||
            isa<GlobalVariable>(
                Store->getValueOperand()->stripInBoundsConstantOffsets()));
  };
  BitVector Needed(Fr.Size);
  for (auto &Use : Fr.Uses)
    if (!IsConstantStore(Use) && Use.First + Use.Count <= Fr.Size)
      Needed.set(Use.First, Use.First + Use.Count);
  erase_if(Fr.Uses, [&](const SlotUse &Use) {
    if (Use.First >= Fr.Size || Needed.test(Use.First) || !IsConstantStore(Use))
      return false;
    Use.User->eraseFromParent();
    return true;
  });
}

/// Can GC run during this instruction while this function still needs the
/// objects that it keeps in its frames?
static bool needsRoots(const Instruction &I) {
  auto *Call = dyn_cast<CallBase>(&I);
  if (!Call || isa<IntrinsicInst>(Call))
    return false;
  auto *Callee = Call->getCalledFunction();
  if (Callee && (Callee->getName() == EnterName ||
                 Callee->getName() == LeaveName ||
                 Callee->getName() == SetCurrentName))
    return false;
  // A failed bounds check, for example. The callee doesn't get any object, and
  // no code of this function runs after it: a `call`, unlike an `invoke`, has
  // no handler here.
  if (isa<CallInst>(Call) && Call->doesNotReturn() &&
      isa_and_nonnull<UnreachableInst>(Call->getNextNode()) &&
      none_of(Call->args(), [](const Use &Arg) {
        return !Arg->getType()->isIntOrIntVectorTy() &&
               !Arg->getType()->isFPOrFPVectorTy() && !isa<Constant>(Arg);
      }))
    return false;
  return true;
}

/// Within a block: true if GC may run first, false if the frame is left first.
std::optional<bool> FrameShrinker::rootsNeededWithin(const Frame &Fr,
                                                     BasicBlock::iterator I,
                                                     BasicBlock::iterator E) {
  for (; I != E; ++I) {
    if (needsRoots(*I))
      return true;
    if (auto *Call = dyn_cast<CallBase>(&*I))
      if (is_contained(Fr.Leaves, Call))
        return false;
  }
  return std::nullopt;
}

/// Blocks from whose start some path gets to GC before the frame is left.
SmallPtrSet<BasicBlock *, 32>
FrameShrinker::findBlocksNeedingRoots(const Frame &Fr) {
  SmallPtrSet<BasicBlock *, 32> Needed, Through;
  SmallVector<BasicBlock *> Worklist;
  for (auto &BB : F) {
    auto Result = rootsNeededWithin(Fr, BB.begin(), BB.end());
    if (!Result)
      Through.insert(&BB);
    else if (*Result)
      Worklist.push_back(&BB);
  }
  while (!Worklist.empty()) {
    auto *BB = Worklist.pop_back_val();
    if (!Needed.insert(BB).second)
      continue;
    for (auto *Pred : predecessors(BB))
      if (Through.contains(Pred))
        Worklist.push_back(Pred);
  }
  return Needed;
}

/// A reference in a slot matters only to GC, and GC runs only inside of calls.
/// So a store isn't needed if the frame is always left before the next one.
/// An older value may stay in the slot instead. It's still a valid root.
void FrameShrinker::dropUnneededStores(Frame &Fr) {
  if (!Fr.CanCompact || !Fr.SetCurrents.empty())
    return;
  BitVector OnlyStored(Fr.Size, true);
  for (auto &Use : Fr.Uses) {
    if (Use.First + Use.Count > Fr.Size)
      return;
    if (Use.Count != 1 || Use.First < OverlaySlots ||
        !isa<StoreInst>(Use.User))
      OnlyStored.reset(Use.First, Use.First + Use.Count);
  }

  auto Needed = findBlocksNeedingRoots(Fr);
  erase_if(Fr.Uses, [&](const SlotUse &Use) {
    if (!OnlyStored.test(Use.First))
      return false;
    auto *BB = Use.User->getParent();
    auto Result =
        rootsNeededWithin(Fr, std::next(Use.User->getIterator()), BB->end());
    if (Result ? *Result
               : any_of(successors(BB),
                        [&](BasicBlock *Next) { return Needed.contains(Next); }))
      return false;
    Use.User->eraseFromParent();
    ++NumStoresRemoved;
    return true;
  });
}

/// A store that only some of the following paths need moves to them. Otherwise it
/// would keep the frame on the other paths as well: a check for the capacity of
/// a buffer, for example, needs the buffer to be a root only if it has to grow.
void FrameShrinker::sinkStores(Frame &Fr) {
  if (!Fr.CanCompact || !Fr.SetCurrents.empty())
    return;
  BitVector OnlyStored(Fr.Size, true);
  for (auto &Use : Fr.Uses) {
    if (Use.First + Use.Count > Fr.Size)
      return;
    if (Use.Count != 1 || Use.First < OverlaySlots ||
        !isa<StoreInst>(Use.User))
      OnlyStored.reset(Use.First, Use.First + Use.Count);
  }
  // Can nothing between the instruction and the end of its block see the slot?
  auto ReachesEnd = [&](StoreInst *Store) {
    for (auto *I = Store->getNextNode(); I; I = I->getNextNode()) {
      // In the native state GC may look at the frame without any call here.
      if (needsRoots(*I) || isFrameFunctionCall(*I) || maySwitchState(*I))
        return false;
      if (isa<StoreInst>(I) && slotOf(Fr, I) == slotOf(Fr, Store))
        return false;
    }
    return true;
  };
  auto Needed = findBlocksNeedingRoots(Fr);
  // Later stores first, so that the order of stores to a slot stays the same.
  SmallVector<StoreInst *> Worklist;
  for (auto &BB : F)
    for (auto &I : BB)
      if (auto *Store = dyn_cast<StoreInst>(&I))
        if (any_of(Fr.Uses, [&](const SlotUse &Use) {
              return Use.User == Store && OnlyStored.test(Use.First);
            }))
          Worklist.push_back(Store);
  while (!Worklist.empty()) {
    auto *Store = Worklist.pop_back_val();
    auto *BB = Store->getParent();
    auto *Branch = dyn_cast<BranchInst>(BB->getTerminator());
    if (!Branch || !Branch->isConditional() || !DT.isReachableFromEntry(BB) ||
        !ReachesEnd(Store))
      continue;
    auto *First = Branch->getSuccessor(0), *Second = Branch->getSuccessor(1);
    if (First == Second || Needed.contains(First) == Needed.contains(Second))
      continue;
    auto *Target = Needed.contains(First) ? First : Second;
    // Not into a loop, where it would be repeated.
    if (LI.getLoopFor(Target) != LI.getLoopFor(BB) || Target->isEHPad() ||
        MaybeNative.contains(Target))
      continue;
    // The address has to be available there as well: it's computed in the
    // block of the store, or before.
    if (!Target->getSinglePredecessor()) {
      auto *Middle = SplitEdge(BB, Target, &DT, &LI);
      if (!Middle)
        continue;
      Needed.insert(Middle);
      Target = Middle;
    }
    Store->moveBefore(Target->getFirstInsertionPt());
    ++NumStoresSunk;
    Worklist.push_back(Store);
  }
}

/// Paths that never return from the function, because they throw, get a frame of
/// their own. It's entered at the start of such a path, and nobody leaves it:
/// whoever catches the exception restores the frame of the catching function.
void FrameShrinker::splitNoReturnPaths() {
  SmallPtrSet<BasicBlock *, 32> Returning;
  SmallVector<BasicBlock *> Worklist;
  for (auto &BB : F)
    if (isa<ReturnInst>(BB.getTerminator()))
      Worklist.push_back(&BB);
  if (Worklist.empty())
    return;
  while (!Worklist.empty()) {
    auto *BB = Worklist.pop_back_val();
    if (Returning.insert(BB).second)
      append_range(Worklist, predecessors(BB));
  }
  // After a landing pad an ordinary frame is current again.
  SmallPtrSet<BasicBlock *, 8> AfterPad;
  for (auto &BB : F)
    if (BB.isEHPad() && !Returning.contains(&BB))
      Worklist.push_back(&BB);
  while (!Worklist.empty()) {
    auto *BB = Worklist.pop_back_val();
    if (AfterPad.insert(BB).second)
      append_range(Worklist, successors(BB));
  }
  auto IsNoReturn = [&](BasicBlock *BB) {
    return !Returning.contains(BB) && !AfterPad.contains(BB) &&
           BB != &F.getEntryBlock() && DT.isReachableFromEntry(BB);
  };
  // The new frame is entered at the start of a block.
  for (auto &BB : F)
    if (MaybeNative.contains(&BB) && IsNoReturn(&BB))
      return;

  uint64_t PtrSize = DL.getPointerSize();
  SlotSharing Sharing;
  SmallVector<std::pair<GetElementPtrInst *, uint64_t>> Moved;
  SmallPtrSet<BasicBlock *, 16> UsedBlocks;
  for (auto &Fr : Frames) {
    if (!Fr.CanCompact)
      continue;
    BitVector Movable(Fr.Size, true);
    Movable.reset(0, OverlaySlots);
    SmallVector<SmallPtrSet<BasicBlock *, 4>> Blocks(Fr.Size);
    for (auto &Use : Fr.Uses) {
      if (Use.First + Use.Count > Fr.Size)
        return;
      if (Use.Count != 1 || !IsNoReturn(Use.User->getParent()))
        Movable.reset(Use.First, Use.First + Use.Count);
      else
        Blocks[Use.First].insert(Use.User->getParent());
    }
    SmallVector<uint64_t> Places(Fr.Size, 0);
    for (unsigned Slot : Movable.set_bits()) {
      if (Blocks[Slot].empty()) {
        Movable.reset(Slot);
        continue;
      }
      Places[Slot] = OverlaySlots + Sharing.place(Blocks[Slot]);
      UsedBlocks.insert(Blocks[Slot].begin(), Blocks[Slot].end());
    }
    erase_if(Fr.Addresses, [&](GetElementPtrInst *Gep) {
      APInt Offset(DL.getIndexTypeSizeInBits(Gep->getType()), 0);
      Gep->accumulateConstantOffset(DL, Offset);
      uint64_t Slot = Offset.getZExtValue() / PtrSize;
      if (Slot >= Fr.Size || !Movable.test(Slot))
        return false;
      Moved.push_back({Gep, Places[Slot]});
      return true;
    });
    erase_if(Fr.Uses, [&](const SlotUse &Use) {
      return Movable.test(Use.First);
    });
    NumSlotsRemoved += Movable.count();
  }
  if (Moved.empty())
    return;

  uint64_t Size = OverlaySlots + Sharing.size();
  NumSlots += Sharing.size();
  ++NumNoReturn;
  IRBuilder<> B(&*F.getEntryBlock().getFirstInsertionPt());
  auto *Slots =
      B.CreateAlloca(PointerType::get(F.getContext(), 0), B.getInt32(Size));
  for (auto [Gep, Place] : Moved) {
    IRBuilder<> GB(Gep);
    auto *New =
        GB.CreateConstInBoundsGEP1_64(GB.getInt8Ty(), Slots, Place * PtrSize);
    Gep->replaceAllUsesWith(New);
    Gep->eraseFromParent();
  }

  // Blocks from which the new frame may be used, and the edges that get there.
  SmallPtrSet<BasicBlock *, 32> Leading;
  append_range(Worklist, UsedBlocks);
  while (!Worklist.empty()) {
    auto *BB = Worklist.pop_back_val();
    if (IsNoReturn(BB) && Leading.insert(BB).second)
      append_range(Worklist, predecessors(BB));
  }
  // Leaving a frame that was entered before such a path would also drop the new
  // one. It isn't needed there: whoever catches restores the current frame. But
  // then the memory of the frame has to stay valid.
  for (auto &Fr : Frames) {
    if (IsNoReturn(Fr.Enter->getParent()))
      continue;
    bool Erased = false;
    erase_if(Fr.Leaves, [&](CallBase *Leave) {
      if (!IsNoReturn(Leave->getParent()))
        return false;
      Leave->eraseFromParent();
      return Erased = true;
    });
    if (Erased) {
      for (auto *Lifetime : Fr.Lifetimes)
        Lifetime->eraseFromParent();
      Fr.Lifetimes.clear();
    }
  }
  auto *EnterFunction = Frames.front().Enter->getCalledFunction();
  auto CallingConv = Frames.front().Enter->getCallingConv();
  SmallVector<BasicBlock *> Sorted;
  for (auto &BB : F)
    if (Leading.contains(&BB))
      Sorted.push_back(&BB);
  for (auto *BB : Sorted) {
    SmallVector<BasicBlock *> Outside;
    bool HasInside = false;
    for (auto *Pred : predecessors(BB)) {
      if (IsNoReturn(Pred))
        HasInside = true;
      else if (!is_contained(Outside, Pred))
        Outside.push_back(Pred);
    }
    if (Outside.empty())
      continue;
    auto *Start = BB;
    if (HasInside)
      Start = SplitBlockPredecessors(BB, Outside, ".noreturn", &DT, &LI);
    IRBuilder<> EB(&*Start->getFirstInsertionPt());
    EB.CreateMemSet(Slots, EB.getInt8(0), Size * PtrSize, Slots->getAlign());
    EB.CreateCall(EnterFunction, {Slots, EB.getInt32(0), EB.getInt32(Size)})
        ->setCallingConv(CallingConv);
  }
}

void FrameShrinker::compact(Frame &Fr) {
  if (!Fr.CanCompact)
    return;
  // Slots that are accessed together have to stay together.
  BitVector Used(Fr.Size), Fixed(Fr.Size);
  SmallVector<SmallPtrSet<BasicBlock *, 4>> Blocks(Fr.Size);
  for (auto &Use : Fr.Uses) {
    if (Use.First < OverlaySlots || Use.First + Use.Count > Fr.Size)
      return;
    Used.set(Use.First, Use.First + Use.Count);
    if (Use.Count > 1)
      Fixed.set(Use.First, Use.First + Use.Count);
    else
      Blocks[Use.First].insert(Use.User->getParent());
  }
  SmallVector<uint64_t> NewIndex(Fr.Size, 0);
  uint64_t NewSize = OverlaySlots;
  for (unsigned Slot : Fixed.set_bits())
    NewIndex[Slot] = NewSize++;
  SlotSharing Sharing;
  for (unsigned Slot : Used.set_bits())
    if (!Fixed.test(Slot))
      NewIndex[Slot] = NewSize + Sharing.place(Blocks[Slot]);
  NewSize += Sharing.size();
  if (NewSize == Fr.Size)
    return;

  uint64_t PtrSize = DL.getPointerSize();
  IRBuilder<> B(Fr.Slots);
  auto *NewSlots =
      B.CreateAlloca(PointerType::get(F.getContext(), 0), B.getInt32(NewSize));
  NewSlots->setAlignment(Fr.Slots->getAlign());
  for (auto *Gep : Fr.Addresses) {
    if (Gep->use_empty()) {
      Gep->eraseFromParent();
      continue;
    }
    APInt Offset(DL.getIndexTypeSizeInBits(Gep->getType()), 0);
    Gep->accumulateConstantOffset(DL, Offset);
    uint64_t Bytes = Offset.getZExtValue();
    IRBuilder<> GB(Gep);
    auto *New = GB.CreateConstInBoundsGEP1_64(
        GB.getInt8Ty(), NewSlots,
        NewIndex[Bytes / PtrSize] * PtrSize + Bytes % PtrSize);
    Gep->replaceAllUsesWith(New);
    Gep->eraseFromParent();
  }
  Fr.Addresses.clear();
  NumSlotsRemoved += Fr.Size - NewSize;
  ++NumCompacted;
  Fr.Size = NewSize;
  auto *Count = B.getInt32(NewSize);
  Fr.Enter->setArgOperand(2, Count);
  for (auto *Leave : Fr.Leaves)
    Leave->setArgOperand(2, Count);
  for (auto *Lifetime : Fr.Lifetimes)
    if (Lifetime->arg_size() == 2)
      Lifetime->setArgOperand(0, B.getInt64(NewSize * PtrSize));
  Fr.Slots->replaceAllUsesWith(NewSlots);
  Fr.Slots->eraseFromParent();
  Fr.Slots = NewSlots;
  emitEnter(Fr, Fr.Enter);
}

bool FrameShrinker::run() {
  // `struct FrameOverlay` of the runtime: a pointer and two `int32_t`s.
  OverlaySlots =
      divideCeil(DL.getPointerSize() + 2 * sizeof(int32_t), DL.getPointerSize());
  SmallVector<CallBase *> Enters;
  for (auto &I : instructions(F)) {
    if (auto *Enter = asCallTo(&I, EnterName)) {
      if (DT.isReachableFromEntry(Enter->getParent()))
        Enters.push_back(Enter);
    }
    if (asCallTo(&I, GetCurrentName))
      return false;
    for (auto Name : {LeaveName, SetCurrentName})
      if (auto *Call = asCallTo(&I, Name))
        if (!isa<AllocaInst>(Call->getArgOperand(0)))
          return false;
  }
  for (auto *Enter : Enters) {
    auto *Slots = dyn_cast<AllocaInst>(Enter->getArgOperand(0));
    Frame Fr;
    Fr.Slots = Slots;
    ++NumFrames;
    // The stack of frames has to be fully known in order to move any of them.
    if (!Slots || !analyze(Fr)) {
      ++NumUnknown;
      return false;
    }
    NumSlots += Fr.Size;
    Frames.push_back(std::move(Fr));
  }

  if (Frames.empty())
    return false;

  findNative();
  for (auto &Fr : Frames) {
    dropConstants(Fr);
    dropUnneededStores(Fr);
    sinkStores(Fr);
  }
  splitNoReturnPaths();
  for (auto &Fr : Frames) {
    if (Fr.Uses.empty() && Fr.SetCurrents.empty()) {
      remove(Fr);
      ++NumRemoved;
    }
  }
  // Inner frames first: they get out of the way of the outer ones.
  for (auto &Fr : reverse(Frames)) {
    if (!Fr.Enter)
      continue;
    sink(Fr);
  }
  for (auto &Fr : Frames) {
    if (!Fr.Enter)
      continue;
    compact(Fr);
  }
  return true;
}

PreservedAnalyses ShrinkFramesPass::run(Function &F,
                                        FunctionAnalysisManager &AM) {
  auto &DT = AM.getResult<DominatorTreeAnalysis>(F);
  auto &LI = AM.getResult<LoopAnalysis>(F);
  if (!FrameShrinker(F, DT, LI).run())
    return PreservedAnalyses::all();
  return PreservedAnalyses::none();
}

PreservedAnalyses KeepFramesPass::run(Module &M, ModuleAnalysisManager &AM) {
  SmallVector<GlobalValue *> Kept;
  for (auto Name : {EnterName, LeaveName, SetCurrentName, GetCurrentName,
                    ToNativeName, ToRunnableName}) {
    if (auto *F = M.getFunction(Name)) {
      F->removeFnAttr(Attribute::AlwaysInline);
      F->removeFnAttr(Attribute::InlineHint);
      F->addFnAttr(Attribute::NoInline);
      Kept.push_back(F);
    }
  }
  // Interprocedural optimizations may not change the signatures.
  appendToCompilerUsed(M, Kept);
  return PreservedAnalyses::none();
}

PreservedAnalyses InlineFramesPass::run(Module &M, ModuleAnalysisManager &AM) {
#ifndef NDEBUG
  errs() << "frames " << NumFrames.getValue() << ", removed "
         << NumRemoved.getValue() << ", moved down " << NumSunk.getValue()
         << ", made smaller " << NumCompacted.getValue() << ", slots "
         << NumSlots.getValue() << ", removed " << NumSlotsRemoved.getValue()
         << ", for throwing " << NumNoReturn.getValue() << ", stores removed " << NumStoresRemoved.getValue() << ", moved " << NumStoresSunk.getValue() << ", unknown " << NumUnknown.getValue() << ", shared leave "
         << NumMixedLeave.getValue() << "\n";
#endif
  removeFromUsedLists(M, [](Constant *C) {
    auto Name = C->stripPointerCasts()->getName();
    return Name == EnterName || Name == LeaveName || Name == SetCurrentName ||
           Name == GetCurrentName || Name == ToNativeName ||
           Name == ToRunnableName;
  });
  for (auto Name : {EnterName, LeaveName, SetCurrentName, GetCurrentName,
                    ToNativeName, ToRunnableName}) {
    auto *F = M.getFunction(Name);
    if (!F || F->isDeclaration())
      continue;
    F->removeFnAttr(Attribute::NoInline);
    SmallVector<CallBase *> Calls;
    for (auto *U : F->users())
      if (auto *Call = asCallTo(U, Name))
        if (Call->getFunction() != F)
          Calls.push_back(Call);
    for (auto *Call : Calls) {
      InlineFunctionInfo IFI;
      InlineFunction(*Call, IFI);
    }
  }
  return PreservedAnalyses::none();
}
