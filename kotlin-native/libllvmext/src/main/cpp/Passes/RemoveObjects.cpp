// Copyright 2010-2026 JetBrains s.r.o. and Kotlin Programming Language
// contributors. Use of this source code is governed by the Apache 2.0 license
// that can be found in the license/LICENSE.txt file.

#include "RemoveObjects.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/MapVector.h"
#include "llvm/ADT/PostOrderIterator.h"
#include "llvm/ADT/SetVector.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/ADT/Statistic.h"
#include "llvm/Analysis/CFG.h"
#include "llvm/Analysis/InlineCost.h"
#include "llvm/Analysis/LoopInfo.h"
#include "llvm/Analysis/TargetTransformInfo.h"
#include "llvm/Analysis/ValueTracking.h"
#include "llvm/IR/Dominators.h"
#include "llvm/IR/IRBuilder.h"
#include "llvm/IR/InstIterator.h"
#include "llvm/IR/IntrinsicInst.h"
#include "llvm/IR/Module.h"
#include "llvm/Passes/PassBuilder.h"
#include "llvm/Transforms/InstCombine/InstCombine.h"
#include "llvm/Transforms/Scalar/DeadStoreElimination.h"
#include "llvm/Transforms/Scalar/EarlyCSE.h"
#include "llvm/Transforms/Scalar/GVN.h"
#include "llvm/Transforms/Scalar/LICM.h"
#include "llvm/Transforms/Scalar/LoopPassManager.h"
#include "llvm/Transforms/Scalar/SROA.h"
#include "llvm/Transforms/Scalar/SimplifyCFG.h"
#include "llvm/Transforms/Utils/Cloning.h"
#include "llvm/Transforms/Utils/ModuleUtils.h"

#include <optional>

using namespace llvm;
using namespace llvm::kotlin;

#define DEBUG_TYPE "kotlin-remove-objects"

STATISTIC(NumAllocations, "Number of allocations seen");
STATISTIC(NumRemoved, "Number of allocations removed");
STATISTIC(NumStackRemoved, "Number of stack objects hidden from GC");
STATISTIC(NumTypesFolded, "Number of loads of a known type removed");
STATISTIC(NumRootSlots, "Number of slots added for references");
STATISTIC(NumInlined, "Number of calls inlined to remove an object");

static constexpr StringRef AllocName = "AllocInstance";
static constexpr StringRef EnterName = "EnterFrame";
static constexpr StringRef LeaveName = "LeaveFrame";
static constexpr StringRef SetCurrentName = "SetCurrentFrame";
static constexpr StringRef ToNativeName = "Kotlin_mm_switchThreadStateNative";
static constexpr StringRef ToRunnableName =
    "Kotlin_mm_switchThreadStateRunnable";
/// A local function of the runtime, so its name is mangled.
static constexpr StringRef BarrierName = "beforeHeapRefUpdateSlowPath";

/// Bigger objects stay in the heap.
static constexpr int64_t MaxObjectSize = 256;
/// Calls of functions with at most this many instructions are inlined when they
/// are all that keeps an object from being removed.
static constexpr unsigned MaxInlinedSize = 60;
/// An iterator, for example, needs two: `iterator()`, then `next()`.
static constexpr unsigned MaxInlineRounds = 4;

static StringRef calleeName(const Value *V) {
  auto *Call = dyn_cast<CallBase>(V);
  auto *Callee = Call ? Call->getCalledFunction() : nullptr;
  return Callee ? Callee->getName() : StringRef();
}

static bool isBarrier(const CallBase &Call) {
  return Call.getType()->isVoidTy() && Call.arg_size() > 0 &&
         calleeName(&Call).contains(BarrierName);
}

namespace {

/// The parts of `struct TypeInfo` of the runtime that matter here.
struct ObjectType {
  int64_t Size;
  SmallVector<int64_t, 4> References; // offsets

