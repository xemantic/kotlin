# Performance fork

This branch, `perf/integration`, is upstream `master` with all the performance changes below. Each of them has a branch of its own, based on upstream
`master` and independent of the others, so that it can be proposed upstream alone.

| Branch | Change | Turn off with |
|---|---|---|
| `perf/native-shrink-frames` | Smaller shadow stack frames, or none | `-Xbinary=shrinkFrames=false` |
| `perf/native-acyclic-safepoints` | Prologue safepoints only on cycles of the call graph | `-Xbinary=removeAcyclicSafepoints=false` |
| `perf/native-strip-mine-safepoints` | One safepoint per 256 iterations in simple loops | `-Xbinary=stripMineSafepoints=false` |
| `perf/native-pgo` | Optimization with a recorded profile | off by default |
| `perf/native-thread-local-constants` | No file initialization for thread-local constants | |
| `perf/native-page-pool` | The allocator reuses freed pages (Linux) | |
| `perf/stdlib-grow-slow-path` | Growing a list or `StringBuilder` is a separate function | |
| `perf/stdlib-regex-first-char` | Regex search skips impossible positions | |
| `perf/stdlib-primitive-sort` | Faster sorting of primitive arrays | |
| `perf/stdlib-ascii-strings` | ASCII strings from bytes in one go (Base64) | |
| `perf/stdlib-plain-decimals` | Fast path for plain decimals in `toDouble()` (KT-89738) | |

`master` is an unchanged copy of upstream.

## Rules

- A fix goes to its topic branch first, and from there to `perf/integration` by a merge. Only `fork/` and resolved conflicts are changed here directly.
- `fork/update.sh upstream master` merges upstream into each topic, and all of them here. Published branches are never rebased.
- `git diff master...perf/<topic>` is the change to propose. A topic that upstream has taken is deleted.
- A change to frames, safepoints or the allocator needs, besides the usual tests, a run of real programs with
  `-Xbinary=gcSchedulerType=aggressive -Xbinary=runtimeAssertionsMode=panic`. Kotlin's own tests have missed errors that this finds.
