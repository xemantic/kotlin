/*
 * Copyright 2010-2026 JetBrains s.r.o. and Kotlin Programming Language contributors.
 * Use of this source code is governed by the Apache 2.0 license that can be found in the license/LICENSE.txt file.
 */

package test.text.regex

import kotlin.random.Random
import kotlin.test.*
import kotlin.text.regex.*

/** Compares searches in texts that are long enough for [LinearSearch] with trying to match at every position. */
class LinearSearchTest {
    private fun isSupported(pattern: String): Boolean = Pattern(pattern).let { SearchProgram.create(it.startNode, it.capturingGroups.size > 1) } != null

    private fun Regex.findAllSlowly(text: String): List<IntRange> = buildList {
        var start = 0
        while (start <= text.length) {
            val match = matchAt(text, start)
            if (match == null) {
                start++
            } else {
                add(match.range)
                start = maxOf(match.range.last, start) + 1
            }
        }
    }

    private fun check(pattern: String, text: String, vararg options: RegexOption) {
        assertTrue(isSupported(pattern), pattern)
        val regex = Regex(pattern, options.toSet())
        val expected = regex.findAllSlowly(text)
        assertTrue(expected.isNotEmpty(), "No match of $pattern")
        // The first search may still be done in the other way.
        repeat(2) {
            assertEquals(expected, regex.findAll(text).map { it.range }.toList(), pattern)
            assertEquals(expected, regex.findAll(StringBuilder(text)).map { it.range }.toList(), pattern)
        }
    }

    private fun randomText(chars: String, length: Int): String {
        val random = Random(chars.length * 31 + length)
        return CharArray(length) { chars[random.nextInt(chars.length)] }.concatToString()
    }

    @Test
    fun alternativesByPriority() {
        val text = randomText("abcd ", 5000)
        check("a|ab|abc", text)
        check("abc|ab|a", text)
        check("ab|b[cd]+|c a", text)
        check("(?:ab|a)(?:c|bcd)", text)
    }

    @Test
    fun repetitions() {
        val text = randomText("abc.\n", 5000)
        check("[ab]+c", text)
        check("[ab]+?c?", text)
        check("[ab]{2,4}", text)
        check("[ab]{2,4}?", text)
        check("a[^b]*b", text)
        check("a.*b", text)
        check("a.*?b", text)
        check(".+", text)
        check(".+b", text)
        check("[ab].+\\n", text)
        check("(?:ab|c)+a", text)
        check("(?:[ab]+\\.)+c", text)
        check("[abc]+\\.[abc]+\\.a", text)
    }

    @Test
    fun ignoreCase() {
        check("ab|C|[d-f]g", randomText("abcdefgABCDEFG", 5000), RegexOption.IGNORE_CASE)
        // The long s and the Kelvin sign.
        check("as|kb|sa", randomText("abskSK\u017F\u212A", 5000), RegexOption.IGNORE_CASE)
        val text = randomText("ab", 2000) + "\u017Fb"
        assertEquals("\u017Fb", Regex("s.", RegexOption.IGNORE_CASE).find(text)?.value)
    }

    @Test
    fun notAscii() {
        check("[α-ω]+é|[^a-zα-ωé]", randomText("abcαβγωéüж", 5000))
        // Many different chars.
        check("[\\u0100-\\u0fff]x", CharArray(20000) { if (it % 2 == 0) 'x' else (it / 2 % 5000).toChar() }.concatToString())
    }

    @Test
    fun surrogates() {
        val text = randomText("ab", 3000) + "\uD83D\uDE00c" + randomText("ab", 3000) + "\uDE00c"
        check("[^b]c", text)
        check(".c", text)
        check("ab|a.c", text)
    }

    @Test
    fun matchAtTheEnds() {
        val filler = "-".repeat(3000)
        for (length in 0..70) {
            check("[ab]c[de]", "acd" + "-".repeat(length) + "bce")
            check("[ab]c[de]", filler + "-".repeat(length) + "bce")
            check("[ab]c[de]", filler + "-".repeat(length) + "ace" + "bc")
        }
    }

    @Test
    fun firstString() {
        val text = randomText("abcd ", 5000)
        check("ab[cd]+", text)
        check("ab[cd]*?a", text)
        check("ab[^ ]* a", text)
        for (length in 0..70) check("ab[cd]e", "abd" + "-".repeat(length) + "abababce" + "-".repeat(3000 + length) + "abce" + "ab")
        check("ab[cd]", "ab\uD83D\uDE00abc\uDE00".repeat(300))
    }

    @Test
    fun manyStates() {
        // The automaton has to remember which of the last chars were an a, so it needs more states than are kept.
        check("a[ab]{12}c", randomText("aaabbbaaabbbc", 30000))
    }

    @Test
    fun groups() {
        val text = "<x>1</x> <y>22</y> ".repeat(200)
        val regex = Regex("[<](\\w)>(\\d+)</(\\w)>")
        assertTrue(isSupported(regex.pattern))
        repeat(2) {
            assertEquals(
                List(400) { if (it % 2 == 0) listOf("<x>1</x>", "x", "1", "x") else listOf("<y>22</y>", "y", "22", "y") },
                regex.findAll(text).map { it.groupValues }.toList()
            )
        }
        assertEquals("[x1] [y22] ".repeat(200), regex.replace(text, "[$1$2]"))
    }

    @Test
    fun noMatch() {
        val text = randomText("abc", 5000)
        assertNull(Regex("[ab]+d").find(text))
        assertNull(Regex("[ab]+d").find(text, text.length))
        assertFalse(Regex("d|[ab]{30}").containsMatchIn("ab".repeat(14).plus("c").repeat(100)))
    }

    /** The length of a group was wrong if a part of it was tried with another length after the group had ended. */
    @Test
    fun lengthOfGroup() {
        assertNull(Regex("(?:a{1,3}\\w){2}c").find("aaac"))
        assertEquals("aaaac", Regex("(?:a{1,3}\\w){2}c").find("aaaac")?.value)
    }

    @Test
    fun unsupportedPatterns() {
        for (pattern in listOf("a*", "a|", "(a)\\1", "^a", "a$", "\\ba", "(?=a)a", "(?!a)b", "(?<=a)b", "(?>a+)b", "a++b", "(?:ab?)+?c", "ab(c)")) {
            assertFalse(isSupported(pattern), pattern)
        }
    }
}