  static std::optional<ObjectType> of(Value *TypeInfo);
  bool overlapsReference(int64_t Offset, int64_t Bytes,
                         unsigned PtrSize) const {
    return any_of(References, [&](int64_t R) {
      return Offset < R + PtrSize && R < Offset + Bytes;
    });
  }
};

/// Knows which functions are worth inlining for the sake of an object.
class InlineCandidates {
public:
  explicit InlineCandidates(Module &M);
  /// Does the function return an object that has just been allocated?
  bool isFactory(const Function *F) const { return Factories.contains(F); }
  bool isSmall(const CallBase &Call);
  void changed(const Function &F) { Small.erase(&F); }

private:
  bool returnsNewObject(Function &F) const;
  SmallPtrSet<const Function *, 32> Factories;
  DenseMap<const Function *, bool> Small;
};

/// An object, and everything that is done with it.
struct Object {
  /// The call that allocates it, or the `alloca` of an object that the compiler
  /// has put on the stack. Or a call of a function that returns a new object,
  /// to find out whether that is worth inlining.
  Instruction *Root;
  ObjectType Type;
  /// Pointers into the object; the offset is unknown after a choice between
  /// this object and something else.
  MapVector<Instruction *, std::optional<int64_t>> Pointers;
  SmallVector<StoreInst *> SlotStores;
  SmallVector<std::pair<StoreInst *, int64_t>> ReferenceStores;
  SmallVector<CallBase *> Barriers;
  SmallVector<Instruction *> Atomics;
  /// Calls that get the object. Nothing else is in the way if there are any.
  SmallVector<CallBase *> Calls;
};

class ObjectRemover {
public:
  ObjectRemover(Function &F, LoopInfo &LI, InlineCandidates *Candidates)
      : F(F), LI(LI), DL(F.getDataLayout()), PtrSize(DL.getPointerSize()),
        Candidates(Candidates) {}
  bool run();

  /// Calls whose inlining will let objects be removed.
  SmallSetVector<CallBase *, 8> ToInline;

private:
  bool foldTypeLoads(Instruction *Root, Value *TypeInfo);
  bool isUnreadSlot(Value *Ptr);
  bool collectUses(Object &O);
  bool canAddFrame();
  Value *withoutObject(Object &O, Value *V, DenseMap<Value *, Value *> &Done);
  void remove(Object &O);
  void addFrame();
  void dropStackObjectLifetimes();

  Function &F;
  LoopInfo &LI;
  const DataLayout &DL;
  unsigned PtrSize;
  InlineCandidates *Candidates;
  std::optional<bool> CanAddFrame;
  /// Stores of references, with the number of the slot.
  SmallVector<std::pair<StoreInst *, unsigned>> Rooted;
  unsigned NumSlots = 0;
};

} // namespace

std::optional<ObjectType> ObjectType::of(Value *TypeInfo) {
  auto *Global = dyn_cast<GlobalVariable>(TypeInfo);
  if (!Global || !Global->isConstant() || !Global->hasDefinitiveInitializer())
    return std::nullopt;
  Constant *Init = Global->getInitializer();
  // The type information may be followed by the table of virtual functions.
  if (auto *First = Init->getAggregateElement(0u))
    if (First->getType()->isStructTy())
      Init = First;
  auto *Struct = dyn_cast<StructType>(Init->getType());
  if (!Struct || Struct->getNumElements() < 14)
    return std::nullopt;
  // `instanceSize_`, `objOffsets_`, `objOffsetsCount_` and `flags_`.
  auto Int = [&](unsigned Index) -> std::optional<int64_t> {
    auto *Value = dyn_cast<ConstantInt>(Init->getAggregateElement(Index));
    if (!Value)
      return std::nullopt;
    return Value->getSExtValue();
  };
  auto Size = Int(3), Count = Int(6), Flags = Int(13);
  // Arrays have a negative size.
  if (!Size || !Count || !Flags || *Size <= 0 || *Size > MaxObjectSize ||
      *Count < 0)
    return std::nullopt;
  // TF_OBJC_DYNAMIC, TF_KOTLIN_OBJC_CLASS, TF_HAS_FINALIZER.
  if (*Flags & (1 << 3 | 1 << 4 | 1 << 6))
    return std::nullopt;
  ObjectType Result;
  Result.Size = *Size;
  if (*Count) {
    auto *Offsets = dyn_cast<GlobalVariable>(
        Init->getAggregateElement(5)->stripPointerCasts());
    if (!Offsets || !Offsets->isConstant() || !Offsets->hasInitializer())
      return std::nullopt;
    for (int64_t I = 0; I < *Count; ++I) {
      auto *Offset = dyn_cast_or_null<ConstantInt>(
          Offsets->getInitializer()->getAggregateElement(I));
      if (!Offset)
        return std::nullopt;
      Result.References.push_back(Offset->getSExtValue());
    }
  }
  return Result;
}

