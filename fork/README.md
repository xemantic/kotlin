# Performance fork

This branch, `perf/integration`, is upstream `master` with all the performance changes below. Each of them has a branch of its own, based on upstream
`master` and independent of the others unless noted, so that it can be proposed upstream alone.

| Branch | Change | Turn off with |
|---|---|---|
| `perf/native-shrink-frames` | Smaller shadow stack frames, or none | `-Xbinary=shrinkFrames=false` |
| `perf/native-remove-objects` | Objects that are local after inlining aren't allocated; based on `perf/native-shrink-frames` | `-Xbinary=removeObjects=false` |
| `perf/native-acyclic-safepoints` | Prologue safepoints only on cycles of the call graph | `-Xbinary=removeAcyclicSafepoints=false` |
| `perf/native-strip-mine-safepoints` | One safepoint per 256 iterations in simple loops | `-Xbinary=stripMineSafepoints=false` |
| `perf/native-range-checks` | Range checks of arrays are taken out of the innermost loops; based on `perf/native-strip-mine-safepoints` | `-Xbinary=hoistRangeChecks=false` |
| `perf/native-short-interop` | Short C functions are called without switching the thread state | `-Xbinary=removeShortInteropSwitches=false` |
| `perf/native-loop-counters` | LLVM is told that counters of `for` loops don't overflow | |
| `perf/native-pgo` | Optimization with a recorded profile | off by default |
| `perf/native-thread-local-constants` | No file initialization for thread-local constants | |
| `perf/native-page-pool` | The allocator reuses freed pages (Linux) | |
| `perf/native-utf16-strings` | The encoding of a string isn't read if all are UTF-16 | |
| `perf/stdlib-double-to-string` | Doubles with up to 15 digits are converted to strings directly | |
| `perf/stdlib-grow-slow-path` | Growing a list or `StringBuilder` is a separate function | |
| `perf/stdlib-regex-first-char` | Regex search skips impossible positions | |
| `fix/regex-dot-plus` | A regex search for `.+` goes on after an empty line | |
| `fix/regex-letter-alternation` | An alternative like `a\s` in `x\|a\s` isn't cut off | |
| `perf/stdlib-linear-regex` | Regex search with an automaton that reads the text once; based on `perf/stdlib-regex-first-char` and `fix/regex-dot-plus` | |
| `perf/stdlib-primitive-sort` | Faster sorting of primitive arrays | |
| `perf/stdlib-ascii-strings` | ASCII strings from bytes in one go (Base64) | |
| `perf/stdlib-base64-simd` | Base64 with AVX2, SSE 4.1 or NEON; based on `perf/stdlib-ascii-strings` | |
| `perf/stdlib-plain-decimals` | Fast path for plain decimals in `toDouble()` (KT-89738) | |
| `perf/stdlib-hash-tags` | `HashMap` skips other keys without loading them | |

`master` is an unchanged copy of upstream.
`perf/integration-2.5.20-Beta1` has the same changes, except `perf/stdlib-plain-decimals`, `perf/native-remove-objects`, `perf/native-loop-counters`,
`perf/stdlib-hash-tags`, `perf/stdlib-linear-regex`, `perf/stdlib-base64-simd`, `perf/native-utf16-strings`, `perf/stdlib-double-to-string`, `perf/native-short-interop`, `perf/native-range-checks` and both `fix/...`, on top of that release. Kotlin's own native test suites passed there
in optimized mode. Of `perf/integration`, on 27 December 2026, the
suites `stdlibTest`, `gcTest`, `codegen-box`, `litmus-tests` and `stress` passed in optimized mode, except `testMemoryDump`, which failed before these changes, too.
So did LangArena, with and without GC stress. After `perf/stdlib-linear-regex` was added on 28 December, `stdlibTest` and LangArena
(without GC stress) passed again, and so they did after `perf/stdlib-base64-simd` and the other topics of 31 December, with the tests of the C++ runtime.
The library was compiled for Wasm, but not tested there.
With `perf/native-short-interop`, on 1 January 2027, the five suites passed again, and the C interop, codegen, GC and standalone tests of `:native:native.tests:test` ran
for the first time, in optimized mode. `testMemoryDump` passes there: it needs the platform libraries, which the task `gcTest` doesn't provide. One test fails,
`testSingle_tls_load`, because of `perf/native-shrink-frames`: it wants a single load of the thread's data in a function, and there are two now, on paths that exclude each
other. So each call still loads it at most once, and the most frequent path of that function no longer does. A program with many C calls ran correctly with GC stress. LangArena wasn't run again.
With `perf/native-range-checks`, on 2 January 2027, the five suites passed again, except `testMemoryDump` as above, and so did LangArena, with and without GC stress.
The tests of `:native:native.tests:test` weren't run again.
After upstream's changes up to 30 December were merged, on 2 January 2027, the five suites and LangArena passed again in the same way.
The suites start a compiler per core: with 8 cores and 15 GB of memory, add `-Pkotlin.test.junit5.maxParallelForks=4`, and run one suite at a time.
[Why Kotlin/Native is slower than Rust](why-slower-than-rust.md) tells what is left.

A build that can link programs: `./gradlew -Pkotlin.native.enabled=true :kotlin-native:dist :kotlin-native:linux_x64PlatformLibs`

## Rules

- Topics are called `perf/...`, or `fix/...` if they correct a result.
- A fix goes to its topic branch first, and from there to `perf/integration` by a merge. Only `fork/` and resolved conflicts are changed here directly.
- `fork/update.sh upstream master` merges upstream into each topic, and all of them here. Published branches are never rebased.
- `fork/status.sh upstream master fork` tells which topics lack upstream changes, are missing here, or aren't pushed.
- `git diff master...perf/<topic>` is the change to propose. A topic that upstream has taken is deleted.
- A change to frames, safepoints or the allocator needs, besides the usual tests, a run of real programs with
  `-Xbinary=gcSchedulerType=aggressive -Xbinary=runtimeAssertionsMode=panic`. Kotlin's own tests have missed errors that this finds.
