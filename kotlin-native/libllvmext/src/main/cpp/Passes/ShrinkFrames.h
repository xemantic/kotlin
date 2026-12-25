// Copyright 2010-2026 JetBrains s.r.o. and Kotlin Programming Language
// contributors. Use of this source code is governed by the Apache 2.0 license
// that can be found in the license/LICENSE.txt file.

#pragma once

#include "llvm/IR/PassManager.h"

namespace llvm::kotlin {

/// Forbids inlining of the functions that maintain the shadow stack, so that
/// `ShrinkFramesPass` can still recognise them after all other optimizations.
class KeepFramesPass : public PassInfoMixin<KeepFramesPass> {
public:
  PreservedAnalyses run(Module &M, ModuleAnalysisManager &AM);
};

/// Makes shadow stack frames cheaper. Should be run after all inlinings:
///  - a frame whose slots are not used is removed;
///  - unused slots are removed from a frame;
///  - zeroing and entering a frame is moved down to the closest point that
///    dominates every use of its slots. Often it is a path that throws.
class ShrinkFramesPass : public PassInfoMixin<ShrinkFramesPass> {
public:
  PreservedAnalyses run(Function &F, FunctionAnalysisManager &AM);
};

/// Inlines what `KeepFramesPass` kept.
class InlineFramesPass : public PassInfoMixin<InlineFramesPass> {
public:
  PreservedAnalyses run(Module &M, ModuleAnalysisManager &AM);
};

} // namespace llvm::kotlin