/// Returns the type of an object the compiler has put on the stack: a constant
/// with the tag of stack objects, stored to the header.
static Value *typeOfStackObject(Value *Stored, const DataLayout &DL) {
  constexpr uint64_t StackTag = 3;
  uint64_t Tag = 0;
  while (true) {
    APInt Offset(
        DL.getIndexTypeSizeInBits(PointerType::get(Stored->getContext(), 0)),
        0);
    if (Stored->getType()->isPointerTy()) {
      Stored = Stored->stripAndAccumulateConstantOffsets(DL, Offset, true);
      Tag += Offset.getZExtValue();
    }
    if (isa<GlobalVariable>(Stored))
      return Tag == StackTag ? Stored : nullptr;
    auto *Op = dyn_cast<Operator>(Stored);
    if (!Op)
      return nullptr;
    switch (Op->getOpcode()) {
    case Instruction::IntToPtr:
    case Instruction::PtrToInt:
      Stored = Op->getOperand(0);
      break;
    case Instruction::Or:
    case Instruction::Add:
      if (auto *Value = dyn_cast<ConstantInt>(Op->getOperand(1))) {
        Tag += Value->getZExtValue();
        Stored = Op->getOperand(0);
        break;
      }
      return nullptr;
    default:
      return nullptr;
    }
  }
}

static Value *typeOfStackObject(AllocaInst &Alloca, const DataLayout &DL) {
  Value *Result = nullptr;
  for (auto *U : Alloca.users()) {
    auto *Store = dyn_cast<StoreInst>(U);
    if (!Store || Store->getPointerOperand() != &Alloca)
      continue;
    auto *Type = typeOfStackObject(Store->getValueOperand(), DL);
    if (!Type || (Result && Result != Type))
      return nullptr;
    Result = Type;
  }
  return Result;
}

/// The header points to the type, or to additional data that begins with a
/// pointer to the type. Either way, that pointer is known. This holds for
/// objects that stay as well.
bool ObjectRemover::foldTypeLoads(Instruction *Root, Value *TypeInfo) {
  SmallVector<LoadInst *> Loads;
  for (auto *U : Root->users()) {
    auto *Header = dyn_cast<LoadInst>(U);
    if (!Header || !Header->getType()->isIntegerTy())
      continue;
    for (auto *X : Header->users()) {
      auto *Mask = dyn_cast<BinaryOperator>(X);
      if (!Mask || Mask->getOpcode() != Instruction::And ||
          !isa<ConstantInt>(Mask->getOperand(1)) ||
          cast<ConstantInt>(Mask->getOperand(1))->getSExtValue() != ~int64_t(3))
        continue;
      for (auto *Ptr : Mask->users())
        if (isa<IntToPtrInst>(Ptr))
          for (auto *Y : Ptr->users())
            if (auto *Load = dyn_cast<LoadInst>(Y))
              if (Load->getType()->isPointerTy() ||
                  Load->getType()->isIntegerTy(PtrSize * 8))
                Loads.push_back(Load);
    }
  }
  for (auto *Load : Loads) {
    auto *Type = cast<Constant>(TypeInfo);
    if (Load->getType()->isIntegerTy())
      Type = ConstantExpr::getPtrToInt(Type, Load->getType());
    Load->replaceAllUsesWith(Type);
    Load->eraseFromParent();
    ++NumTypesFolded;
  }
  return !Loads.empty();
}

/// Whether this is a slot of a shadow stack frame that only GC reads.
bool ObjectRemover::isUnreadSlot(Value *Ptr) {
  int64_t Slot = 0;
  auto *Frame =
      dyn_cast<AllocaInst>(GetPointerBaseWithConstantOffset(Ptr, Slot, DL));
  if (!Frame)
    return false;
  bool Entered = false;
  SmallVector<std::pair<Value *, int64_t>> Worklist{{Frame, 0}};
  while (!Worklist.empty()) {
    auto [Address, Offset] = Worklist.pop_back_val();
    for (auto &Use : Address->uses()) {
      auto *User = cast<Instruction>(Use.getUser());
      if (auto *Gep = dyn_cast<GetElementPtrInst>(User)) {
        APInt GepOffset(DL.getIndexTypeSizeInBits(Gep->getType()), 0);
        if (!Gep->accumulateConstantOffset(DL, GepOffset))
          return false;
        Worklist.push_back({Gep, Offset + GepOffset.getSExtValue()});
      } else if (auto *Load = dyn_cast<LoadInst>(User)) {
        int64_t Bytes = DL.getTypeStoreSize(Load->getType());
        if (Offset < Slot + PtrSize && Slot < Offset + Bytes)
          return false;
      } else if (auto *Store = dyn_cast<StoreInst>(User)) {
        if (Store->getValueOperand() == Address)
          return false;
      } else if (isa<MemSetInst>(User)) {
        continue;
      } else if (auto *Intr = dyn_cast<IntrinsicInst>(User)) {
        if (!Intr->isLifetimeStartOrEnd())
          return false;
      } else if (auto *Call = dyn_cast<CallBase>(User)) {
        auto Name = calleeName(Call);
        if (Name == EnterName) {
          Entered = true;
          continue;
        }
        if (Name == LeaveName || Name == SetCurrentName || Offset != Slot)
          continue;
        // By convention, the last argument is where to put the result.
        if (!Call->isArgOperand(&Use) || !Call->getType()->isPointerTy() ||
            Call->getArgOperandNo(&Use) + 1 != Call->arg_size())
          return false;
      } else if (!isa<ICmpInst>(User)) {
        return false;
      }
    }
  }
  return Entered;
}

