// Copyright 2010-2026 JetBrains s.r.o. and Kotlin Programming Language
// contributors. Use of this source code is governed by the Apache 2.0 license
// that can be found in the license/LICENSE.txt file.

#ifndef LIBLLVMEXT_REMOVE_OBJECTS_H
#define LIBLLVMEXT_REMOVE_OBJECTS_H

#include "llvm/IR/PassManager.h"

namespace llvm {
class PassBuilder;
}

namespace llvm::kotlin {

/// Replaces objects that don't leave the function with plain stack memory,
/// which SROA can split. The compiler's own escape analysis runs before LLVM
/// inlines, so it doesn't see most of them. The references in such an object
/// get slots in a shadow stack frame.
///
/// Needs `KeepObjectsPass` and `KeepFramesPass` before the optimizations.
struct RemoveObjectsPass : PassInfoMixin<RemoveObjectsPass> {
  PreservedAnalyses run(Function &F, FunctionAnalysisManager &AM);
};

/// Removes objects, and inlines small functions when their calls are all that
/// keeps an object from being removed: `iterator()` and `next()` of a list, for
/// example.
struct InlineForObjectsPass : PassInfoMixin<InlineForObjectsPass> {
  PreservedAnalyses run(Module &M, ModuleAnalysisManager &AM);
};

/// Keeps allocations recognizable during the optimizations.
struct KeepObjectsPass : PassInfoMixin<KeepObjectsPass> {
  PreservedAnalyses run(Module &M, ModuleAnalysisManager &AM);
};

/// Lets the remaining allocations be inlined.
struct InlineAllocationsPass : PassInfoMixin<InlineAllocationsPass> {
  PreservedAnalyses run(Module &M, ModuleAnalysisManager &AM);
};

/// Makes the default pipelines built by `PB` from now on remove objects: after
/// they have inlined and before they vectorize. Vectorized accesses to the
/// fields would keep the objects from being split.
void removeObjectsInPipelines(PassBuilder &PB);

} // namespace llvm::kotlin

#endif // LIBLLVMEXT_REMOVE_OBJECTS_H
