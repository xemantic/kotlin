/*
 * Copyright 2010-2026 JetBrains s.r.o. and Kotlin Programming Language contributors.
 * Use of this source code is governed by the Apache 2.0 license that can be found in the license/LICENSE.txt file.
 */

package test.text

import kotlin.random.Random
import kotlin.test.*

class ShortDecimalTest {
    /** Inserts the decimal point into the digits, which is what the conversion has to find again. */
    private fun decimal(digits: Long, fractionDigits: Int): String {
        val all = digits.toString().padStart(fractionDigits + 1, '0')
        val fraction = all.takeLast(fractionDigits).trimEnd('0').ifEmpty { "0" }
        return all.dropLast(fractionDigits) + "." + fraction
    }

    @Test
    fun edges() {
        for (expected in listOf(
            "0.001", "0.00999999999999999", "0.01", "0.0999999999999999", "0.1", "0.3", "0.999999999999999", "1.0", "1.5", "9.99999999999999",
            "10.0", "100.0", "123456.789", "9999999.0", "9999999.99999999", "1000000.0", "0.00123456789012345", "0.1000000001", "20000.0001",
            // More than 15 digits.
            "0.30000000000000004", "0.1234567890123456", "0.0010000000000000002", "9999999.999999998", "1.0000000000000002",
            // With an exponent.
            "9.99E-4", "1.0E7", "1.23456789E8", "0.0"
        )) {
            assertEquals(expected, expected.toDouble().toString())
            assertEquals("-$expected", "-$expected".toDouble().toString())
        }
    }

    @Test
    fun decimals() {
        val random = Random(1)
        repeat(200_000) {
            val fractionDigits = random.nextInt(1, 18)
            var limit = 1L
            repeat(minOf(random.nextInt(1, 16), fractionDigits + 7)) { limit *= 10 }
            val expected = decimal(random.nextLong(limit), fractionDigits)
            val value = expected.toDouble()
            if (value >= 1e-3) assertEquals(expected, value.toString())
        }
    }

    @Test
    fun anyNumber() {
        val random = Random(2)
        repeat(50_000) {
            val value = random.nextDouble(-1.0, 1.0) * if (it % 2 == 0) 1.0 else 1e7
            val string = value.toString()
            assertEquals(value, string.toDouble(), string)
        }
    }
}