/// Finds out what is done with the object. Returns whether it can be removed.
bool ObjectRemover::collectUses(Object &O) {
  bool IsStack = isa<AllocaInst>(O.Root);
  // For the stack object, one memory location always has been used.
  auto *L = IsStack ? nullptr : LI.getLoopFor(O.Root->getParent());
  O.Pointers.insert({O.Root, 0});
  if (auto *Call = dyn_cast<CallBase>(O.Root);
      Call && !isUnreadSlot(Call->getArgOperand(Call->arg_size() - 1)))
    return false;
  for (unsigned I = 0; I < O.Pointers.size(); ++I) {
    auto *Ptr = (O.Pointers.begin() + I)->first;
    auto Offset = (O.Pointers.begin() + I)->second;
    for (auto &Use : Ptr->uses()) {
      auto *User = cast<Instruction>(Use.getUser());
      if (auto *Gep = dyn_cast<GetElementPtrInst>(User)) {
        APInt GepOffset(DL.getIndexTypeSizeInBits(Gep->getType()), 0);
        if (Use.getOperandNo() != 0 ||
            !Gep->accumulateConstantOffset(DL, GepOffset))
          return false;
        std::optional<int64_t> NewOffset;
        if (Offset)
          NewOffset = *Offset + GepOffset.getSExtValue();
        O.Pointers.insert({Gep, NewOffset});
      } else if (auto *Load = dyn_cast<LoadInst>(User)) {
        if (Load->isVolatile())
          return false;
        if (Load->isAtomic() && Offset)
          O.Atomics.push_back(Load);
      } else if (auto *Store = dyn_cast<StoreInst>(User)) {
        if (Store->isVolatile())
          return false;
        if (Use.getOperandNo() == 0) {
          if (isa<GetElementPtrInst>(Ptr) ||
              !isUnreadSlot(Store->getPointerOperand()))
            return false;
          O.SlotStores.push_back(Store);
          continue;
        }
        auto *Value = Store->getValueOperand();
        if (!Offset) {
          // It could be an object in the heap as well.
          if (!O.Type.References.empty())
            return false;
          continue;
        }
        int64_t Bytes = DL.getTypeStoreSize(Value->getType());
        if (Store->isAtomic())
          O.Atomics.push_back(Store);
        if (!O.Type.overlapsReference(*Offset, Bytes, PtrSize))
          continue;
        if (is_contained(O.Type.References, *Offset) &&
            Value->getType()->isPointerTy())
          O.ReferenceStores.push_back({Store, *Offset});
        else if (!isa<Constant>(Value) || !cast<Constant>(Value)->isNullValue())
          return false;
      } else if (auto *Cmp = dyn_cast<ICmpInst>(User)) {
        if (!Cmp->isEquality())
          return false;
      } else if (auto *Set = dyn_cast<MemSetInst>(User)) {
        auto *Value = dyn_cast<ConstantInt>(Set->getValue());
        if (Set->isVolatile() || !Offset || !Value || !Value->isZero() ||
            !isa<ConstantInt>(Set->getLength()))
          return false;
      } else if (isa<PHINode>(User) || isa<SelectInst>(User)) {
        // One memory location can't hold the objects of two iterations.
        if (L && (!L->contains(User) || L->getHeader() == User->getParent()))
          return false;
        O.Pointers.insert({User, std::nullopt});
      } else if (auto *Intr = dyn_cast<IntrinsicInst>(User)) {
        if (!Intr->isLifetimeStartOrEnd())
          return false;
      } else if (auto *Call = dyn_cast<CallBase>(User)) {
        if (isBarrier(*Call)) {
          if (!Offset)
            return false;
          O.Barriers.push_back(Call);
          continue;
        }
        if (!Candidates || IsStack || !Call->isArgOperand(&Use))
          return false;
        // Which virtual function that is will be known after inlining.
        bool Unknown =
            !Call->getCalledFunction() && calleeName(O.Root) != AllocName;
        if (!Unknown && !Candidates->isSmall(*Call))
          return false;
        O.Calls.push_back(Call);
      } else {
        return false;
      }
    }
  }
  if (!O.Calls.empty())
    return true;
  bool NeedsRoots = any_of(O.ReferenceStores, [](auto &S) {
    return !isa<Constant>(S.first->getValueOperand());
  });
  return !NeedsRoots || canAddFrame();
}

