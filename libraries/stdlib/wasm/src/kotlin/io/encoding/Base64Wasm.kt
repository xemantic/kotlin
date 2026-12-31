/*
 * Copyright 2010-2026 JetBrains s.r.o. and Kotlin Programming Language contributors.
 * Use of this source code is governed by the Apache 2.0 license that can be found in the license/LICENSE.txt file.
 */

package kotlin.io.encoding

@SinceKotlin("1.8")
@kotlin.internal.InlineOnly
internal actual inline fun Base64.platformCharsToBytes(source: CharSequence, startIndex: Int, endIndex: Int): ByteArray {
    return charsToBytesImpl(source, startIndex, endIndex)
}

@SinceKotlin("2.5")
@kotlin.internal.InlineOnly
internal actual inline fun Base64.platformEncodeGroups(
    source: ByteArray,
    sourceOffset: Int,
    destination: ByteArray,
    destinationOffset: Int,
    groups: Int
) {
    encodeGroupsImpl(source, sourceOffset, destination, destinationOffset, groups)
}

@SinceKotlin("2.5")
@kotlin.internal.InlineOnly
internal actual inline fun Base64.platformDecodeGroups(
    source: ByteArray,
    sourceOffset: Int,
    destination: ByteArray,
    destinationOffset: Int,
    groups: Int
): Int {
    return decodeGroupsImpl(source, sourceOffset, destination, destinationOffset, groups)
}
