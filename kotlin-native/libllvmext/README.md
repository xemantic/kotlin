# libllvmext

Extensions on top of LLVM for Kotlin/Native.

`src/main/include` contains C headers extending LLVM C API. From these headers Kotlin/JVM bindings
are generated in [llvmInterop](../llvmInterop). Kotlin additions should be prefixed with `LLVMKotlin`.

`src/main/cpp` contains C++ sources. The sources should follow [LLVM coding convention](https://llvm.org/docs/CodingStandards.html).
Kotlin additions should be put inside `llvm::kotlin`.

For IDE support, use `:kotlin-native:compdb` to generate the Compilation Database in `kotlin-native/compile_commands.json` which is supported
by CLion and clangd.

[FileCheck](https://llvm.org/docs/CommandGuide/FileCheck.html) is used for testing custom LLVM passes.
Use `./gradlew :kotlin-native:libllvmext:test` to run all the tests.
The tests are declared in [testData/fileCheck](testData/fileCheck) as `.ll` files. The tests consist of
- `OPT:` and `FILECHECK:` directives to set additional arguments for `opt` and `FileCheck` tools
- LLVM code on which `opt` will be run
- `CHECK:` directives for `FileCheck`, which are run on the `opt` output;
  see also [`FileCheck` docs](https://llvm.org/docs/CommandGuide/FileCheck.html)) for additional `CHECK-*` directives
- output of `opt` can be found in `build/fileCheck/` with the same name as the test file.

To help with code formatting, [.clang-format](.clang-format) file is placed in this folder.
`:kotlin-native:libllvmext:clangFormat` task can be used to run
`git-clang-format -f $(git merge-base origin/master HEAD) -- kotlin-native/libllvmext/`, which will
format only the changed files. The task accepts optional `--parent=<branch>` (to specify a branch
other than `origin/master`) and `--interactive` (which adds `-p` flag to `git-clang-format` to
interactively accept or reject formatting patches).

## Custom LLVM passes

Custom LLVM passes live in the [Passes](src/main/cpp/Passes) directory:
- `HideSymbolsPass` (`kotlin-hide-symbols`): similar to `internalize` but makes symbols hidden instead
  of internal; the symbols remain visible during compilation, but are hidden by the linker in
  the final binary.
- `PrepareThreadSanitizerPass` (`kotlin-tsan`): function pass, that applies `sanitize_thread` attribute
  to all defined functions; can't simply be done in the code generator, because we want this applied to
  the runtime as well, which is shipped as LLVM bitcode.
- `PrepareStackProtectorPass` (`kotlin-ssp`): function pass, that applies `ssp` attribute to all defined
  functions; can be configured as `kotlin-ssp<strong>` or `kotlin-ssp<req>` to apply `sspstrong` or `sspreq`
  respectively; can't simply be done in the code generator, because we want this applied to the runtime
  as well, which is shipped as LLVM bitcode.
- `RemoveObjectsPass` (`kotlin-remove-objects`): function pass, that replaces objects that don't leave the function with
  stack memory, which SROA can split; their references get slots in a shadow stack frame. `InlineForObjectsPass`
  (`kotlin-inline-for-objects`) is a module pass, that also inlines small functions when their calls are all that keeps an
  object. `KeepObjectsPass` (`kotlin-keep-objects`) keeps allocations recognizable, and adds the removal to the default
  pipelines that follow it; `InlineAllocationsPass` (`kotlin-inline-allocations`) lets the remaining allocations be inlined.
  Needs `KeepFramesPass`.
- `RemoveRedundantSafepointsPass` (`kotlin-remove-sp`): function pass, that removes unnecessary prologue
  safepoints from functions; useful, when run after LLVM inlining; can be configured as
  `kotlin-remove-sp<inline>` to additionally inline the remaining safepoints.
- `ShrinkFramesPass` (`kotlin-shrink-frames`): function pass, that removes shadow stack frames and slots GC can't
  see, and enters the others only on the paths that need them. Needs `KeepFramesPass` (`kotlin-keep-frames`) before
  the optimizations, so that entering and leaving a frame are not inlined by then, and `InlineFramesPass`
  (`kotlin-inline-frames`) after it.
- `RemoveAcyclicSafepointsPass` (`kotlin-remove-acyclic-sp`): module pass, that keeps prologue safepoints only in
  functions on a cycle of the call graph. Needs the whole program.
- `StripMineSafepointsPass` (`kotlin-strip-mine-sp`): function pass, that moves safepoints out of the innermost
  loops that call nothing: such a loop gets an outer loop with the safepoint, and leaves for it after at most
  256 iterations. Needs `KeepLoopSafepointsPass` (`kotlin-keep-loop-sp`) before the optimizations, so that loop
  safepoints are not inlined by then, and `InlineLoopSafepointsPass` (`kotlin-inline-loop-sp`) after it.
- `RemoveShortInteropSwitchesPass` (`kotlin-remove-short-interop-switches`): module pass, that removes the switches of
  the thread state around calls of short C functions. Should be run before inlining.
- External calls checker instrumentation ([docs](../runtime/src/externalCallsChecker))
  - `ModuleCallsCheckerPass` (`kotlin-calls-checker-module`): module pass; creates module contructor; should be run after DCE
  - `CallsCheckerPass` (`kotlin-calls-checker`): function pass; performs the instrumentation