/// The frame with the references is the outermost one of the function, so that
/// landing pads, which restore the frame of the function, don't drop it.
bool ObjectRemover::canAddFrame() {
  if (CanAddFrame)
    return *CanAddFrame;
  CanAddFrame = false;
  auto *M = F.getParent();
  if (!M->getFunction(EnterName) || !M->getFunction(LeaveName))
    return false;
  SmallVector<Instruction *> ToNative, ToRunnable;
  for (auto &I : instructions(F)) {
    if (auto *Pad = dyn_cast<LandingPadInst>(&I)) {
      // Only code from Kotlin restores the frame.
      bool Restores = isa<ResumeInst>(Pad->getParent()->getTerminator()) ||
                      isa<UnreachableInst>(Pad->getParent()->getTerminator());
      for (auto &J : *Pad->getParent())
        Restores |= calleeName(&J) == SetCurrentName;
      if (!Restores)
        return false;
    }
    if (auto *Call = dyn_cast<CallInst>(&I)) {
      if (Call->isMustTailCall() || Call->canReturnTwice())
        return false;
      if (calleeName(Call) == ToNativeName)
        ToNative.push_back(Call);
      if (calleeName(Call) == ToRunnableName)
        ToRunnable.push_back(Call);
    }
    // The state of the thread, switched by inlined code of the runtime.
    if (auto *Store = dyn_cast<StoreInst>(&I))
      if (Store->isAtomic() &&
          Store->getValueOperand()->getType()->isIntegerTy(32))
        return false;
    if (auto *RMW = dyn_cast<AtomicRMWInst>(&I))
      if (RMW->getOperation() == AtomicRMWInst::Xchg &&
          RMW->getType()->isIntegerTy(32))
        return false;
  }
  // A function called from native code can't have a frame at its beginning.
  if (!ToRunnable.empty()) {
    DominatorTree DT(F);
    for (auto *Runnable : ToRunnable)
      if (none_of(ToNative,
                  [&](Instruction *N) { return DT.dominates(N, Runnable); }))
        return false;
  }
  CanAddFrame = true;
  return true;
}

/// What GC has to know of a pointer that is sometimes the removed object.
Value *ObjectRemover::withoutObject(Object &O, Value *V,
                                    DenseMap<Value *, Value *> &Done) {
  auto *I = dyn_cast<Instruction>(V);
  if (!I || !O.Pointers.contains(I))
    return V;
  if (auto It = Done.find(V); It != Done.end())
    return It->second;
  if (auto *Phi = dyn_cast<PHINode>(I)) {
    auto *New = PHINode::Create(Phi->getType(), Phi->getNumIncomingValues(), "",
                                Phi->getIterator());
    Done[V] = New;
    for (unsigned K = 0; K < Phi->getNumIncomingValues(); ++K)
      New->addIncoming(withoutObject(O, Phi->getIncomingValue(K), Done),
                       Phi->getIncomingBlock(K));
    return New;
  }
  if (auto *Select = dyn_cast<SelectInst>(I)) {
    auto *True = withoutObject(O, Select->getTrueValue(), Done);
    auto *False = withoutObject(O, Select->getFalseValue(), Done);
    return Done[V] = SelectInst::Create(Select->getCondition(), True, False, "",
                                        Select->getIterator());
  }
  return Done[V] = Constant::getNullValue(V->getType());
}

