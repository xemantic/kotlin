/*
 * Copyright 2010-2026 JetBrains s.r.o. and Kotlin Programming Language contributors.
 * Use of this source code is governed by the Apache 2.0 license that can be found in the license/LICENSE.txt file.
 */

package kotlin.internal

/**
 * Specifies that this function is called rarely, so that it should be neither inlined nor expected to be called.
 * It keeps the caller small enough for being inlined itself.
 *
 * Only Kotlin/Native makes use of it.
 */
@Target(AnnotationTarget.FUNCTION)
@Retention(AnnotationRetention.BINARY)
@SinceKotlin("2.5")
internal annotation class SlowPath
