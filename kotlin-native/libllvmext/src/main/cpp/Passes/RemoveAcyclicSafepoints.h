// Copyright 2010-2026 JetBrains s.r.o. and Kotlin Programming Language
// contributors. Use of this source code is governed by the Apache 2.0 license
// that can be found in the license/LICENSE.txt file.

#pragma once

#include "llvm/IR/PassManager.h"

namespace llvm::kotlin {

/// Keeps prologue safepoints only in enough functions to have one on every
/// cycle of the call graph. Loops have safepoints of their own, so a thread
/// still can't run forever without one. Should be run after all inlinings, on
/// the whole program.
class RemoveAcyclicSafepointsPass
    : public PassInfoMixin<RemoveAcyclicSafepointsPass> {
public:
  PreservedAnalyses run(Module &M, ModuleAnalysisManager &AM);
};

} // namespace llvm::kotlin
