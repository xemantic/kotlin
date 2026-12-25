// Copyright 2010-2026 JetBrains s.r.o. and Kotlin Programming Language
// contributors. Use of this source code is governed by the Apache 2.0 license
// that can be found in the license/LICENSE.txt file.

#pragma once

#include "llvm/IR/PassManager.h"

namespace llvm::kotlin {

/// Forbids inlining of loop safepoints, so that `StripMineSafepointsPass` can
/// still recognise them.
class KeepLoopSafepointsPass : public PassInfoMixin<KeepLoopSafepointsPass> {
public:
  PreservedAnalyses run(Module &M, ModuleAnalysisManager &AM);
};

/// Takes safepoints out of the innermost loops that call nothing. Such a loop
/// gets an outer loop with the safepoint, and leaves for it after a limited
/// number of iterations. If the loop never makes that many, the safepoint is
/// just removed. Without a call inside, the loop can be optimized like in C.
class StripMineSafepointsPass : public PassInfoMixin<StripMineSafepointsPass> {
public:
  PreservedAnalyses run(Function &F, FunctionAnalysisManager &AM);
};

/// Inlines the safepoints that `KeepLoopSafepointsPass` kept.
class InlineLoopSafepointsPass
    : public PassInfoMixin<InlineLoopSafepointsPass> {
public:
  PreservedAnalyses run(Module &M, ModuleAnalysisManager &AM);
};

} // namespace llvm::kotlin
