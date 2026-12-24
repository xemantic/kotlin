/*
 * Copyright 2010-2018 JetBrains s.r.o. Use of this source code is governed by the Apache 2.0 license
 * that can be found in the LICENSE file.
 */

package kotlin.collections


private fun <T: Comparable<T>> mergeSort(array: Array<T>, start: Int, endInclusive: Int) {
    @Suppress("UNCHECKED_CAST")
    val buffer = arrayOfNulls<Any?>(array.size) as Array<T>
    val result = mergeSort(array, buffer, start, endInclusive)
    if (result !== array) {
        for (i in start..endInclusive) array[i] = result[i]
    }
}

// Both start and end are inclusive indices.
private fun <T: Comparable<T>> mergeSort(array: Array<T>, buffer: Array<T>, start: Int, end: Int): Array<T> {
    if (start == end) {
        return array
    }

    val median = (start + end) / 2
    val left = mergeSort(array, buffer, start, median)
    val right = mergeSort(array, buffer, median + 1, end)

    val target = if (left === buffer) array else buffer

    // Merge.
    var leftIndex = start
    var rightIndex = median + 1
    for (i in start..end) {
        when {
            leftIndex <= median && rightIndex <= end -> {
                val leftValue = left[leftIndex]
                val rightValue = right[rightIndex]

                if (leftValue <= rightValue) {
                    target[i] = leftValue
                    leftIndex++
                } else {
                    target[i] = rightValue
                    rightIndex++
                }
            }
            leftIndex <= median -> {
                target[i] = left[leftIndex]
                leftIndex++
            }
            else /* rightIndex <= end */ -> {
                target[i] = right[rightIndex]
                rightIndex++
            }
        }
    }

    return target
}

// Sort with comparator.
private fun <T> mergeSort(array: Array<T>, start: Int, endInclusive: Int, comparator: Comparator<T>) {
    @Suppress("UNCHECKED_CAST")
    val buffer = arrayOfNulls<Any?>(array.size) as Array<T>
    val result = mergeSort(array, buffer, start, endInclusive, comparator)
    if (result !== array) {
        for (i in start..endInclusive) array[i] = result[i]
    }
}

// Both start and end are inclusive indices.
private fun <T> mergeSort(array: Array<T>, buffer: Array<T>, start: Int, end: Int, comparator: Comparator<T>): Array<T> {
    if (start == end) {
        return array
    }

    val median = (start + end) / 2
    val left = mergeSort(array, buffer, start, median, comparator)
    val right = mergeSort(array, buffer, median + 1, end, comparator)

    val target = if (left === buffer) array else buffer

    // Merge.
    var leftIndex = start
    var rightIndex = median + 1
    for (i in start..end) {
        when {
            leftIndex <= median && rightIndex <= end -> {
                val leftValue = left[leftIndex]
                val rightValue = right[rightIndex]

                if (comparator.compare(leftValue, rightValue) <= 0) {
                    target[i] = leftValue
                    leftIndex++
                } else {
                    target[i] = rightValue
                    rightIndex++
                }
            }
            leftIndex <= median -> {
                target[i] = left[leftIndex]
                leftIndex++
            }
            else /* rightIndex <= end */ -> {
                target[i] = right[rightIndex]
                rightIndex++
            }
        }
    }

    return target
}

private const val MAX_INSERTION_SORT_SIZE = 24

/** The average length from which it is worth to merge the runs of an array. */
private const val MIN_RUN_LENGTH = 32

/** Quicksort that gets deeper than this gives way to heapsort. */
private fun maxDepth(size: Int): Int = 2 * (32 - size.countLeadingZeroBits())

// ByteArray and BooleanArray ===============================================================
private fun countingSort(array: ByteArray, from: Int, to: Int) {
    val counts = IntArray(256)
    for (i in from until to) counts[array[i] + 128]++
    var index = from
    for (i in 0 until 256) {
        val next = index + counts[i]
        array.fill((i - 128).toByte(), index, next)
        index = next
    }
}

private fun insertionSort(array: ByteArray, from: Int, to: Int) {
    for (i in from + 1 until to) {
        val value = array[i]
        var j = i
        while (j > from && array[j - 1] > value) {
            array[j] = array[j - 1]
            j--
        }
        array[j] = value
    }
}

private fun countingSort(array: BooleanArray, from: Int, to: Int) {
    var falses = 0
    for (i in from until to) if (!array[i]) falses++
    array.fill(false, from, from + falses)
    array.fill(true, from + falses, to)
}

// ShortArray ===========================================================================
/** Sorts [from, to) unless it is made of many short runs. Returns `false` if it is, leaving the array unsorted. */
private fun mergeRuns(array: ShortArray, from: Int, to: Int): Boolean {
    // The ends of the ascending runs found so far.
    var ends = IntArray(8)
    var count = 0
    var start = from
    while (start < to) {
        var end = start + 1
        if (end < to && array[end] < array[start]) {
            while (end < to && array[end] < array[end - 1]) end++
            reverse(array, start, end)
        }
        while (end < to && array[end] >= array[end - 1]) end++
        if (end < to && end - from < MIN_RUN_LENGTH * (count + 1)) return false
        if (count == ends.size) ends = ends.copyOf(count * 2)
        ends[count++] = end
        start = end
    }
    if (count == 1) return true

    var source = array
    var sourceOffset = 0
    var target = ShortArray(to - from)
    var targetOffset = from
    while (count > 1) {
        var merged = 0
        var left = from
        for (i in 0 until count step 2) {
            val middle = ends[i]
            val right = if (i + 1 < count) ends[i + 1] else middle
            merge(source, sourceOffset, target, targetOffset, left, middle, right)
            ends[merged++] = right
            left = right
        }
        count = merged
        val previous = source
        source = target
        target = previous
        val previousOffset = sourceOffset
        sourceOffset = targetOffset
        targetOffset = previousOffset
    }
    if (source !== array) source.copyInto(array, from, 0, to - from)
    return true
}

