# Why is Kotlin/Native slower than Rust?

Measured with the 50 benchmarks of [LangArena](https://github.com/kostya/LangArena) on one x86-64 Linux machine, Rust 1.97 (LLVM 22) against Kotlin 2.5.20-Beta1 with
the changes of this fork (LLVM 21), best of 2 runs. **Kotlin takes 2.0 times as long** (geometric mean; 192 s against 82 s in sum), but the gap is
uneven: 23 of the 50 are within 30 % of Rust or faster. 63 % of the additional seconds are in eight programs where Rust uses a different
library: regular expressions, Base64, JSON and CSV. How much of that is the library and how much the machine code was not separated.

## Causes, by evidence

| Cause | Evidence | Remedy | State |
|---|---|---|---|
| **Objects are allocated that inlining has made unnecessary.** Escape analysis runs before LLVM inlines. An object a function returns counts as escaping (`EscapeAnalysis.kt`: only the lifetimes `Stack` and `Global` are supported by the codegen), and nothing looks again after inlining. | The ray tracer allocates 14 objects per pixel path that are only written and read back. Without them: 8.2 to 2.3 s (Rust 1.5). | An LLVM pass after inlining that replaces such objects | prototype |
| **`for` over a list keeps its iterator.** `iterator()` and `next()` are too large to be inlined (frame, safepoint, two exceptions), so their types stay unknown, and each iteration checks them and calls. | Neural net, together with the cause above: 9.2 to 3.1 s (Rust 1.8) | The same pass, folding of the type of a new object, inlining of the iterators | prototype |
| **Layout.** An `ArrayList` of objects is an array of pointers. | Binary tree in an arena: Rust with a `Box` per node takes as long as Kotlin (0.45 s against 0.38 to 0.55 s), Rust with flat nodes 0.06 to 0.09 s. Kotlin with a flat `IntArray` 0.22 to 0.26 s. | Value classes stored flat in arrays: a language feature, not a lowering problem | open |
| **Older LLVM.** | The CRC32 loop: LLVM 22 turns it into a table lookup, LLVM 21 can only recognize it. 0.93 against 0.30 s | LLVM 22 | open |
| **Signed indices.** `i % 8` for an `i` that can't be negative still handles negative numbers. | `i and 7` takes 20 % less time in the same loop | Tell LLVM that counters of `for` loops don't overflow | open |
| **Shadow stack frames** | see `perf/native-shrink-frames` | | partly done |
| **Safepoints in loops** | see `perf/native-strip-mine-safepoints`: the sieve takes 17 % less time | Loops with calls still have them | partly done |
| **Write barrier for a new object.** Storing a reference in a constructor checks whether GC is marking, though there is no old value to protect. | seen in the machine code, its cost was not measured | Leave it out for objects not yet visible to others | open |

Not explained yet: `Graph::AStar` (3.4 times), `Maze::BFS` and `Maze::AStar` (2.6 to 2.8), `Distance::NGram` (2.9), `Etc::Words` (2.4),
`Compress::LZWEncode` (2.3). They work with objects in queues and hash maps, so layout is a likely part of it.

## What the object-removing pass still needs

- **Safety.** The measured prototype does not keep objects alive that are referenced only from a removed object, so GC could free them. Their references
  have to go to slots of the frame. Limited to objects without references it is safe in this respect, and the ray tracer took about half the time (a rough measurement).
- It has to run after inlining but before vectorization. Run later, the vectorized accesses overlapped, and half of the gain was lost.
- `StackLocalsManager` clears stack objects through `ptrtoint` and `inttoptr`, which keeps LLVM from splitting them.