void ObjectRemover::remove(Object &O) {
  DenseMap<Value *, Value *> Done;
  for (auto *Store : O.SlotStores)
    Store->setOperand(0, withoutObject(O, Store->getValueOperand(), Done));
  for (auto *Barrier : O.Barriers)
    Barrier->eraseFromParent();
  for (auto *I : O.Atomics) {
    if (auto *Load = dyn_cast<LoadInst>(I))
      Load->setAtomic(AtomicOrdering::NotAtomic);
    else
      cast<StoreInst>(I)->setAtomic(AtomicOrdering::NotAtomic);
  }
  SmallDenseMap<int64_t, unsigned> SlotOf;
  for (auto [Store, Offset] : O.ReferenceStores) {
    // Constants are never collected. An old reference that stays in the slot
    // does no harm.
    if (isa<Constant>(Store->getValueOperand()))
      continue;
    auto [It, New] = SlotOf.insert({Offset, NumSlots});
    if (New)
      ++NumSlots;
    Rooted.push_back({Store, It->second});
  }
  auto *Alloc = dyn_cast<CallBase>(O.Root);
  if (!Alloc) {
    ++NumStackRemoved;
    return;
  }
  IRBuilder<> Entry(&*F.getEntryBlock().getFirstInsertionPt());
  uint64_t Size = alignTo(O.Type.Size, PtrSize);
  auto *Memory = Entry.CreateAlloca(ArrayType::get(Entry.getInt8Ty(), Size),
                                    nullptr, "object");
  Memory->setAlignment(Align(8));
  IRBuilder<> B(Alloc);
  B.CreateMemSet(Memory, B.getInt8(0), Size, Align(8));
  B.CreateAlignedStore(Alloc->getArgOperand(0), Memory, Align(PtrSize));
  B.CreateAlignedStore(ConstantPointerNull::get(B.getPtrTy()),
                       Alloc->getArgOperand(1), Align(PtrSize));
  Alloc->replaceAllUsesWith(Memory);
  Alloc->eraseFromParent();
  ++NumRemoved;
}

/// A slot may keep the address of a stack object the compiler has made for an
/// inlined function longer than that function runs. GC still looks at the
/// object, so its memory may not be used for anything else.
void ObjectRemover::dropStackObjectLifetimes() {
  SmallVector<Instruction *> Dropped;
  for (auto &I : instructions(F))
    if (auto *Alloca = dyn_cast<AllocaInst>(&I)) {
      bool IsObject = any_of(Alloca->users(), [&](User *U) {
        auto *Store = dyn_cast<StoreInst>(U);
        return Store && Store->getPointerOperand() == Alloca &&
               typeOfStackObject(Store->getValueOperand(), DL);
      });
      if (!IsObject)
        continue;
      for (auto *U : Alloca->users())
        if (auto *Intr = dyn_cast<IntrinsicInst>(U))
          if (Intr->isLifetimeStartOrEnd())
            Dropped.push_back(Intr);
    }
  for (auto *I : Dropped)
    I->eraseFromParent();
}

void ObjectRemover::addFrame() {
  dropStackObjectLifetimes();
  // GC reads the frame during calls, which LLVM doesn't expect of tail calls.
  for (auto &I : instructions(F))
    if (auto *Call = dyn_cast<CallInst>(&I))
      if (Call->isTailCall())
        Call->setTailCallKind(CallInst::TCK_None);
  auto *M = F.getParent();
  // `struct FrameOverlay` of the runtime: a pointer and two `int32_t`s.
  uint64_t Overlay = divideCeil(PtrSize + 2 * sizeof(int32_t), PtrSize);
  uint64_t Size = Overlay + NumSlots;
  IRBuilder<> B(&*F.getEntryBlock().getFirstNonPHIOrDbgOrAlloca());
  auto *Frame = B.CreateAlloca(B.getPtrTy(), B.getInt32(Size), "objectRefs");
  Frame->setAlignment(Align(8));
  auto Emit = [&](IRBuilder<> &B, StringRef Name) {
    auto *Callee = M->getFunction(Name);
    auto *Call = B.CreateCall(Callee, {Frame, B.getInt32(0), B.getInt32(Size)});
    Call->setCallingConv(Callee->getCallingConv());
    Call->setDoesNotThrow();
  };
  B.CreateMemSet(Frame, B.getInt8(0), Size * PtrSize, Align(8));
  Emit(B, EnterName);
  for (auto &BB : F)
    if (auto *Return = dyn_cast<ReturnInst>(BB.getTerminator())) {
      IRBuilder<> RB(Return);
      Emit(RB, LeaveName);
    }
  for (auto [Store, Slot] : Rooted) {
    IRBuilder<> SB(Store);
    auto *Address = SB.CreateConstInBoundsGEP1_64(SB.getInt8Ty(), Frame,
                                                  (Overlay + Slot) * PtrSize);
    SB.CreateAlignedStore(Store->getValueOperand(), Address, Align(PtrSize));
  }
  NumRootSlots += NumSlots;
}