/** The offsets are subtracted from the indices, as the buffer has no elements before `from`. */
private fun merge(
        source: ShortArray, sourceOffset: Int, target: ShortArray, targetOffset: Int, left: Int, middle: Int, right: Int) {
    var i = left - sourceOffset
    var j = middle - sourceOffset
    var k = left - targetOffset
    val iEnd = j
    val jEnd = right - sourceOffset
    while (i < iEnd && j < jEnd) {
        val a = source[i]
        val b = source[j]
        if (a <= b) {
            target[k++] = a
            i++
        } else {
            target[k++] = b
            j++
        }
    }
    if (i < iEnd) source.copyInto(target, k, i, iEnd)
    if (j < jEnd) source.copyInto(target, k, j, jEnd)
}

private fun reverse(array: ShortArray, from: Int, to: Int) {
    var i = from
    var j = to - 1
    while (i < j) {
        val tmp = array[i]
        array[i++] = array[j]
        array[j--] = tmp
    }
}

private fun insertionSort(array: ShortArray, from: Int, to: Int) {
    for (i in from + 1 until to) {
        val value = array[i]
        var j = i
        while (j > from) {
            val previous = array[j - 1]
            if (previous <= value) break
            array[j--] = previous
        }
        array[j] = value
    }
}

private fun heapSort(array: ShortArray, from: Int, to: Int) {
    val size = to - from
    for (i in size / 2 - 1 downTo 0) siftDown(array, from, i, size, array[from + i])
    for (last in size - 1 downTo 1) {
        val value = array[from + last]
        array[from + last] = array[from]
        siftDown(array, from, 0, last, value)
    }
}

private fun siftDown(array: ShortArray, from: Int, index: Int, size: Int, value: Short) {
    var i = index
    while (i < size / 2) {
        var child = 2 * i + 1
        if (child + 1 < size && array[from + child] < array[from + child + 1]) child++
        if (array[from + child] <= value) break
        array[from + i] = array[from + child]
        i = child
    }
    array[from + i] = value
}

private fun indexOfMedian(array: ShortArray, a: Int, b: Int, c: Int): Int {
    val x = array[a]
    val y = array[b]
    val z = array[c]
    return if (x < y) {
        if (y < z) b else if (x < z) c else a
    } else {
        if (x < z) a else if (y < z) c else b
    }
}

private fun indexOfPivot(array: ShortArray, from: Int, to: Int): Int {
    val step = (to - from) / 8
    val middle = from + step * 4
    if (to - from < 128) return indexOfMedian(array, from, middle, to - 1)
    return indexOfMedian(
            array,
            indexOfMedian(array, from, from + step, from + step * 2),
            indexOfMedian(array, middle - step, middle, middle + step),
            indexOfMedian(array, to - 1 - step * 2, to - 1 - step, to - 1))
}

/**
 * Moves the elements less than [pivot] to the start and returns the index after them.
 * There is no branch on the result of a comparison, as it would be mispredicted half of the time.
 */
private fun partitionLess(array: ShortArray, from: Int, to: Int, pivot: Short): Int {
    var less = from
    for (i in from until to) {
        val value = array[i]
        array[i] = array[less]
        array[less] = value
        less += if (value < pivot) 1 else 0
    }
    return less
}

private fun partitionLessOrEqual(array: ShortArray, from: Int, to: Int, pivot: Short): Int {
    var less = from
    for (i in from until to) {
        val value = array[i]
        array[i] = array[less]
        array[less] = value
        less += if (value <= pivot) 1 else 0
    }
    return less
}

private fun quickSort(array: ShortArray, start: Int, end: Int, first: Int, depth: Int) {
    var from = start
    var to = end
    var depthLeft = depth
    while (to - from > MAX_INSERTION_SORT_SIZE) {
        if (depthLeft-- == 0) {
            heapSort(array, from, to)
            return
        }
        val pivotIndex = indexOfPivot(array, from, to)
        val pivot = array[pivotIndex]
        array[pivotIndex] = array[from]
        array[from] = pivot
        // The element before `from` is not greater than any after it. If it equals the pivot, the pivot is the smallest one.
        if (from > first && array[from - 1] >= pivot) {
            from = partitionLessOrEqual(array, from + 1, to, pivot)
            continue
        }
        val middle = partitionLess(array, from + 1, to, pivot) - 1
        array[from] = array[middle]
        array[middle] = pivot
        if (middle - from < to - middle) {
            quickSort(array, from, middle, first, depthLeft)
            from = middle + 1
        } else {
            quickSort(array, middle + 1, to, first, depthLeft)
            to = middle
        }
    }
    insertionSort(array, from, to)
}

private fun sortNumbers(array: ShortArray, from: Int, to: Int) {
    if (to - from > MAX_INSERTION_SORT_SIZE && mergeRuns(array, from, to)) return
    quickSort(array, from, to, from, maxDepth(to - from))
}

// IntArray =============================================================================
/** Sorts [from, to) unless it is made of many short runs. Returns `false` if it is, leaving the array unsorted. */
private fun mergeRuns(array: IntArray, from: Int, to: Int): Boolean {
    // The ends of the ascending runs found so far.
    var ends = IntArray(8)
    var count = 0
    var start = from
    while (start < to) {
        var end = start + 1
        if (end < to && array[end] < array[start]) {
            while (end < to && array[end] < array[end - 1]) end++
            reverse(array, start, end)
        }
        while (end < to && array[end] >= array[end - 1]) end++
        if (end < to && end - from < MIN_RUN_LENGTH * (count + 1)) return false
        if (count == ends.size) ends = ends.copyOf(count * 2)
        ends[count++] = end
        start = end
    }
    if (count == 1) return true

    var source = array
    var sourceOffset = 0
    var target = IntArray(to - from)
    var targetOffset = from
    while (count > 1) {
        var merged = 0
        var left = from
        for (i in 0 until count step 2) {
            val middle = ends[i]
            val right = if (i + 1 < count) ends[i + 1] else middle
            merge(source, sourceOffset, target, targetOffset, left, middle, right)
            ends[merged++] = right
            left = right
        }
        count = merged
        val previous = source
        source = target
        target = previous
        val previousOffset = sourceOffset
        sourceOffset = targetOffset
        targetOffset = previousOffset
    }
    if (source !== array) source.copyInto(array, from, 0, to - from)
    return true
}

