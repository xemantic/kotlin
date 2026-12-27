/*
 * Copyright 2010-2026 JetBrains s.r.o. and Kotlin Programming Language contributors.
 * Use of this source code is governed by the Apache 2.0 license that can be found in the license/LICENSE.txt file.
 */

package test.collections

import kotlin.random.Random
import kotlin.test.*

class HashMapTagsTest {
    private class Key(val id: Int, val hash: Int) {
        override fun equals(other: Any?): Boolean = other is Key && other.id == id
        override fun hashCode(): Int = hash
        override fun toString(): String = "$id#$hash"
    }

    /** Random operations on a [HashMap], compared with a list of pairs that is searched from the start. */
    private fun compareWithList(keys: Int, seed: Int, initialCapacity: Int, hashOf: (Int) -> Int) {
        val random = Random(seed)
        val map = HashMap<Key?, Int>(initialCapacity)
        val expected = mutableListOf<Pair<Int?, Int>>()
        fun key(id: Int?): Key? = id?.let { Key(it, hashOf(it)) }

        repeat(keys * 12) { step ->
            val id = random.nextInt(keys).takeIf { it != 0 } // null is a key, too
            val at = expected.indexOfFirst { it.first == id }
            val old = if (at < 0) null else expected[at].second
            assertEquals(old, map[key(id)])
            assertEquals(at >= 0, map.containsKey(key(id)))
            // Grows and shrinks in turns, so that there are removed keys to be compacted.
            if (random.nextInt(4) < if (step / (keys * 2) % 2 == 0) 3 else 1) {
                assertEquals(old, map.put(key(id), step))
                if (at < 0) expected.add(id to step) else expected[at] = id to step
            } else {
                assertEquals(old, map.remove(key(id)))
                if (at >= 0) expected.removeAt(at)
            }
            assertEquals(expected.size, map.size)
        }
        assertEquals(expected.toSet(), map.entries.map { it.key?.id to it.value }.toSet())
        for (entry in expected) assertEquals(entry.second, map[key(entry.first)])
        map.clear()
        for (id in 1..<keys) assertNull(map[key(id)])
    }

    private fun compareWithList(keys: Int, hashOf: (Int) -> Int) {
        for (initialCapacity in listOf(0, 1, 2, 3, 8, 100)) compareWithList(keys, seed = initialCapacity, initialCapacity, hashOf)
    }

    @Test
    fun differentHashCodes() = compareWithList(200) { it }

    @Test
    fun equalHashCodes() = compareWithList(40) { 42 }

    @Test
    fun fewHashCodes() = compareWithList(150) { it % 7 }

    @Test
    fun extremeHashCodes() = compareWithList(60) { if (it % 2 == 0) Int.MAX_VALUE - it else Int.MIN_VALUE + it }

    // The hash code is multiplied by an odd number, so these are told apart by their tags only while the map is small,
    // and by the numbers of their slots only when it is large.
    @Test
    fun hashCodesDifferingInHighBits() = compareWithList(200) { it shl 24 }
}