bool ObjectRemover::run() {
  SmallVector<std::pair<Instruction *, Value *>> Roots;
  for (auto &I : instructions(F)) {
    if (auto *Alloca = dyn_cast<AllocaInst>(&I)) {
      if (auto *Type = typeOfStackObject(*Alloca, DL)) {
        // One that GC doesn't know of anymore is SROA's.
        bool HasSlot = any_of(Alloca->users(), [&](User *U) {
          auto *Store = dyn_cast<StoreInst>(U);
          return Store && Store->getValueOperand() == Alloca;
        });
        if (HasSlot)
          Roots.push_back({Alloca, Type});
      }
    } else if (calleeName(&I) == AllocName && isa<CallInst>(I)) {
      ++NumAllocations;
      auto *Type = cast<CallInst>(I).getArgOperand(0);
      if (isa<GlobalVariable>(Type))
        Roots.push_back({&I, Type});
    }
  }
  SmallVector<CallInst *> FactoryCalls;
  if (Candidates)
    for (auto &I : instructions(F))
      if (auto *Call = dyn_cast<CallInst>(&I))
        if (Candidates->isFactory(Call->getCalledFunction()) &&
            Candidates->isSmall(*Call))
          FactoryCalls.push_back(Call);
  if (Roots.empty() && FactoryCalls.empty())
    return false;
  bool Changed = false;
  for (auto [Root, Type] : Roots)
    Changed |= foldTypeLoads(Root, Type);
  // Cycles that aren't loops: iterations can't be told apart.
  ReversePostOrderTraversal<Function *> RPOT(&F);
  if (containsIrreducibleCFG<BasicBlock *>(RPOT, LI))
    return Changed;
  for (auto [Root, TypeInfo] : Roots) {
    auto Type = ObjectType::of(TypeInfo);
    if (!Type)
      continue;
    Object O{Root, std::move(*Type)};
    if (!collectUses(O))
      continue;
    if (!O.Calls.empty()) {
      ToInline.insert_range(O.Calls);
      continue;
    }
    remove(O);
    Changed = true;
  }
  for (auto *Call : FactoryCalls) {
    Object O{Call, ObjectType()};
    if (collectUses(O))
      ToInline.insert(Call);
  }
  if (NumSlots)
    addFrame();
  return Changed;
}

PreservedAnalyses RemoveObjectsPass::run(Function &F,
                                         FunctionAnalysisManager &AM) {
  if (!ObjectRemover(F, AM.getResult<LoopAnalysis>(F), nullptr).run())
    return PreservedAnalyses::all();
  PreservedAnalyses PA;
  PA.preserveSet<CFGAnalyses>();
  return PA;
}

InlineCandidates::InlineCandidates(Module &M) {
  for (bool Changed = true; Changed;) {
    Changed = false;
    for (auto &F : M)
      if (!F.isDeclaration() && F.getReturnType()->isPointerTy() &&
          !F.arg_empty() && !Factories.contains(&F) && returnsNewObject(F))
        Changed |= Factories.insert(&F).second;
  }
}

bool InlineCandidates::returnsNewObject(Function &F) const {
  SmallVector<Value *> Worklist;
  SmallPtrSet<Value *, 8> Visited;
  for (auto &BB : F)
    if (auto *Return = dyn_cast<ReturnInst>(BB.getTerminator()))
      Worklist.push_back(Return->getReturnValue());
  bool Found = false;
  while (!Worklist.empty()) {
    auto *V = Worklist.pop_back_val();
    if (!Visited.insert(V).second)
      continue;
    if (auto *Phi = dyn_cast<PHINode>(V)) {
      append_range(Worklist, Phi->incoming_values());
      continue;
    }
    if (calleeName(V) != AllocName &&
        !(isa<CallBase>(V) &&
          isFactory(cast<CallBase>(V)->getCalledFunction())))
      return false;
    Found = true;
  }
  return Found;
}

bool InlineCandidates::isSmall(const CallBase &Call) {
  auto *Callee = Call.getCalledFunction();
  if (!Callee || !isa<CallInst>(Call) || Callee == Call.getFunction() ||
      Call.isNoInline() || Call.isMustTailCall())
    return false;
  if (auto It = Small.find(Callee); It != Small.end())
    return It->second;
  auto Compute = [&] {
    if (Callee->isDeclaration() || Callee->isInterposable() ||
        Callee->isVarArg() || Callee->hasFnAttribute(Attribute::NoInline) ||
        Callee->hasFnAttribute(Attribute::OptimizeNone))
      return false;
    unsigned Size = 0;
    for (auto &BB : *Callee) {
      // Paths that throw aren't taken often, and stay calls.
      if (isa<UnreachableInst>(BB.getTerminator()))
        continue;
      for (auto &I : BB) {
        // Neither are safepoints and frames counted: most of them will go.
        auto Name = calleeName(&I);
        if (isa<PHINode>(I) || I.isDebugOrPseudoInst() ||
            I.isLifetimeStartOrEnd() || Name == EnterName ||
            Name == LeaveName || Name.starts_with("Kotlin_mm_safePoint"))
          continue;
        if (++Size > MaxInlinedSize)
          return false;
      }
    }
    return isInlineViable(*Callee).isSuccess();
  };
  return Small[Callee] = Compute();
}