/** The offsets are subtracted from the indices, as the buffer has no elements before `from`. */
private fun merge(
        source: IntArray, sourceOffset: Int, target: IntArray, targetOffset: Int, left: Int, middle: Int, right: Int) {
    var i = left - sourceOffset
    var j = middle - sourceOffset
    var k = left - targetOffset
    val iEnd = j
    val jEnd = right - sourceOffset
    while (i < iEnd && j < jEnd) {
        val a = source[i]
        val b = source[j]
        if (a <= b) {
            target[k++] = a
            i++
        } else {
            target[k++] = b
            j++
        }
    }
    if (i < iEnd) source.copyInto(target, k, i, iEnd)
    if (j < jEnd) source.copyInto(target, k, j, jEnd)
}

private fun reverse(array: IntArray, from: Int, to: Int) {
    var i = from
    var j = to - 1
    while (i < j) {
        val tmp = array[i]
        array[i++] = array[j]
        array[j--] = tmp
    }
}

private fun insertionSort(array: IntArray, from: Int, to: Int) {
    for (i in from + 1 until to) {
        val value = array[i]
        var j = i
        while (j > from) {
            val previous = array[j - 1]
            if (previous <= value) break
            array[j--] = previous
        }
        array[j] = value
    }
}

private fun heapSort(array: IntArray, from: Int, to: Int) {
    val size = to - from
    for (i in size / 2 - 1 downTo 0) siftDown(array, from, i, size, array[from + i])
    for (last in size - 1 downTo 1) {
        val value = array[from + last]
        array[from + last] = array[from]
        siftDown(array, from, 0, last, value)
    }
}

private fun siftDown(array: IntArray, from: Int, index: Int, size: Int, value: Int) {
    var i = index
    while (i < size / 2) {
        var child = 2 * i + 1
        if (child + 1 < size && array[from + child] < array[from + child + 1]) child++
        if (array[from + child] <= value) break
        array[from + i] = array[from + child]
        i = child
    }
    array[from + i] = value
}

private fun indexOfMedian(array: IntArray, a: Int, b: Int, c: Int): Int {
    val x = array[a]
    val y = array[b]
    val z = array[c]
    return if (x < y) {
        if (y < z) b else if (x < z) c else a
    } else {
        if (x < z) a else if (y < z) c else b
    }
}

private fun indexOfPivot(array: IntArray, from: Int, to: Int): Int {
    val step = (to - from) / 8
    val middle = from + step * 4
    if (to - from < 128) return indexOfMedian(array, from, middle, to - 1)
    return indexOfMedian(
            array,
            indexOfMedian(array, from, from + step, from + step * 2),
            indexOfMedian(array, middle - step, middle, middle + step),
            indexOfMedian(array, to - 1 - step * 2, to - 1 - step, to - 1))
}

/**
 * Moves the elements less than [pivot] to the start and returns the index after them.
 * There is no branch on the result of a comparison, as it would be mispredicted half of the time.
 */
private fun partitionLess(array: IntArray, from: Int, to: Int, pivot: Int): Int {
    var less = from
    for (i in from until to) {
        val value = array[i]
        array[i] = array[less]
        array[less] = value
        less += if (value < pivot) 1 else 0
    }
    return less
}

private fun partitionLessOrEqual(array: IntArray, from: Int, to: Int, pivot: Int): Int {
    var less = from
    for (i in from until to) {
        val value = array[i]
        array[i] = array[less]
        array[less] = value
        less += if (value <= pivot) 1 else 0
    }
    return less
}

private fun quickSort(array: IntArray, start: Int, end: Int, first: Int, depth: Int) {
    var from = start
    var to = end
    var depthLeft = depth
    while (to - from > MAX_INSERTION_SORT_SIZE) {
        if (depthLeft-- == 0) {
            heapSort(array, from, to)
            return
        }
        val pivotIndex = indexOfPivot(array, from, to)
        val pivot = array[pivotIndex]
        array[pivotIndex] = array[from]
        array[from] = pivot
        // The element before `from` is not greater than any after it. If it equals the pivot, the pivot is the smallest one.
        if (from > first && array[from - 1] >= pivot) {
            from = partitionLessOrEqual(array, from + 1, to, pivot)
            continue
        }
        val middle = partitionLess(array, from + 1, to, pivot) - 1
        array[from] = array[middle]
        array[middle] = pivot
        if (middle - from < to - middle) {
            quickSort(array, from, middle, first, depthLeft)
            from = middle + 1
        } else {
            quickSort(array, middle + 1, to, first, depthLeft)
            to = middle
        }
    }
    insertionSort(array, from, to)
}

private fun sortNumbers(array: IntArray, from: Int, to: Int) {
    if (to - from > MAX_INSERTION_SORT_SIZE && mergeRuns(array, from, to)) return
    quickSort(array, from, to, from, maxDepth(to - from))
}

