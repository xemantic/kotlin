/*
 * Copyright 2010-2026 JetBrains s.r.o. and Kotlin Programming Language contributors.
 * Use of this source code is governed by the Apache 2.0 license that can be found in the license/LICENSE.txt file.
 */

package test.text.regex

import kotlin.test.Test
import kotlin.test.assertEquals

/** A search skips the positions with a char that no match starts with. It must not skip any others. */
class FindFirstCharTest {
    private fun check(regex: Regex, text: String, vararg expected: String) =
        assertEquals(expected.toList(), regex.findAll(text).map { it.value }.toList(), "$regex in $text")

    @Test
    fun alternatives() {
        check(Regex("ab|[0-9]x|c"), "xab5x5cab", "ab", "5x", "c", "ab")
        check(Regex("a|(b|(?:c|\\d))"), "xa-b_c 1", "a", "b", "c", "1")
        check(Regex("a|"), "ba", "", "a", "")
    }

    @Test
    fun optionalStart() {
        check(Regex("a?b|x*y"), "bcabyxxy", "b", "ab", "y", "xxy")
        check(Regex("(a*)(b+|c)"), "aac-b-aa", "aac", "b")
        check(Regex("a*?b|z"), "aab-z", "aab", "z")
        check(Regex("a{0}b|z"), "ab-z", "b", "z")
    }

    @Test
    fun ignoreCase() {
        check(Regex("bot|SPIDER|[x-z]1", RegexOption.IGNORE_CASE), "BoT spider Y1", "BoT", "spider", "Y1")
        // The Kelvin sign and the long s have ASCII counterparts.
        check(Regex("\u212A|q", RegexOption.IGNORE_CASE), "k-K-Q", "k", "K", "Q")
        check(Regex("\u017Fa|q", RegexOption.IGNORE_CASE), "sa-SA", "sa", "SA")
    }

    @Test
    fun notAscii() {
        check(Regex("é|[α-ω]+|\uD83D\uDE00|b"), "aéβγ\uD83D\uDE00b", "é", "βγ", "\uD83D\uDE00", "b")
        check(Regex("[^a]|b"), "aéab", "é", "b")
    }

    @Test
    fun lookAround() {
        check(Regex("(?!a)\\w|-"), "ab-", "b", "-")
        check(Regex("(?<=a)\\w|-"), "abc-", "b", "-")
        check(Regex("(?=b)\\w|-"), "ab-", "b", "-")
    }

    @Test
    fun boundaries() {
        check(Regex("\\bb|c$|^a"), "ab b cc", "a", "b", "c")
        check(Regex("$|a"), "ba", "a", "")
    }

    @Test
    fun backReference() {
        check(Regex("(a|b)\\1|c"), "abbacaa", "bb", "c", "aa")
    }
}
