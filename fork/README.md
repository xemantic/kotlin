# Performance fork

This branch, `perf/integration`, is upstream `master` with all the performance changes below. Each of them has a branch of its own, based on upstream
`master` and independent of the others unless noted, so that it can be proposed upstream alone.

| Branch | Change | Turn off with |
|---|---|---|
| `perf/native-shrink-frames` | Smaller shadow stack frames, or none | `-Xbinary=shrinkFrames=false` |
| `perf/native-remove-objects` | Objects that are local after inlining aren't allocated; based on `perf/native-shrink-frames` | `-Xbinary=removeObjects=false` |
| `perf/native-acyclic-safepoints` | Prologue safepoints only on cycles of the call graph | `-Xbinary=removeAcyclicSafepoints=false` |
| `perf/native-strip-mine-safepoints` | One safepoint per 256 iterations in simple loops | `-Xbinary=stripMineSafepoints=false` |
| `perf/native-loop-counters` | LLVM is told that counters of `for` loops don't overflow | |
| `perf/native-pgo` | Optimization with a recorded profile | off by default |
| `perf/native-thread-local-constants` | No file initialization for thread-local constants | |
| `perf/native-page-pool` | The allocator reuses freed pages (Linux) | |
| `perf/stdlib-grow-slow-path` | Growing a list or `StringBuilder` is a separate function | |
| `perf/stdlib-regex-first-char` | Regex search skips impossible positions | |
| `perf/stdlib-linear-regex` | Regex search with an automaton that reads the text once; based on `perf/stdlib-regex-first-char` | |
| `perf/stdlib-primitive-sort` | Faster sorting of primitive arrays | |
| `perf/stdlib-ascii-strings` | ASCII strings from bytes in one go (Base64) | |
| `perf/stdlib-plain-decimals` | Fast path for plain decimals in `toDouble()` (KT-89738) | |
| `perf/stdlib-hash-tags` | `HashMap` skips other keys without loading them | |

`master` is an unchanged copy of upstream.
`perf/integration-2.5.20-Beta1` has the same changes, except `perf/stdlib-plain-decimals`, `perf/native-remove-objects`, `perf/native-loop-counters`,
`perf/stdlib-hash-tags` and `perf/stdlib-linear-regex`, on top of that release. Kotlin's own native test suites passed there
in optimized mode. Of `perf/integration`, on 27 December 2026, the
suites `stdlibTest`, `gcTest`, `codegen-box`, `litmus-tests` and `stress` passed in optimized mode, except `testMemoryDump`, which failed before these changes, too.
So did LangArena, with and without GC stress. After `perf/stdlib-linear-regex` was added on 28 December, `stdlibTest` and LangArena
(without GC stress) passed again, and the library was compiled for Wasm, but not tested there.
[Why Kotlin/Native is slower than Rust](why-slower-than-rust.md) tells what is left.

A build that can link programs: `./gradlew -Pkotlin.native.enabled=true :kotlin-native:dist :kotlin-native:linux_x64PlatformLibs`

## Rules

- A fix goes to its topic branch first, and from there to `perf/integration` by a merge. Only `fork/` and resolved conflicts are changed here directly.
- `fork/update.sh upstream master` merges upstream into each topic, and all of them here. Published branches are never rebased.
- `git diff master...perf/<topic>` is the change to propose. A topic that upstream has taken is deleted.
- A change to frames, safepoints or the allocator needs, besides the usual tests, a run of real programs with
  `-Xbinary=gcSchedulerType=aggressive -Xbinary=runtimeAssertionsMode=panic`. Kotlin's own tests have missed errors that this finds.