// LongArray ============================================================================
/** Sorts [from, to) unless it is made of many short runs. Returns `false` if it is, leaving the array unsorted. */
private fun mergeRuns(array: LongArray, from: Int, to: Int): Boolean {
    // The ends of the ascending runs found so far.
    var ends = IntArray(8)
    var count = 0
    var start = from
    while (start < to) {
        var end = start + 1
        if (end < to && array[end] < array[start]) {
            while (end < to && array[end] < array[end - 1]) end++
            reverse(array, start, end)
        }
        while (end < to && array[end] >= array[end - 1]) end++
        if (end < to && end - from < MIN_RUN_LENGTH * (count + 1)) return false
        if (count == ends.size) ends = ends.copyOf(count * 2)
        ends[count++] = end
        start = end
    }
    if (count == 1) return true

    var source = array
    var sourceOffset = 0
    var target = LongArray(to - from)
    var targetOffset = from
    while (count > 1) {
        var merged = 0
        var left = from
        for (i in 0 until count step 2) {
            val middle = ends[i]
            val right = if (i + 1 < count) ends[i + 1] else middle
            merge(source, sourceOffset, target, targetOffset, left, middle, right)
            ends[merged++] = right
            left = right
        }
        count = merged
        val previous = source
        source = target
        target = previous
        val previousOffset = sourceOffset
        sourceOffset = targetOffset
        targetOffset = previousOffset
    }
    if (source !== array) source.copyInto(array, from, 0, to - from)
    return true
}

/** The offsets are subtracted from the indices, as the buffer has no elements before `from`. */
private fun merge(
        source: LongArray, sourceOffset: Int, target: LongArray, targetOffset: Int, left: Int, middle: Int, right: Int) {
    var i = left - sourceOffset
    var j = middle - sourceOffset
    var k = left - targetOffset
    val iEnd = j
    val jEnd = right - sourceOffset
    while (i < iEnd && j < jEnd) {
        val a = source[i]
        val b = source[j]
        if (a <= b) {
            target[k++] = a
            i++
        } else {
            target[k++] = b
            j++
        }
    }
    if (i < iEnd) source.copyInto(target, k, i, iEnd)
    if (j < jEnd) source.copyInto(target, k, j, jEnd)
}

private fun reverse(array: LongArray, from: Int, to: Int) {
    var i = from
    var j = to - 1
    while (i < j) {
        val tmp = array[i]
        array[i++] = array[j]
        array[j--] = tmp
    }
}

private fun insertionSort(array: LongArray, from: Int, to: Int) {
    for (i in from + 1 until to) {
        val value = array[i]
        var j = i
        while (j > from) {
            val previous = array[j - 1]
            if (previous <= value) break
            array[j--] = previous
        }
        array[j] = value
    }
}

private fun heapSort(array: LongArray, from: Int, to: Int) {
    val size = to - from
    for (i in size / 2 - 1 downTo 0) siftDown(array, from, i, size, array[from + i])
    for (last in size - 1 downTo 1) {
        val value = array[from + last]
        array[from + last] = array[from]
        siftDown(array, from, 0, last, value)
    }
}

private fun siftDown(array: LongArray, from: Int, index: Int, size: Int, value: Long) {
    var i = index
    while (i < size / 2) {
        var child = 2 * i + 1
        if (child + 1 < size && array[from + child] < array[from + child + 1]) child++
        if (array[from + child] <= value) break
        array[from + i] = array[from + child]
        i = child
    }
    array[from + i] = value
}

private fun indexOfMedian(array: LongArray, a: Int, b: Int, c: Int): Int {
    val x = array[a]
    val y = array[b]
    val z = array[c]
    return if (x < y) {
        if (y < z) b else if (x < z) c else a
    } else {
        if (x < z) a else if (y < z) c else b
    }
}

private fun indexOfPivot(array: LongArray, from: Int, to: Int): Int {
    val step = (to - from) / 8
    val middle = from + step * 4
    if (to - from < 128) return indexOfMedian(array, from, middle, to - 1)
    return indexOfMedian(
            array,
            indexOfMedian(array, from, from + step, from + step * 2),
            indexOfMedian(array, middle - step, middle, middle + step),
            indexOfMedian(array, to - 1 - step * 2, to - 1 - step, to - 1))
}

/**
 * Moves the elements less than [pivot] to the start and returns the index after them.
 * There is no branch on the result of a comparison, as it would be mispredicted half of the time.
 */
private fun partitionLess(array: LongArray, from: Int, to: Int, pivot: Long): Int {
    var less = from
    for (i in from until to) {
        val value = array[i]
        array[i] = array[less]
        array[less] = value
        less += if (value < pivot) 1 else 0
    }
    return less
}

private fun partitionLessOrEqual(array: LongArray, from: Int, to: Int, pivot: Long): Int {
    var less = from
    for (i in from until to) {
        val value = array[i]
        array[i] = array[less]
        array[less] = value
        less += if (value <= pivot) 1 else 0
    }
    return less
}

private fun quickSort(array: LongArray, start: Int, end: Int, first: Int, depth: Int) {
    var from = start
    var to = end
    var depthLeft = depth
    while (to - from > MAX_INSERTION_SORT_SIZE) {
        if (depthLeft-- == 0) {
            heapSort(array, from, to)
            return
        }
        val pivotIndex = indexOfPivot(array, from, to)
        val pivot = array[pivotIndex]
        array[pivotIndex] = array[from]
        array[from] = pivot
        // The element before `from` is not greater than any after it. If it equals the pivot, the pivot is the smallest one.
        if (from > first && array[from - 1] >= pivot) {
            from = partitionLessOrEqual(array, from + 1, to, pivot)
            continue
        }
        val middle = partitionLess(array, from + 1, to, pivot) - 1
        array[from] = array[middle]
        array[middle] = pivot
        if (middle - from < to - middle) {
            quickSort(array, from, middle, first, depthLeft)
            from = middle + 1
        } else {
            quickSort(array, middle + 1, to, first, depthLeft)
            to = middle
        }
    }
    insertionSort(array, from, to)
}

