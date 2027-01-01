// Copyright 2010-2026 JetBrains s.r.o. and Kotlin Programming Language
// contributors. Use of this source code is governed by the Apache 2.0 license
// that can be found in the license/LICENSE.txt file.

#pragma once

#include "llvm/IR/PassManager.h"

namespace llvm::kotlin {

/// Calls short C functions without leaving the runnable thread state.
///
/// The switches to the native state and back allow the GC to go on while C code
/// runs. That isn't needed for a function that is known to end soon: one that
/// has no loops and calls nothing but functions of the same kind. Should be run
/// before the runtime and the bridges are inlined.
class RemoveShortInteropSwitchesPass
    : public PassInfoMixin<RemoveShortInteropSwitchesPass> {
public:
  PreservedAnalyses run(Module &M, ModuleAnalysisManager &AM);
};

} // namespace llvm::kotlin
