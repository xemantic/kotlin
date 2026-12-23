// Copyright 2010-2026 JetBrains s.r.o. and Kotlin Programming Language
// contributors. Use of this source code is governed by the Apache 2.0 license
// that can be found in the license/LICENSE.txt file.

#include "RemoveAcyclicSafepoints.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/SetVector.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/ADT/Statistic.h"
#include "llvm/IR/InstIterator.h"
#include "llvm/IR/InstrTypes.h"
#include "llvm/IR/Module.h"

using namespace llvm;
using namespace llvm::kotlin;

#define DEBUG_TYPE "kotlin-remove-acyclic-sp"

STATISTIC(NumFunctions, "Number of functions with prologue safepoints");
STATISTIC(NumCleared, "Number of functions that need no prologue safepoint");

static constexpr StringRef PrologueSafepointName =
    "Kotlin_mm_safePointFunctionPrologue";

PreservedAnalyses RemoveAcyclicSafepointsPass::run(Module &M,
                                                   ModuleAnalysisManager &AM) {
  auto *Safepoint = M.getFunction(PrologueSafepointName);
  if (!Safepoint)
    return PreservedAnalyses::all();

  DenseMap<Function *, SmallVector<CallBase *>> Safepoints;
  for (auto *U : Safepoint->users())
    if (auto *Call = dyn_cast<CallBase>(U))
      if (Call->getCalledFunction() == Safepoint)
        Safepoints[Call->getFunction()].push_back(Call);
  NumFunctions += Safepoints.size();

  // A cycle through an indirect call, or through code outside of this module,
  // enters some function by its address. All other cycles consist of direct
  // calls: each has an edge that goes back to a function on the DFS stack.
  SmallPtrSet<Function *, 32> Needed;
  DenseMap<Function *, SmallVector<Function *>> Callees;
  for (auto &F : M) {
    if (F.isDeclaration())
      continue;
    if (!F.hasLocalLinkage() || F.hasAddressTaken())
      Needed.insert(&F);
    SmallSetVector<Function *, 8> Direct;
    for (auto &I : instructions(F))
      if (auto *Call = dyn_cast<CallBase>(&I))
        if (auto *Callee = Call->getCalledFunction())
          if (!Callee->isDeclaration())
            Direct.insert(Callee);
    Callees[&F].assign(Direct.begin(), Direct.end());
  }
  enum State { New, Active, Done };
  DenseMap<Function *, State> States;
  for (auto &Root : M) {
    if (Root.isDeclaration() || States.lookup(&Root) != New)
      continue;
    SmallVector<std::pair<Function *, size_t>> Stack{{&Root, 0}};
    States[&Root] = Active;
    while (!Stack.empty()) {
      auto &[F, Next] = Stack.back();
      auto &Edges = Callees[F];
      if (Next == Edges.size()) {
        States[F] = Done;
        Stack.pop_back();
        continue;
      }
      auto *Callee = Edges[Next++];
      auto State = States.lookup(Callee);
      if (State == Active) {
        // A function without its own safepoint can't break the cycle: then
        // every function that has one keeps it. Runtime is written in C++.
        if (Safepoints.count(Callee)) {
          Needed.insert(Callee);
        } else {
          for (auto &[OnStack, _] : reverse(Stack)) {
            Needed.insert(OnStack);
            if (OnStack == Callee)
              break;
          }
        }
      } else if (State == New) {
        States[Callee] = Active;
        Stack.push_back({Callee, 0});
      }
    }
  }

  bool Changed = false;
  for (auto &[F, Calls] : Safepoints) {
    if (Needed.contains(F))
      continue;
    ++NumCleared;
    for (auto *Call : Calls)
      Call->eraseFromParent();
    Changed = true;
  }
#ifndef NDEBUG
  errs() << "functions with prologue safepoints " << NumFunctions.getValue()
         << ", cleared " << NumCleared.getValue() << "\n";
#endif
  return Changed ? PreservedAnalyses::none() : PreservedAnalyses::all();
}
