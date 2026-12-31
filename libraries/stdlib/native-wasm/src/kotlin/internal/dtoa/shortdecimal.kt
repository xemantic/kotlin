/*
 * Copyright 2010-2026 JetBrains s.r.o. and Kotlin Programming Language contributors.
 * Use of this source code is governed by the Apache 2.0 license that can be found in the license/LICENSE.txt file.
 */

package kotlin.internal.dtoa

/** 10^0 .. 10^18, every one of them is exactly representable as a Double. */
private val POWERS_OF_TEN = doubleArrayOf(
    1e0, 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7, 1e8, 1e9, 1e10, 1e11, 1e12, 1e13, 1e14, 1e15, 1e16, 1e17, 1e18
)

/** The number of significant digits that a Double always preserves. */
private const val PRESERVED_DIGITS = 15

/**
 * Converts [value] to the shortest decimal that is parsed as the same number, if that has at most 15 digits, and otherwise returns `null`.
 * [value] must be in the range where no exponent is written: `1e-3 <= |value| < 1e7`.
 *
 * Different decimals of up to 15 digits are different numbers, so a decimal found here is the only one of that length.
 */
internal fun shortDecimalToString(value: Double): String? {
    val magnitude = if (value < 0) -value else value
    val powers = POWERS_OF_TEN

    // Negative for zeros after the decimal point.
    var integerDigits = if (magnitude >= 0.1) 0 else if (magnitude >= 0.01) -1 else -2
    if (integerDigits == 0) {
        while (magnitude >= powers[integerDigits]) integerDigits++
    }
    var fractionDigits = PRESERVED_DIGITS - integerDigits

    // If there is such a decimal, the product is less than 0.2 away from its digits: 0.12 for the difference between it and the value,
    // and 0.07 for the rounding of the product.
    var digits = (magnitude * powers[fractionDigits] + 0.5).toLong()
    // Both are exact, so this is what the decimal is parsed as.
    if (digits.toDouble() / powers[fractionDigits] != magnitude) return null

    // One digit is always written after the decimal point.
    if (fractionDigits > 8 && digits % 100_000_000 == 0L) {
        digits /= 100_000_000
        fractionDigits -= 8
    }
    if (fractionDigits > 4 && digits % 10_000 == 0L) {
        digits /= 10_000
        fractionDigits -= 4
    }
    while (fractionDigits > 1) {
        val shorter = digits / 10
        if (shorter * 10 != digits) break
        digits = shorter
        fractionDigits--
    }

    // The sign, up to 7 digits, the point, and up to 17 more.
    val chars = CharArray(26)
    var start = chars.size
    repeat(fractionDigits) {
        val rest = digits / 10
        chars[--start] = '0' + (digits - rest * 10).toInt()
        digits = rest
    }
    chars[--start] = '.'
    do {
        val rest = digits / 10
        chars[--start] = '0' + (digits - rest * 10).toInt()
        digits = rest
    } while (digits != 0L)
    if (value < 0) chars[--start] = '-'
    return chars.concatToString(start, chars.size)
}
