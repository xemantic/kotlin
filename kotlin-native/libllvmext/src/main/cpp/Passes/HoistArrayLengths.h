// Copyright 2010-2026 JetBrains s.r.o. and Kotlin Programming Language
// contributors. Use of this source code is governed by the Apache 2.0 license
// that can be found in the license/LICENSE.txt file.

#pragma once

#include "llvm/IR/PassManager.h"

namespace llvm::kotlin {

/// Loads the lengths of arrays before the innermost loops that use them. LLVM
/// can't do that itself if the loop has a safepoint or stores, which could
/// change the length as far as it knows, or if another check comes first. With
/// constant limits, `irce` can take the range checks out of the loop.
class HoistArrayLengthsPass : public PassInfoMixin<HoistArrayLengthsPass> {
public:
  PreservedAnalyses run(Function &F, FunctionAnalysisManager &AM);
};

} // namespace llvm::kotlin
