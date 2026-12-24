/*
 * Copyright 2010-2026 JetBrains s.r.o. and Kotlin Programming Language contributors.
 * Use of this source code is governed by the Apache 2.0 license that can be found in the license/LICENSE.txt file.
 */

package test.collections

import kotlin.random.Random
import kotlin.test.*

// The sorts of primitive arrays choose an algorithm by the size and by the contents.
class ArraySortingTest {
    private val sizes = listOf(0, 1, 2, 3, 23, 24, 25, 26, 100, 127, 128, 1000, 3000)

    private val patterns: List<Pair<String, (Int, Int, Random) -> Long>> = listOf(
        "random" to { _, _, random -> random.nextLong() },
        "few values" to { _, _, random -> random.nextLong(5) },
        "equal" to { _, _, _ -> 7 },
        "ascending" to { i, _, _ -> i.toLong() },
        "descending" to { i, size, _ -> (size - i).toLong() },
        "organ pipe" to { i, size, _ -> minOf(i, size - i).toLong() },
        "ascending runs" to { i, size, _ -> (i % (size / 5 + 1)).toLong() },
        "descending runs" to { i, size, _ -> -(i % (size / 7 + 1)).toLong() },
        "descending end" to { i, size, _ -> (if (i < size - 5) i else size - i).toLong() },
        "short runs" to { i, _, _ -> (i % 11).toLong() },
        "nearly sorted" to { i, size, random -> if (random.nextInt(50) == 0) random.nextLong(size.toLong()) else i.toLong() },
    )

    /** Compares with the sort of objects, in the whole array and in its part. */
    private fun <A, T : Comparable<T>> check(
        create: (LongArray) -> A, toList: (A) -> List<T>, sort: (A) -> Unit, sortPart: (A, Int, Int) -> Unit
    ) {
        val random = Random(42)
        for (size in sizes) for ([name, element] in patterns) {
            val source = LongArray(size) { element(it, size, random) }
            val expected = toList(create(source))
            val whole = create(source)
            sort(whole)
            assertEquals(expected.sorted(), toList(whole), "$name, $size")

            val from = size / 5
            val to = size - size / 7
            val part = create(source)
            sortPart(part, from, to)
            assertEquals(
                expected.subList(0, from) + expected.subList(from, to).sorted() + expected.subList(to, size),
                toList(part), "$name, $from until $to of $size"
            )
        }
    }

    @Test fun bytes() = check({ a -> ByteArray(a.size) { a[it].toByte() } }, { it.toList() }, { it.sort() }, { a, from, to -> a.sort(from, to) })
    @Test fun shorts() = check({ a -> ShortArray(a.size) { a[it].toShort() } }, { it.toList() }, { it.sort() }, { a, from, to -> a.sort(from, to) })
    @Test fun ints() = check({ a -> IntArray(a.size) { a[it].toInt() } }, { it.toList() }, { it.sort() }, { a, from, to -> a.sort(from, to) })
    @Test fun longs() = check({ it.copyOf() }, { it.toList() }, { it.sort() }, { a, from, to -> a.sort(from, to) })
    @Test fun chars() = check({ a -> CharArray(a.size) { a[it].toInt().toChar() } }, { it.toList() }, { it.sort() }, { a, from, to -> a.sort(from, to) })

    private fun toDouble(value: Long): Double = when (value % 9) {
        1L -> Double.NaN
        2L -> -0.0
        3L -> 0.0
        4L -> Double.NEGATIVE_INFINITY
        5L -> Double.POSITIVE_INFINITY
        else -> value / 3.0
    }

    // Lists of floating point numbers are compared by `equals`, which tells the zeros apart.
    @Test fun floats() {
        check({ a -> FloatArray(a.size) { toDouble(a[it]).toFloat() } }, { it.toList() }, { it.sort() }, { a, from, to -> a.sort(from, to) })
        check({ a -> FloatArray(a.size) { a[it].toFloat() } }, { it.toList() }, { it.sort() }, { a, from, to -> a.sort(from, to) })
    }

    @Test fun doubles() {
        check({ a -> DoubleArray(a.size) { toDouble(a[it]) } }, { it.toList() }, { it.sort() }, { a, from, to -> a.sort(from, to) })
        check({ a -> DoubleArray(a.size) { a[it].toDouble() } }, { it.toList() }, { it.sort() }, { a, from, to -> a.sort(from, to) })
    }

    // The middle element of every part is its greatest one.
    @Test fun badForMiddlePivot() {
        val size = 100_000
        val array = IntArray(size) { it }
        for (i in 0 until size) {
            val middle = i / 2
            val tmp = array[middle]
            array[middle] = array[i]
            array[i] = tmp
        }
        array.sort()
        for (i in 0 until size) assertEquals(i, array[i])
    }
}