private fun sortNumbers(array: LongArray, from: Int, to: Int) {
    if (to - from > MAX_INSERTION_SORT_SIZE && mergeRuns(array, from, to)) return
    quickSort(array, from, to, from, maxDepth(to - from))
}

// CharArray ============================================================================
/** Sorts [from, to) unless it is made of many short runs. Returns `false` if it is, leaving the array unsorted. */
private fun mergeRuns(array: CharArray, from: Int, to: Int): Boolean {
    // The ends of the ascending runs found so far.
    var ends = IntArray(8)
    var count = 0
    var start = from
    while (start < to) {
        var end = start + 1
        if (end < to && array[end] < array[start]) {
            while (end < to && array[end] < array[end - 1]) end++
            reverse(array, start, end)
        }
        while (end < to && array[end] >= array[end - 1]) end++
        if (end < to && end - from < MIN_RUN_LENGTH * (count + 1)) return false
        if (count == ends.size) ends = ends.copyOf(count * 2)
        ends[count++] = end
        start = end
    }
    if (count == 1) return true

    var source = array
    var sourceOffset = 0
    var target = CharArray(to - from)
    var targetOffset = from
    while (count > 1) {
        var merged = 0
        var left = from
        for (i in 0 until count step 2) {
            val middle = ends[i]
            val right = if (i + 1 < count) ends[i + 1] else middle
            merge(source, sourceOffset, target, targetOffset, left, middle, right)
            ends[merged++] = right
            left = right
        }
        count = merged
        val previous = source
        source = target
        target = previous
        val previousOffset = sourceOffset
        sourceOffset = targetOffset
        targetOffset = previousOffset
    }
    if (source !== array) source.copyInto(array, from, 0, to - from)
    return true
}

/** The offsets are subtracted from the indices, as the buffer has no elements before `from`. */
private fun merge(
        source: CharArray, sourceOffset: Int, target: CharArray, targetOffset: Int, left: Int, middle: Int, right: Int) {
    var i = left - sourceOffset
    var j = middle - sourceOffset
    var k = left - targetOffset
    val iEnd = j
    val jEnd = right - sourceOffset
    while (i < iEnd && j < jEnd) {
        val a = source[i]
        val b = source[j]
        if (a <= b) {
            target[k++] = a
            i++
        } else {
            target[k++] = b
            j++
        }
    }
    if (i < iEnd) source.copyInto(target, k, i, iEnd)
    if (j < jEnd) source.copyInto(target, k, j, jEnd)
}

private fun reverse(array: CharArray, from: Int, to: Int) {
    var i = from
    var j = to - 1
    while (i < j) {
        val tmp = array[i]
        array[i++] = array[j]
        array[j--] = tmp
    }
}

private fun insertionSort(array: CharArray, from: Int, to: Int) {
    for (i in from + 1 until to) {
        val value = array[i]
        var j = i
        while (j > from) {
            val previous = array[j - 1]
            if (previous <= value) break
            array[j--] = previous
        }
        array[j] = value
    }
}

private fun heapSort(array: CharArray, from: Int, to: Int) {
    val size = to - from
    for (i in size / 2 - 1 downTo 0) siftDown(array, from, i, size, array[from + i])
    for (last in size - 1 downTo 1) {
        val value = array[from + last]
        array[from + last] = array[from]
        siftDown(array, from, 0, last, value)
    }
}

private fun siftDown(array: CharArray, from: Int, index: Int, size: Int, value: Char) {
    var i = index
    while (i < size / 2) {
        var child = 2 * i + 1
        if (child + 1 < size && array[from + child] < array[from + child + 1]) child++
        if (array[from + child] <= value) break
        array[from + i] = array[from + child]
        i = child
    }
    array[from + i] = value
}

private fun indexOfMedian(array: CharArray, a: Int, b: Int, c: Int): Int {
    val x = array[a]
    val y = array[b]
    val z = array[c]
    return if (x < y) {
        if (y < z) b else if (x < z) c else a
    } else {
        if (x < z) a else if (y < z) c else b
    }
}

private fun indexOfPivot(array: CharArray, from: Int, to: Int): Int {
    val step = (to - from) / 8
    val middle = from + step * 4
    if (to - from < 128) return indexOfMedian(array, from, middle, to - 1)
    return indexOfMedian(
            array,
            indexOfMedian(array, from, from + step, from + step * 2),
            indexOfMedian(array, middle - step, middle, middle + step),
            indexOfMedian(array, to - 1 - step * 2, to - 1 - step, to - 1))
}

/**
 * Moves the elements less than [pivot] to the start and returns the index after them.
 * There is no branch on the result of a comparison, as it would be mispredicted half of the time.
 */
private fun partitionLess(array: CharArray, from: Int, to: Int, pivot: Char): Int {
    var less = from
    for (i in from until to) {
        val value = array[i]
        array[i] = array[less]
        array[less] = value
        less += if (value < pivot) 1 else 0
    }
    return less
}

private fun partitionLessOrEqual(array: CharArray, from: Int, to: Int, pivot: Char): Int {
    var less = from
    for (i in from until to) {
        val value = array[i]
        array[i] = array[less]
        array[less] = value
        less += if (value <= pivot) 1 else 0
    }
    return less
}

private fun quickSort(array: CharArray, start: Int, end: Int, first: Int, depth: Int) {
    var from = start
    var to = end
    var depthLeft = depth
    while (to - from > MAX_INSERTION_SORT_SIZE) {
        if (depthLeft-- == 0) {
            heapSort(array, from, to)
            return
        }
        val pivotIndex = indexOfPivot(array, from, to)
        val pivot = array[pivotIndex]
        array[pivotIndex] = array[from]
        array[from] = pivot
        // The element before `from` is not greater than any after it. If it equals the pivot, the pivot is the smallest one.
        if (from > first && array[from - 1] >= pivot) {
            from = partitionLessOrEqual(array, from + 1, to, pivot)
            continue
        }
        val middle = partitionLess(array, from + 1, to, pivot) - 1
        array[from] = array[middle]
        array[middle] = pivot
        if (middle - from < to - middle) {
            quickSort(array, from, middle, first, depthLeft)
            from = middle + 1
        } else {
            quickSort(array, middle + 1, to, first, depthLeft)
            to = middle
        }
    }
    insertionSort(array, from, to)
}