static FunctionPassManager simplification() {
  FunctionPassManager FPM;
  FPM.addPass(SROAPass(SROAOptions::ModifyCFG));
  FPM.addPass(EarlyCSEPass(/*UseMemorySSA=*/true));
  FPM.addPass(SimplifyCFGPass());
  FPM.addPass(InstCombinePass());
  return FPM;
}

PreservedAnalyses InlineForObjectsPass::run(Module &M,
                                            ModuleAnalysisManager &AM) {
  auto &FAM = AM.getResult<FunctionAnalysisManagerModuleProxy>(M).getManager();
  InlineCandidates Candidates(M);
  auto Simplification = simplification();
  bool Changed = false;
  for (auto &F : M) {
    if (F.isDeclaration())
      continue;
    bool FunctionChanged = false;
    for (unsigned Round = 0;; ++Round) {
      ObjectRemover Remover(F, FAM.getResult<LoopAnalysis>(F),
                            Round < MaxInlineRounds ? &Candidates : nullptr);
      bool RoundChanged = Remover.run();
      for (auto *Call : Remover.ToInline) {
        auto *Callee = Call->getCalledFunction();
        // The runtime may be compiled for other features of the processor.
        if (!Callee || !AttributeFuncs::areInlineCompatible(F, *Callee) ||
            !FAM.getResult<TargetIRAnalysis>(F).areInlineCompatible(&F, Callee))
          continue;
        InlineFunctionInfo IFI;
        if (InlineFunction(*Call, IFI).isSuccess()) {
          AttributeFuncs::mergeAttributesForInlining(F, *Callee);
          ++NumInlined;
          RoundChanged = true;
        }
      }
      if (!RoundChanged)
        break;
      FunctionChanged = true;
      FAM.invalidate(F, PreservedAnalyses::none());
      FAM.invalidate(F, Simplification.run(F, FAM));
      if (Round > MaxInlineRounds)
        break;
    }
    if (FunctionChanged) {
      Candidates.changed(F);
      Changed = true;
    }
  }
  return Changed ? PreservedAnalyses::none() : PreservedAnalyses::all();
}

PreservedAnalyses KeepObjectsPass::run(Module &M, ModuleAnalysisManager &AM) {
  auto *Alloc = M.getFunction(AllocName);
  if (!Alloc)
    return PreservedAnalyses::all();
  Alloc->removeFnAttr(Attribute::AlwaysInline);
  Alloc->removeFnAttr(Attribute::InlineHint);
  Alloc->addFnAttr(Attribute::NoInline);
  // Interprocedural optimizations may not change the signature.
  appendToCompilerUsed(M, {Alloc});
  return PreservedAnalyses::none();
}

PreservedAnalyses InlineAllocationsPass::run(Module &M,
                                             ModuleAnalysisManager &AM) {
  auto *Alloc = M.getFunction(AllocName);
  if (!Alloc)
    return PreservedAnalyses::all();
  removeFromUsedLists(
      M, [&](Constant *C) { return C->stripPointerCasts() == Alloc; });
  Alloc->removeFnAttr(Attribute::NoInline);
  Alloc->addFnAttr(Attribute::AlwaysInline);
  return PreservedAnalyses::none();
}

void llvm::kotlin::removeObjectsInPipelines(PassBuilder &PB) {
  PB.registerOptimizerEarlyEPCallback(
      [](ModulePassManager &MPM, OptimizationLevel, ThinOrFullLTOPhase) {
        MPM.addPass(InlineForObjectsPass());
        // What the removed objects have hidden.
        FunctionPassManager FPM;
        FPM.addPass(GVNPass());
        FPM.addPass(SimplifyCFGPass());
        FPM.addPass(InstCombinePass());
        FPM.addPass(createFunctionToLoopPassAdaptor(LICMPass(LICMOptions()),
                                                    /*UseMemorySSA=*/true));
        FPM.addPass(DSEPass());
        MPM.addPass(createModuleToFunctionPassAdaptor(std::move(FPM)));
      });
}
