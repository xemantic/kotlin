# Why is Kotlin/Native slower than Rust?

Measured with the 50 benchmarks of [LangArena](https://github.com/kostya/LangArena) on one x86-64 Linux machine, Rust 1.97 (LLVM 22) against Kotlin 2.5.20-Beta1 with
the changes of this fork (LLVM 21), best of 2 runs. Before object removal, loop counters and hash tags were added, Kotlin took 2.0 times as long (geometric mean; 192 s against 82 s in sum).
With them, on upstream `master` of December 2026, it took 1.84 times as long (168 s against 82 s). With the faster search for
regular expressions, it took about 1.76 times as long, and with vector instructions for Base64 about 1.63 times. With faster string access and
number conversion, and the [fork of kotlinx.serialization](https://github.com/xemantic/kotlinx.serialization/tree/perf/integration/fork), it is **about 1.6 times** (135 s against 88 s; single runs). The gap is uneven: about half of the 50 are within 30 % of Rust or
faster. More than half of the additional seconds are in the programs where Rust uses a different
library: regular expressions, Base64, JSON and CSV. How much of that is the library and how much the machine code was not separated, except for regular expressions, see below.

## Causes, by evidence

| Cause | Evidence | Remedy | State |
|---|---|---|---|
| **Objects are allocated that inlining has made unnecessary.** Escape analysis runs before LLVM inlines. An object a function returns counts as escaping (`EscapeAnalysis.kt`: only the lifetimes `Stack` and `Global` are supported by the codegen), and nothing looks again after inlining. | The ray tracer allocates 14 objects per pixel path that are only written and read back. Without them: 8.2 to 2.3 s (Rust 1.5). | An LLVM pass after inlining that replaces such objects | done, `perf/native-remove-objects`: 7.8 to 2.3 s |
| **`for` over a list keeps its iterator.** `iterator()` and `next()` are too large to be inlined (frame, safepoint, two exceptions), so their types stay unknown, and each iteration checks them and calls. | Neural net, together with the cause above: 9.2 to 3.1 s (Rust 1.8) | The same pass, folding of the type of a new object, inlining of the iterators | done, same branch: 9.2 to 3.2 s |
| **Layout.** An `ArrayList` of objects is an array of pointers. | Binary tree in an arena: Rust with a `Box` per node takes as long as Kotlin (0.45 s against 0.38 to 0.55 s), Rust with flat nodes 0.06 to 0.09 s. Kotlin with a flat `IntArray` 0.22 to 0.26 s. | Value classes stored flat in arrays: a language feature, not a lowering problem | open |
| **Older LLVM.** | The CRC32 loop: LLVM 22 turns it into a table lookup, LLVM 21 can only recognize it. 0.93 against 0.30 s | LLVM 22 | open |
| **Signed indices.** `i % 8` for an `i` that can't be negative still handles negative numbers. | `i and 7` takes 20 % less time in the same loop | Tell LLVM that counters of `for` loops don't overflow | done, `perf/native-loop-counters`: SHA-256 takes 27 % less time |
| **Shadow stack frames** | see `perf/native-shrink-frames` | | partly done |
| **Safepoints in loops** | see `perf/native-strip-mine-safepoints`: the sieve takes 17 % less time | Loops with calls still have them | partly done |
| **Range checks in loops.** LLVM loaded the length of an array again in each iteration, so it could not take the check out. | Two checks per element in `Matmul`, see below | Load lengths before the loop, and let LLVM's `irce` split it | done for innermost loops, `perf/native-range-checks` |
| **Each call of C switches the thread's state twice**, with an atomic exchange each, so that the GC needn't wait for the C function. That is also done for functions that are over sooner than the switch. | A C function that loads a `long`, called in a loop: 10.5 ns | No switch for C functions without loops and calls, whose code is known | done, `perf/native-short-interop`: 0.5 ns |
| **Write barrier for a new object.** Storing a reference in a constructor checks whether GC is marking, though there is no old value to protect. | An unsafe build without any write barriers, not only those: 0.6 % faster on average over the programs that still ran correctly. Creating an object with 4 references took 8.8 instead of 8.9 ns, within the noise. | None needed | not worth it |
| **Hash maps load the keys they pass.** `HashMap` compared every key met while probing, each of them an object somewhere in memory. | A lookup alone, boxed `Long` keys: absent keys 17 to 81 % faster, the more the larger the map; present keys 3 to 5 % slower in small maps and 2 to 20 % faster in large ones | A tag from the hash code next to the index | done, `perf/stdlib-hash-tags` |
| **Regular expressions are tried at every position.** The nodes of a pattern call each other, once per char and position. | `Etc::LogParser`: 24 to 27 s against 0.43 s | A lazily built automaton, like in the `regex` crate of Rust | done, `perf/stdlib-linear-regex`: 2.0 to 2.5 s |

## Base64

Rust uses the crate `base64-simd` here, which has a version for AVX2 and chooses it at run time. The loops of Kotlin's library handled one group of
symbols after another with 12 bounds checks for each, and to decode a string looked up its encoding for every char. Now whole groups are handled in the runtime
with AVX2, SSE 4.1 or NEON, as it already does for the hash codes of strings (`perf/stdlib-base64-simd`):

| | Before | Now | Rust |
|---|---|---|---|
| `Base64::Encode` | 5.5 s | 1.2 s | 0.43 s |
| `Base64::Decode` | 7.9 s | 1.1 s | 0.46 s |

A quarter of the time to encode, and less than half of the time to decode, is now spent on Base64 itself. The rest is the conversion between bytes and a string with
two bytes per char, and clearing or copying memory. Rust's strings are the bytes themselves.

## Strings and JSON

`string[i]` and `string.length` decoded the header of the string for each char, to find out whether it has one or two bytes per char. Strings with one byte per char
only exist if the binary option `latin1Strings` is on, which the runtime knows as a constant (`perf/native-utf16-strings`). `CSV::Parse` takes about 15 % less time.

`Double.toString()` computed digit after digit for each number. A number with up to 15 digits now takes 75 instead of 223 ns, with the same
result for 247 million values (`perf/stdlib-double-to-string`).

| | Before | These two | And the fork of serialization | Rust |
|---|---|---|---|---|
| `Json::Generate` | 5.8 s | 3.6 s | 2.7 s | 0.5 s |
| `Json::ParseMapping` | 6.9 s | 6.1 s | 3.0 s | 0.6 s |
| `Json::ParseDom` | 3.6 s | 3.2 s | 3.4 s | 2.7 s |

What is left is spread over many small functions. Presumably the main reason is that `serde` generates code for each class and format, while kotlinx.serialization goes through
interfaces: an encoder, a descriptor and a serializer are called for each property. This was not measured separately.

## The searches, n-grams and LZW

`Graph::AStar` (3.4 times), `Maze::BFS` and `Maze::AStar` (2.6 to 2.8), `Distance::NGram` (2.9) and `Compress::LZWEncode` (2.3) were profiled.
In the searches and `NGram`, most samples of the main thread are at the first access to an object that has to come from memory: the cell of a maze, its array of neighbors,
an item of the heap, a boxed key. The programs in Rust have the cells, items and keys themselves in the vector or table, so this is layout again.
In `LZWEncode`, half of the time goes to searching the map, hashing strings and copying. `Etc::Words` (2.4) also spends time in the map, but was not looked at closely.

## Regular expressions

The 13 patterns of `Etc::LogParser` took 1917 ms for one pass over 7 million chars, now 192 ms, and 56 ms in Rust. Where chars have to be read one after another
through the table of the automaton, both take about the same: 14 ms each for `\d+\.\d+\.\d+\.35`. Presumably most of the rest is that Rust skips text
without a match with vector instructions, and that its text has one byte per char instead of two. This was not measured separately.

`Template::Regex` (2.4 times) gains nothing, because groups are still matched by the nodes, one virtual call or more per node and char.
Only a part of its time is in the regular expression at all, much of the rest is in the map, in allocation and in copying.

Defects of the nodes found by comparing random patterns with Java, which the automaton leaves as they are by not handling such patterns:

- A search for `.+` gave up at the first empty line: `Regex(".+").findAll("a\n\nb")` found only `a`. 2.5.20-Beta1 has this, too. Fixed in `fix/regex-dot-plus`.
- `x|a\s` was read as `x|a`, so `Regex("x|a\\s").find("a")` found `a` instead of nothing. 2.5.20-Beta1 has this, too. `Pattern.processAlternations` took a class
  like `\s` or `\d` after the letter for the end of the pattern, because `lookAhead` is 0 for both. Fixed in `fix/regex-letter-alternation`.
- With `MULTILINE`, `$` also matches between `\r` and `\n`.
- Reluctant and counted repetitions of groups of varying length, like `(\S{1,3})+?`, sometimes match less often than they have to.
- `ſ` matches `s` when ignoring case only at some places of a pattern.
- A group may keep what it matched in a failed attempt.

## Matrix multiplication and range checks

`sum += a[k] * b[k]` can't be vectorized, because the order of additions matters for the result. Each addition waits 3 cycles for the one before, with or without checks.
Rust with indices has the same two checks as Kotlin had, and takes as long. Without them (`zip`) Rust is as fast as C. Times of a separate program with 900 x 900 numbers, median of 5:

| | Kotlin before | Kotlin with `perf/native-range-checks` | Rust, indices | Rust, `zip` |
|---|---|---|---|---|
| Row by column, as in LangArena | 800 to 820 ms | 730 to 810 ms | 755 to 850 ms | 670 to 690 ms |
| Loops in the order i, k, j | 760 to 770 ms | 260 to 300 ms | | |

The second order adds to different sums one after another, so it can be vectorized once the checks are gone. The result is the same, bit by bit.
In C, rows that are allocated one by one cost up to 15 % as well, and the additional exit of a strip-mined loop about 5 %.

LangArena takes 3 % less time (geometric mean, medians of 3 runs each): `LZWEncode` 20 %, `Matmul::T4` 19 %, `Sieve` 17 %, `CacheSimulation` 15 %. Programs are 0.3 % larger.

Checks stay in loops that contain other loops, where the array is not the same in the whole loop, and where a condition or a call comes before the check in the loop.

Clang with `-march=haswell` takes 1.6 times as long as GCC here: it fuses multiplication and addition, and then each addition waits 5 cycles. Kotlin/Native doesn't fuse them.

## Reading the measurements

A benchmark can change by up to 20 % although its machine code is the same: `Compress::HuffDecode` did after a change to `HashMap`, 1.25 to 1.49 s in 7 runs each,
with an identical `run` function. Presumably it depends on where the code is placed. Smaller differences of a single benchmark are therefore no evidence
without a look at the machine code or a separate test.

## What the object-removing pass does not do

- Objects larger than 256 bytes, with finalizers, or used across iterations of a loop stay.
- Objects stay when a reference is stored through a choice of several objects.
- Programs are 2.7 % larger with it (LangArena).