private fun sortNumbers(array: CharArray, from: Int, to: Int) {
    if (to - from > MAX_INSERTION_SORT_SIZE && mergeRuns(array, from, to)) return
    quickSort(array, from, to, from, maxDepth(to - from))
}

// FloatArray ===========================================================================
/** Sorts [from, to) unless it is made of many short runs. Returns `false` if it is, leaving the array unsorted. */
private fun mergeRuns(array: FloatArray, from: Int, to: Int): Boolean {
    // The ends of the ascending runs found so far.
    var ends = IntArray(8)
    var count = 0
    var start = from
    while (start < to) {
        var end = start + 1
        if (end < to && array[end] < array[start]) {
            while (end < to && array[end] < array[end - 1]) end++
            reverse(array, start, end)
        }
        while (end < to && array[end] >= array[end - 1]) end++
        if (end < to && end - from < MIN_RUN_LENGTH * (count + 1)) return false
        if (count == ends.size) ends = ends.copyOf(count * 2)
        ends[count++] = end
        start = end
    }
    if (count == 1) return true

    var source = array
    var sourceOffset = 0
    var target = FloatArray(to - from)
    var targetOffset = from
    while (count > 1) {
        var merged = 0
        var left = from
        for (i in 0 until count step 2) {
            val middle = ends[i]
            val right = if (i + 1 < count) ends[i + 1] else middle
            merge(source, sourceOffset, target, targetOffset, left, middle, right)
            ends[merged++] = right
            left = right
        }
        count = merged
        val previous = source
        source = target
        target = previous
        val previousOffset = sourceOffset
        sourceOffset = targetOffset
        targetOffset = previousOffset
    }
    if (source !== array) source.copyInto(array, from, 0, to - from)
    return true
}

/** The offsets are subtracted from the indices, as the buffer has no elements before `from`. */
private fun merge(
        source: FloatArray, sourceOffset: Int, target: FloatArray, targetOffset: Int, left: Int, middle: Int, right: Int) {
    var i = left - sourceOffset
    var j = middle - sourceOffset
    var k = left - targetOffset
    val iEnd = j
    val jEnd = right - sourceOffset
    while (i < iEnd && j < jEnd) {
        val a = source[i]
        val b = source[j]
        if (a <= b) {
            target[k++] = a
            i++
        } else {
            target[k++] = b
            j++
        }
    }
    if (i < iEnd) source.copyInto(target, k, i, iEnd)
    if (j < jEnd) source.copyInto(target, k, j, jEnd)
}

private fun reverse(array: FloatArray, from: Int, to: Int) {
    var i = from
    var j = to - 1
    while (i < j) {
        val tmp = array[i]
        array[i++] = array[j]
        array[j--] = tmp
    }
}

private fun insertionSort(array: FloatArray, from: Int, to: Int) {
    for (i in from + 1 until to) {
        val value = array[i]
        var j = i
        while (j > from) {
            val previous = array[j - 1]
            if (previous <= value) break
            array[j--] = previous
        }
        array[j] = value
    }
}

private fun heapSort(array: FloatArray, from: Int, to: Int) {
    val size = to - from
    for (i in size / 2 - 1 downTo 0) siftDown(array, from, i, size, array[from + i])
    for (last in size - 1 downTo 1) {
        val value = array[from + last]
        array[from + last] = array[from]
        siftDown(array, from, 0, last, value)
    }
}

private fun siftDown(array: FloatArray, from: Int, index: Int, size: Int, value: Float) {
    var i = index
    while (i < size / 2) {
        var child = 2 * i + 1
        if (child + 1 < size && array[from + child] < array[from + child + 1]) child++
        if (array[from + child] <= value) break
        array[from + i] = array[from + child]
        i = child
    }
    array[from + i] = value
}

private fun indexOfMedian(array: FloatArray, a: Int, b: Int, c: Int): Int {
    val x = array[a]
    val y = array[b]
    val z = array[c]
    return if (x < y) {
        if (y < z) b else if (x < z) c else a
    } else {
        if (x < z) a else if (y < z) c else b
    }
}

private fun indexOfPivot(array: FloatArray, from: Int, to: Int): Int {
    val step = (to - from) / 8
    val middle = from + step * 4
    if (to - from < 128) return indexOfMedian(array, from, middle, to - 1)
    return indexOfMedian(
            array,
            indexOfMedian(array, from, from + step, from + step * 2),
            indexOfMedian(array, middle - step, middle, middle + step),
            indexOfMedian(array, to - 1 - step * 2, to - 1 - step, to - 1))
}

/**
 * Moves the elements less than [pivot] to the start and returns the index after them.
 * There is no branch on the result of a comparison, as it would be mispredicted half of the time.
 */
private fun partitionLess(array: FloatArray, from: Int, to: Int, pivot: Float): Int {
    var less = from
    for (i in from until to) {
        val value = array[i]
        array[i] = array[less]
        array[less] = value
        less += if (value < pivot) 1 else 0
    }
    return less
}

private fun partitionLessOrEqual(array: FloatArray, from: Int, to: Int, pivot: Float): Int {
    var less = from
    for (i in from until to) {
        val value = array[i]
        array[i] = array[less]
        array[less] = value
        less += if (value <= pivot) 1 else 0
    }
    return less
}

