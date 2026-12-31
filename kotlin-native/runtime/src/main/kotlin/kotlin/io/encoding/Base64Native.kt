/*
 * Copyright 2010-2026 JetBrains s.r.o. and Kotlin Programming Language contributors.
 * Use of this source code is governed by the Apache 2.0 license that can be found in the license/LICENSE.txt file.
 */

package kotlin.io.encoding

import kotlin.native.internal.GCUnsafeCall
import kotlin.native.internal.escapeAnalysis.Escapes

@SinceKotlin("1.8")
internal actual fun Base64.platformCharsToBytes(source: CharSequence, startIndex: Int, endIndex: Int): ByteArray {
    if (source !is String) return charsToBytesImpl(source, startIndex, endIndex)
    checkSourceBounds(source.length, startIndex, endIndex)
    val bytes = ByteArray(endIndex - startIndex)
    // The replacement byte must be an illegal symbol, see charsToBytesImpl.
    source.unsafeCopyToLatin1(startIndex, bytes, bytes.size, 0x3F)
    return bytes
}

/** The number of groups to process at once. The garbage collector can't pause the thread meanwhile. */
private const val maxGroups = 1 shl 16

@SinceKotlin("2.5")
internal actual fun Base64.platformEncodeGroups(
    source: ByteArray,
    sourceOffset: Int,
    destination: ByteArray,
    destinationOffset: Int,
    groups: Int
) {
    var done = 0
    while (done < groups) {
        val count = minOf(groups - done, maxGroups)
        unsafeEncodeGroups(
            source, sourceOffset + done * Base64.bytesPerGroup,
            destination, destinationOffset + done * Base64.symbolsPerGroup,
            count, isUrlSafe
        )
        done += count
    }
}

@SinceKotlin("2.5")
internal actual fun Base64.platformDecodeGroups(
    source: ByteArray,
    sourceOffset: Int,
    destination: ByteArray,
    destinationOffset: Int,
    groups: Int
): Int {
    // The caller decodes the rest, and is within the bounds unless it finds something wrong.
    val count = minOf(groups, (destination.size - destinationOffset) / Base64.bytesPerGroup, maxGroups)
    return unsafeDecodeGroups(source, sourceOffset, destination, destinationOffset, count, isUrlSafe)
}

@GCUnsafeCall("Kotlin_String_unsafeCopyToLatin1")
@Escapes.Nothing
private external fun String.unsafeCopyToLatin1(start: Int, destination: ByteArray, size: Int, replacement: Byte)

@GCUnsafeCall("Kotlin_Base64_unsafeEncodeGroups")
@Escapes.Nothing
private external fun unsafeEncodeGroups(
    source: ByteArray, sourceOffset: Int, destination: ByteArray, destinationOffset: Int, groups: Int, urlSafe: Boolean
)

@GCUnsafeCall("Kotlin_Base64_unsafeDecodeGroups")
@Escapes.Nothing
private external fun unsafeDecodeGroups(
    source: ByteArray, sourceOffset: Int, destination: ByteArray, destinationOffset: Int, groups: Int, urlSafe: Boolean
): Int