private fun quickSort(array: FloatArray, start: Int, end: Int, first: Int, depth: Int) {
    var from = start
    var to = end
    var depthLeft = depth
    while (to - from > MAX_INSERTION_SORT_SIZE) {
        if (depthLeft-- == 0) {
            heapSort(array, from, to)
            return
        }
        val pivotIndex = indexOfPivot(array, from, to)
        val pivot = array[pivotIndex]
        array[pivotIndex] = array[from]
        array[from] = pivot
        // The element before `from` is not greater than any after it. If it equals the pivot, the pivot is the smallest one.
        if (from > first && array[from - 1] >= pivot) {
            from = partitionLessOrEqual(array, from + 1, to, pivot)
            continue
        }
        val middle = partitionLess(array, from + 1, to, pivot) - 1
        array[from] = array[middle]
        array[middle] = pivot
        if (middle - from < to - middle) {
            quickSort(array, from, middle, first, depthLeft)
            from = middle + 1
        } else {
            quickSort(array, middle + 1, to, first, depthLeft)
            to = middle
        }
    }
    insertionSort(array, from, to)
}

private fun sortNumbers(array: FloatArray, from: Int, to: Int) {
    if (to - from > MAX_INSERTION_SORT_SIZE && mergeRuns(array, from, to)) return
    quickSort(array, from, to, from, maxDepth(to - from))
}

/** NaN is greater than anything else and -0.0 is less than 0.0, which the comparison operators do not know. */
private fun sortWithSpecialValues(array: FloatArray, from: Int, to: Int) {
    var end = to
    var negativeZeros = 0
    var i = from
    while (i < end) {
        val value = array[i]
        if (value != value) {
            array[i] = array[--end]
            array[end] = value
            continue
        }
        if (value == 0.0f && value.toRawBits() < 0) {
            negativeZeros++
            array[i] = 0.0f
        }
        i++
    }
    sortNumbers(array, from, end)
    if (negativeZeros == 0) return
    var low = from
    var high = end
    while (low < high) {
        val middle = (low + high) ushr 1
        if (array[middle] < 0.0f) low = middle + 1 else high = middle
    }
    array.fill(-0.0f, low, low + negativeZeros)
}

// DoubleArray ==========================================================================
/** Sorts [from, to) unless it is made of many short runs. Returns `false` if it is, leaving the array unsorted. */
private fun mergeRuns(array: DoubleArray, from: Int, to: Int): Boolean {
    // The ends of the ascending runs found so far.
    var ends = IntArray(8)
    var count = 0
    var start = from
    while (start < to) {
        var end = start + 1
        if (end < to && array[end] < array[start]) {
            while (end < to && array[end] < array[end - 1]) end++
            reverse(array, start, end)
        }
        while (end < to && array[end] >= array[end - 1]) end++
        if (end < to && end - from < MIN_RUN_LENGTH * (count + 1)) return false
        if (count == ends.size) ends = ends.copyOf(count * 2)
        ends[count++] = end
        start = end
    }
    if (count == 1) return true

    var source = array
    var sourceOffset = 0
    var target = DoubleArray(to - from)
    var targetOffset = from
    while (count > 1) {
        var merged = 0
        var left = from
        for (i in 0 until count step 2) {
            val middle = ends[i]
            val right = if (i + 1 < count) ends[i + 1] else middle
            merge(source, sourceOffset, target, targetOffset, left, middle, right)
            ends[merged++] = right
            left = right
        }
        count = merged
        val previous = source
        source = target
        target = previous
        val previousOffset = sourceOffset
        sourceOffset = targetOffset
        targetOffset = previousOffset
    }
    if (source !== array) source.copyInto(array, from, 0, to - from)
    return true
}

/** The offsets are subtracted from the indices, as the buffer has no elements before `from`. */
private fun merge(
        source: DoubleArray, sourceOffset: Int, target: DoubleArray, targetOffset: Int, left: Int, middle: Int, right: Int) {
    var i = left - sourceOffset
    var j = middle - sourceOffset
    var k = left - targetOffset
    val iEnd = j
    val jEnd = right - sourceOffset
    while (i < iEnd && j < jEnd) {
        val a = source[i]
        val b = source[j]
        if (a <= b) {
            target[k++] = a
            i++
        } else {
            target[k++] = b
            j++
        }
    }
    if (i < iEnd) source.copyInto(target, k, i, iEnd)
    if (j < jEnd) source.copyInto(target, k, j, jEnd)
}

private fun reverse(array: DoubleArray, from: Int, to: Int) {
    var i = from
    var j = to - 1
    while (i < j) {
        val tmp = array[i]
        array[i++] = array[j]
        array[j--] = tmp
    }
}

private fun insertionSort(array: DoubleArray, from: Int, to: Int) {
    for (i in from + 1 until to) {
        val value = array[i]
        var j = i
        while (j > from) {
            val previous = array[j - 1]
            if (previous <= value) break
            array[j--] = previous
        }
        array[j] = value
    }
}

private fun heapSort(array: DoubleArray, from: Int, to: Int) {
    val size = to - from
    for (i in size / 2 - 1 downTo 0) siftDown(array, from, i, size, array[from + i])
    for (last in size - 1 downTo 1) {
        val value = array[from + last]
        array[from + last] = array[from]
        siftDown(array, from, 0, last, value)
    }
}

private fun siftDown(array: DoubleArray, from: Int, index: Int, size: Int, value: Double) {
    var i = index
    while (i < size / 2) {
        var child = 2 * i + 1
        if (child + 1 < size && array[from + child] < array[from + child + 1]) child++
        if (array[from + child] <= value) break
        array[from + i] = array[from + child]
        i = child
    }
    array[from + i] = value
}

private fun indexOfMedian(array: DoubleArray, a: Int, b: Int, c: Int): Int {
    val x = array[a]
    val y = array[b]
    val z = array[c]
    return if (x < y) {
        if (y < z) b else if (x < z) c else a
    } else {
        if (x < z) a else if (y < z) c else b
    }
}

private fun indexOfPivot(array: DoubleArray, from: Int, to: Int): Int {
    val step = (to - from) / 8
    val middle = from + step * 4
    if (to - from < 128) return indexOfMedian(array, from, middle, to - 1)
    return indexOfMedian(
            array,
            indexOfMedian(array, from, from + step, from + step * 2),
            indexOfMedian(array, middle - step, middle, middle + step),
            indexOfMedian(array, to - 1 - step * 2, to - 1 - step, to - 1))
}

/**
 * Moves the elements less than [pivot] to the start and returns the index after them.
 * There is no branch on the result of a comparison, as it would be mispredicted half of the time.
 */
private fun partitionLess(array: DoubleArray, from: Int, to: Int, pivot: Double): Int {
    var less = from
    for (i in from until to) {
        val value = array[i]
        array[i] = array[less]
        array[less] = value
        less += if (value < pivot) 1 else 0
    }
    return less
}

private fun partitionLessOrEqual(array: DoubleArray, from: Int, to: Int, pivot: Double): Int {
    var less = from
    for (i in from until to) {
        val value = array[i]
        array[i] = array[less]
        array[less] = value
        less += if (value <= pivot) 1 else 0
    }
    return less
}

private fun quickSort(array: DoubleArray, start: Int, end: Int, first: Int, depth: Int) {
    var from = start
    var to = end
    var depthLeft = depth
    while (to - from > MAX_INSERTION_SORT_SIZE) {
        if (depthLeft-- == 0) {
            heapSort(array, from, to)
            return
        }
        val pivotIndex = indexOfPivot(array, from, to)
        val pivot = array[pivotIndex]
        array[pivotIndex] = array[from]
        array[from] = pivot
        // The element before `from` is not greater than any after it. If it equals the pivot, the pivot is the smallest one.
        if (from > first && array[from - 1] >= pivot) {
            from = partitionLessOrEqual(array, from + 1, to, pivot)
            continue
        }
        val middle = partitionLess(array, from + 1, to, pivot) - 1
        array[from] = array[middle]
        array[middle] = pivot
        if (middle - from < to - middle) {
            quickSort(array, from, middle, first, depthLeft)
            from = middle + 1
        } else {
            quickSort(array, middle + 1, to, first, depthLeft)
            to = middle
        }
    }
    insertionSort(array, from, to)
}

private fun sortNumbers(array: DoubleArray, from: Int, to: Int) {
    if (to - from > MAX_INSERTION_SORT_SIZE && mergeRuns(array, from, to)) return
    quickSort(array, from, to, from, maxDepth(to - from))
}

/** NaN is greater than anything else and -0.0 is less than 0.0, which the comparison operators do not know. */
private fun sortWithSpecialValues(array: DoubleArray, from: Int, to: Int) {
    var end = to
    var negativeZeros = 0
    var i = from
    while (i < end) {
        val value = array[i]
        if (value != value) {
            array[i] = array[--end]
            array[end] = value
            continue
        }
        if (value == 0.0 && value.toRawBits() < 0) {
            negativeZeros++
            array[i] = 0.0
        }
        i++
    }
    sortNumbers(array, from, end)
    if (negativeZeros == 0) return
    var low = from
    var high = end
    while (low < high) {
        val middle = (low + high) ushr 1
        if (array[middle] < 0.0) low = middle + 1 else high = middle
    }
    array.fill(-0.0, low, low + negativeZeros)
}

/**
 * Sorts the subarray specified by [fromIndex] (inclusive) and [toIndex] (exclusive) parameters
 * using the merge sort algorithm with the given [comparator].
 */
internal fun <T> sortArrayWith(array: Array<out T>, fromIndex: Int, toIndex: Int, comparator: Comparator<T>) {
    if (fromIndex < toIndex - 1) {
        @Suppress("UNCHECKED_CAST")
        mergeSort(array as Array<T>, fromIndex, toIndex - 1, comparator)
    }
}

/**
 * Sorts a subarray of [Comparable] elements specified by [fromIndex] (inclusive) and
 * [toIndex] (exclusive) parameters using the merge sort algorithm.
 */
internal fun <T: Comparable<T>> sortArray(array: Array<out T>, fromIndex: Int, toIndex: Int) {
    if (fromIndex < toIndex - 1) {
        @Suppress("UNCHECKED_CAST")
        mergeSort(array as Array<T>, fromIndex, toIndex - 1)
    }
}

/**
 * Sorts a part of the given array.
 */
internal fun sortArray(array: ByteArray, fromIndex: Int, toIndex: Int) {
    if (toIndex - fromIndex > MAX_INSERTION_SORT_SIZE) countingSort(array, fromIndex, toIndex)
    else insertionSort(array, fromIndex, toIndex)
}
internal fun sortArray(array: ShortArray, fromIndex: Int, toIndex: Int)   = sortNumbers(array, fromIndex, toIndex)
internal fun sortArray(array: IntArray, fromIndex: Int, toIndex: Int)     = sortNumbers(array, fromIndex, toIndex)
internal fun sortArray(array: LongArray, fromIndex: Int, toIndex: Int)    = sortNumbers(array, fromIndex, toIndex)
internal fun sortArray(array: CharArray, fromIndex: Int, toIndex: Int)    = sortNumbers(array, fromIndex, toIndex)
internal fun sortArray(array: FloatArray, fromIndex: Int, toIndex: Int)   = sortWithSpecialValues(array, fromIndex, toIndex)
internal fun sortArray(array: DoubleArray, fromIndex: Int, toIndex: Int)  = sortWithSpecialValues(array, fromIndex, toIndex)
internal fun sortArray(array: BooleanArray, fromIndex: Int, toIndex: Int) = countingSort(array, fromIndex, toIndex)
