/*
 * Copyright 2010-2026 JetBrains s.r.o. and Kotlin Programming Language contributors.
 * Use of this source code is governed by the Apache 2.0 license that can be found in the license/LICENSE.txt file.
 */

package kotlin.text.regex

import kotlin.concurrent.atomics.AtomicReference
import kotlin.concurrent.atomics.ExperimentalAtomicApi

/**
 * Finds the leftmost match of a pattern by reading the text once instead of trying to match at every position.
 *
 * The nodes of the pattern are translated to a nondeterministic automaton, see [SearchProgram]. Its deterministic version is built
 * during the search, a state at a time. Both the program and the order of nodes in a state follow the priorities of the pattern
 * (first alternative first, greedy or reluctant), so a forward search ends where the leftmost match ends. The same automaton reversed
 * then reads back to where that match starts.
 *
 * Only the bounds of the whole match are found. [AbstractSet.matches] is to be called at its start to get the groups.
 *
 * An instance must not be used by several threads at a time, see [LinearSearchPool].
 */
internal class LinearSearch(private val program: SearchProgram) {
    // Classes of chars that no part of the pattern tells apart. Class 0 is for chars that haven't been seen yet.
    private val classes = ByteArray(PAGE_SIZE)
    private val classPages = arrayOfNulls<ByteArray>((Char.MAX_VALUE.code + 1) / PAGE_SIZE)
    private val classTests = ArrayList<BooleanArray>()

    // A row of a transition table has 1 shl rowBits entries, one for each class.
    private var rowBits = 4

    private var skips = 0L
    private var charsSkipped = 0L

    private val forward = Automaton(reversed = false)
    private val backward = Automaton(reversed = true)
    private val buffer = CharArray(MAX_CHUNK)
    private var charsRead = 0L

    /** The end of the match that [find] has returned the start of. */
    var foundEnd = 0
        private set

    /** Returns the start of the leftmost match in [text] that isn't before [from], or [NOT_FOUND], or [GAVE_UP]. */
    fun find(text: CharSequence, from: Int): Int {
        foundEnd = findEnd(text, from)
        return if (foundEnd < 0) foundEnd else findStart(text, from, foundEnd)
    }

    private fun findEnd(text: CharSequence, from: Int): Int {
        val length = text.length
        val buffer = buffer
        val lastOfPrefix = program.prefixLength - 1
        val firstString = program.firstString
        var row = forward.startRow
        var end = NOT_FOUND
        var chunkStart = from
        var chunkSize = MIN_CHUNK
        while (chunkStart < length) {
            if (firstString != null && row == forward.startRow) {
                chunkStart = text.indexOf(firstString, chunkStart)
                if (chunkStart < 0) return NOT_FOUND
                chunkSize = MIN_CHUNK
            }
            chunkSize = minOf(chunkSize, length - chunkStart)
            if (text is String) {
                val _ = text.toCharArray(buffer, 0, chunkStart, chunkStart + chunkSize)
            } else {
                for (index in 0 until chunkSize) buffer[index] = text[chunkStart + index]
            }
            charsRead += chunkSize

            var index = 0
            while (index < chunkSize) {
                if (row == forward.startRow && firstString != null) {
                    if (index > 0) break
                } else if (row == forward.startRow && skipPays()) {
                    // No match has started yet.
                    val prefixStart = findPrefix(buffer, index, chunkSize)
                    skips++
                    charsSkipped += prefixStart - index
                    index = prefixStart
                    if (index + lastOfPrefix >= chunkSize) break
                }

                index = followTable(buffer, row, index, chunkSize)
                row = reachedRow
                var next = reachedNext
                if (next > 0) continue
                if (next == UNKNOWN) {
                    next = forward.transition(row, buffer[index - 1])
                    if (next == FAILED) return GAVE_UP
                }
                if (next == DEAD) return end
                if (next < 0) {
                    end = chunkStart + index
                    next = -next
                }
                row = next
            }
            // Is less than the end of the chunk if a prefix may have started, but hasn't been read completely. No match is shorter than a prefix.
            if (index < chunkSize && chunkStart + chunkSize == length && firstString == null) return end
            chunkStart += index
            chunkSize = minOf(chunkSize * 2, MAX_CHUNK)
        }
        return end
    }

    // Results of [followTable] besides the index.
    private var reachedRow = 0
    private var reachedNext = 0

    /**
     * Reads chars until one leads to an entry of the table that isn't just a row, or back to the first row, or until [to].
     * Returns the index after the last char read, sets [reachedNext] to the last entry, and [reachedRow] to that entry if it is a row,
     * otherwise to the row that it was found in.
     */
    private fun followTable(buffer: CharArray, fromRow: Int, from: Int, to: Int): Int {
        val table = forward.table
        val classes = classes
        val startRow = forward.startRow
        var row = fromRow
        for (index in from until to) {
            val char = buffer[index]
            val charClass = if (char.code < classes.size) classes[char.code].toInt() else otherClass(char)
            val next = table[row + charClass]
            if (next <= 0) {
                reachedRow = row
                reachedNext = next
                return index + 1
            }
            row = next
            if (next == startRow) {
                reachedRow = next
                reachedNext = next
                return index + 1
            }
        }
        reachedRow = row
        reachedNext = row
        return to
    }

    /**
     * Returns the first index where the chars may be the first ones of a match. There is no such index before the returned one,
     * which is one of the last if fewer chars than a prefix has are left there.
     *
     * Unlike in [followTable], reading a char doesn't have to wait for a value from memory that depends on the one before.
     */
    private fun findPrefix(buffer: CharArray, from: Int, to: Int): Int {
        val prefixChars = program.prefixChars
        val lastOfPrefix = program.prefixLength - 1
        // The highest bit that is used is set if the last chars may be a complete prefix, the one below if they may be a prefix
        // without its last char, and so on. The lowest bits are always set if a prefix has less chars than there are bits.
        var matching = (1 shl (SearchProgram.MAX_PREFIX - program.prefixLength)) - 1
        for (index in from until to) {
            val code = buffer[index].code
            matching = (matching shl 1) or 1
            if (code < prefixChars.size) {
                matching = matching and prefixChars[code]
            } else if (buffer[index].isSurrogate()) {
                // A single char of the pattern may match two of the text.
                return maxOf(from, index - lastOfPrefix)
            }
            if (matching and (1 shl (SearchProgram.MAX_PREFIX - 1)) != 0) return index - lastOfPrefix
        }
        return maxOf(from, to - lastOfPrefix)
    }

    /** Looking for a prefix is slower than using the table if there are only a few chars to skip at a time. */
    private fun skipPays(): Boolean = skips < MIN_SKIPS || charsSkipped >= skips * MIN_CHARS_SKIPPED

    private fun findStart(text: CharSequence, from: Int, end: Int): Int {
        var row = backward.startRow
        var start = GAVE_UP
        var index = end
        while (--index >= from) {
            val char = text[index]
            val charClass = if (char.code < PAGE_SIZE) classes[char.code].toInt() else otherClass(char)
            var next = backward.table[row + charClass]
            if (next == UNKNOWN) next = backward.transition(row, char)
            if (next == FAILED) return GAVE_UP
            if (next == DEAD) break
            if (next < 0) {
                start = index
                next = -next
            }
            row = next
        }
        return start
    }

    private fun otherClass(char: Char): Int = classPages[char.code / PAGE_SIZE]?.get(char.code % PAGE_SIZE)?.toInt() ?: 0

    /** Finds the class of a [char] seen for the first time. Returns 0 if it can't have one. */
    private fun addToClass(char: Char): Int {
        if (program.tests.any { it.isAmbiguous(char) }) return 0
        val tests = BooleanArray(program.tests.size) { program.tests[it].accepts(char) }
        var index = classTests.indexOfFirst { it.contentEquals(tests) }
        if (index < 0) {
            index = classTests.size
            if (index + 1 > MAX_CLASSES) return 0
            classTests.add(tests)
        }
        val page = if (char.code < PAGE_SIZE) classes else
            classPages[char.code / PAGE_SIZE] ?: ByteArray(PAGE_SIZE).also { classPages[char.code / PAGE_SIZE] = it }
        page[char.code % PAGE_SIZE] = (index + 1).toByte()
        return index + 1
    }

    private inner class Automaton(private val reversed: Boolean) {
        /**
         * The row of the next state for each state and class of the next char. A row is negated if the text read so far is a match.
         * Row 0 isn't used.
         */
        var table = IntArray(INITIAL_ROWS shl rowBits)
            private set
        var startRow = 0
            private set

        // The nodes of each state, and the rows of all of them, negated like in the table.
        private val nodesOfRow = arrayListOf(IntArray(0))
        private val rows = HashMap<List<Int>, Int>()

        // How often the table became full without having been used much.
        private var restarts = 0
        private var charsReadBefore = 0L

        // The state that is being built.
        private var nodes = IntArray(16)
        private var nodeCount = 0
        private var isMatch = false
        private val lastVisit = IntArray(program.size)
        private var visit = 0

        init {
            addStart()
        }

        private fun addStart() {
            begin()
            if (reversed) addReversed(SearchProgram.MATCH) else { val _ = add(program.searchStart) }
            startRow = addRow(content())
        }

        /** Computes the missing transition from the state of the [row] with the next [char]. */
        fun transition(row: Int, char: Char): Int {
            // A surrogate has to be looked at together with its neighbors.
            if (char.isSurrogate()) return FAILED
            val from = nodesOfRow[row shr rowBits]
            var currentRow = row
            var charClass = if (char.code < PAGE_SIZE) classes[char.code].toInt() else otherClass(char)
            if (charClass == 0) {
                charClass = addToClass(char)
                if (charClass == 0) return FAILED
                if (charClass shr rowBits != 0) {
                    rowBits++
                    forward.clear()
                    backward.clear()
                    currentRow = 0
                } else if (table[row + charClass] != UNKNOWN) {
                    return table[row + charClass]
                }
            }

            val accepted = classTests[charClass - 1]
            begin()
            if (reversed) {
                for (node in from) {
                    for (previous in program.charsBefore[node]) {
                        if (accepted[program.test[previous]]) addReversed(previous)
                    }
                }
            } else {
                for (node in from) {
                    val test = program.test[node]
                    if ((test == SearchProgram.ANY || accepted[test]) && add(program.next[node])) break
                }
            }
            if (nodeCount == 0 && !isMatch) {
                if (currentRow != 0) table[currentRow + charClass] = DEAD
                return DEAD
            }

            val content = content()
            var result = rows[content] ?: 0
            if (result == 0) {
                if (nodesOfRow.size shl rowBits >= MAX_TABLE) {
                    // Start again with an empty table, unless it is of little use for this text.
                    val statesPerChar = nodesOfRow.size.toDouble() / (charsRead - charsReadBefore + 1)
                    charsReadBefore = charsRead
                    if (statesPerChar < MAX_STATES_PER_CHAR) restarts = 0 else if (++restarts > MAX_RESTARTS) return FAILED
                    clear()
                    currentRow = 0
                }
                result = rows[content] ?: addRow(content)
            }
            if (currentRow != 0) table[currentRow + charClass] = result
            return result
        }

        private fun clear() {
            table = IntArray(INITIAL_ROWS shl rowBits)
            nodesOfRow.clear()
            nodesOfRow.add(IntArray(0))
            rows.clear()
            addStart()
        }

        private fun begin() {
            nodeCount = 0
            isMatch = false
            visit++
        }

        /** The state that was built: its nodes, and at the end 1 if it is a match. */
        private fun content(): List<Int> {
            if (reversed) nodes.sort(0, nodeCount)
            val content = nodes.copyOf(nodeCount + 1)
            content[nodeCount] = if (isMatch) 1 else 0
            return content.asList()
        }

        /** Returns the new row, negated if the state is a match. */
        private fun addRow(content: List<Int>): Int {
            val row = nodesOfRow.size shl rowBits
            nodesOfRow.add(IntArray(content.size - 1) { content[it] })
            if (row + (1 shl rowBits) > table.size) table = table.copyOf(table.size * 2)
            val result = if (content.last() == 1) -row else row
            rows[content] = result
            return result
        }

        private fun append(node: Int) {
            if (nodeCount == nodes.size) nodes = nodes.copyOf(nodeCount * 2)
            nodes[nodeCount++] = node
        }

        /** Adds the chars that may follow at [node], by priority. Returns true if the match is complete: whatever is left has less priority. */
        private fun add(node: Int): Boolean {
            if (node == SearchProgram.MATCH) {
                isMatch = true
                return true
            }
            if (lastVisit[node] == visit) return false
            lastVisit[node] = visit
            if (program.test[node] == SearchProgram.FORK) {
                return add(program.next[node]) || add(program.otherNext[node])
            }
            append(node)
            return false
        }

        /** Adds everything that leads to [node] without reading a char. */
        private fun addReversed(node: Int) {
            if (lastVisit[node] == visit) return
            lastVisit[node] = visit
            if (node == program.matchStart) isMatch = true
            if (program.charsBefore[node].isNotEmpty()) append(node)
            for (previous in program.forksBefore[node]) addReversed(previous)
        }
    }

    companion object {
        const val NOT_FOUND = -1

        /** The search has to be done in another way. */
        const val GAVE_UP = -2

        const val PAGE_SIZE = 256
        private const val MIN_CHUNK = 64
        private const val MAX_CHUNK = 1024
        private const val MIN_SKIPS = 100
        private const val MIN_CHARS_SKIPPED = 16
        private const val MAX_CLASSES = Byte.MAX_VALUE.toInt()
        private const val INITIAL_ROWS = 16
        private const val MAX_TABLE = 1 shl 16
        private const val MAX_RESTARTS = 3
        private const val MAX_STATES_PER_CHAR = 0.1

        // Values in a transition table other than rows.
        private const val UNKNOWN = 0
        private const val DEAD = Int.MIN_VALUE
        private const val FAILED = Int.MIN_VALUE + 1
    }
}

/** Decides if a char is accepted at some place of the pattern. Isn't asked about surrogates. */
internal sealed class CharTest {
    abstract fun accepts(char: Char): Boolean

    /** Returns true if it depends on the way of searching whether the [char] is accepted. */
    open fun isAmbiguous(char: Char): Boolean = false

    data class Literal(val expected: Char, val ignoreCase: Boolean) : CharTest() {
        override fun accepts(char: Char): Boolean = expected.equals(char, ignoreCase)
    }

    /** Compares like [CharSet.matches] does. [CharSet.find] accepts more, for example the long s for an s. */
    data class LowercaseLiteral(val expected: Char) : CharTest() {
        override fun accepts(char: Char): Boolean = expected == char.lowercaseChar()
        override fun isAmbiguous(char: Char): Boolean = accepts(char) != expected.equals(char, ignoreCase = true)
    }

    class Range(val set: RangeSet) : CharTest() {
        override fun accepts(char: Char): Boolean = set.canStartWith(char)
    }

    class SupplementaryRange(val set: SupplementaryRangeSet) : CharTest() {
        override fun accepts(char: Char): Boolean = set.contains(char)
    }

    data class Dot(val lineTerminator: AbstractLineTerminator, val matchLineTerminator: Boolean) : CharTest() {
        override fun accepts(char: Char): Boolean = matchLineTerminator || !lineTerminator.isLineTerminator(char)
    }
}

/**
 * A pattern as a nondeterministic automaton. A node reads a char that passes its test and goes to the next node,
 * or is a fork to two nodes, of which the first one has priority, or is [MATCH].
 *
 * It exists only for patterns without back references, boundaries, look-around, atomic groups and possessive quantifiers
 * that don't match an empty string.
 */
internal class SearchProgram private constructor(pattern: AbstractSet, hasGroups: Boolean) {
    private class Unsupported : Exception()

    val tests = ArrayList<CharTest>()

    var size = 0
        private set
    var test = IntArray(32)
        private set
    var next = IntArray(32)
        private set
    var otherNext = IntArray(32)
        private set

    /** Where a match starts. */
    val matchStart: Int

    /** Like [matchStart], but chars may be skipped before the match. */
    val searchStart: Int

    /** For each node, the nodes that read a char and go to it. */
    val charsBefore: Array<IntArray>

    /** For each node, the forks that lead to it. */
    val forksBefore: Array<IntArray>

    /** The string that each match starts with, if there is one. */
    val firstString: String? =
        ((if (pattern is SingleSet) pattern.kid else pattern) as? SequenceSet)
            ?.takeIf { !it.ignoreCase }?.patternString?.takeIf { string -> string.none { it.isSurrogate() } }

    /** The number of chars at the start of each match that [prefixChars] tells about. */
    val prefixLength: Int

    /**
     * For each char below [LinearSearch.PAGE_SIZE], tells where in the first [prefixLength] chars of a match it may be.
     * Bit [MAX_PREFIX] - 1 stands for the last one of them. Bits that don't stand for a char are set.
     */
    val prefixChars = IntArray(LinearSearch.PAGE_SIZE)

    init {
        if (isFoundByDotPlus(pattern)) throw Unsupported()
        // The string is found quickly anyway, and what follows has to be matched again to get the groups.
        if (firstString != null && hasGroups) throw Unsupported()
        val match = addNode(FORK, MATCH, MATCH)
        check(match == MATCH)
        matchStart = compile(pattern, null, MATCH)
        if (isReachable(matchStart, MATCH)) throw Unsupported()

        val charsBefore = Array(size) { ArrayList<Int>() }
        val forksBefore = Array(size) { ArrayList<Int>() }
        for (node in MATCH + 1 until size) {
            if (test[node] == FORK) {
                forksBefore[next[node]].add(node)
                forksBefore[otherNext[node]].add(node)
            } else {
                charsBefore[next[node]].add(node)
            }
        }

        val skip = addNode(ANY, MATCH, MATCH)
        searchStart = addNode(FORK, matchStart, skip)
        next[skip] = searchStart
        prefixLength = findPrefixChars()
        this.charsBefore = Array(size) { if (it < charsBefore.size) charsBefore[it].toIntArray() else IntArray(0) }
        this.forksBefore = Array(size) { if (it < forksBefore.size) forksBefore[it].toIntArray() else IntArray(0) }
    }

    private fun findPrefixChars(): Int {
        val charsAt = ArrayList<Set<Int>>()
        var nodes = setOf(matchStart)
        while (charsAt.size < MAX_PREFIX) {
            val chars = LinkedHashSet<Int>()
            val visited = BooleanArray(size)
            // Returns false if the match may be complete here.
            fun visit(node: Int): Boolean {
                if (node == MATCH) return false
                if (visited[node]) return true
                visited[node] = true
                if (test[node] == FORK) return visit(next[node]) && visit(otherNext[node])
                chars.add(node)
                return true
            }
            if (!nodes.all { visit(it) }) break
            charsAt.add(chars.mapTo(LinkedHashSet()) { test[it] })
            nodes = chars.mapTo(LinkedHashSet()) { next[it] }
        }

        val firstBit = MAX_PREFIX - charsAt.size
        for (code in prefixChars.indices) {
            val char = code.toChar()
            val accepted = BooleanArray(tests.size) { tests[it].accepts(char) || tests[it].isAmbiguous(char) }
            var bits = (1 shl firstBit) - 1
            for (index in charsAt.indices) {
                if (charsAt[index].any { accepted[it] }) bits = bits or (1 shl (firstBit + index))
            }
            prefixChars[code] = bits
        }
        return charsAt.size
    }

    private fun addNode(test: Int, next: Int, otherNext: Int): Int {
        if (size == MAX_SIZE) throw Unsupported()
        if (size == this.test.size) {
            this.test = this.test.copyOf(size * 2)
            this.next = this.next.copyOf(size * 2)
            this.otherNext = this.otherNext.copyOf(size * 2)
        }
        this.test[size] = test
        this.next[size] = next
        this.otherNext[size] = otherNext
        return size++
    }

    private fun addChar(charTest: CharTest, next: Int): Int {
        var index = tests.indexOf(charTest)
        if (index < 0) {
            index = tests.size
            tests.add(charTest)
        }
        return addNode(index, next, MATCH)
    }

    /** Translates everything from [set] up to [end], and then continues at [next]. Returns the first node. */
    private fun compile(set: AbstractSet, end: AbstractSet?, next: Int): Int {
        if (set === end) return next
        return when (set) {
            is SingleSet -> compile(set.kid, set.fSet, afterGroup(set, end, next))
            is AtomicJointSet, is LookAroundSet -> throw Unsupported()
            is JointSet -> {
                val afterGroup = afterGroup(set, end, next)
                val children = set.childSets
                if (children.isEmpty()) throw Unsupported()
                var result = compile(children.last(), set.fSet, afterGroup)
                for (index in children.size - 2 downTo 0) {
                    result = addNode(FORK, compile(children[index], set.fSet, afterGroup), result)
                }
                result
            }

            is PossessiveLeafQuantifierSet, is PossessiveFixedLengthQuantifierSet, is PossessiveGroupQuantifierSet -> throw Unsupported()
            is LeafQuantifierSet ->
                repeat(set.innerSet, null, set.min, set.max, set !is ReluctantLeafQuantifierSet, compile(set.next, end, next))
            is FixedLengthQuantifierSet ->
                repeat(set.innerSet, FSet.possessiveFSet, set.min, set.max, set !is ReluctantFixedLengthQuantifierSet, compile(set.next, end, next))
            is TrivialGroupQuantifierSet ->
                repeat(set.innerSet, FSet.possessiveFSet, set.min, set.max, true, compile(set.next, end, next))
            // Other repetitions of groups don't always match what they should, which must not depend on the way of searching.
            is ReluctantGroupQuantifierSet -> throw Unsupported()
            is GroupQuantifierSet -> {
                if (set.min > 1 || set.max != Quantifier.INF) throw Unsupported()
                repeat(set.innerSet, set, set.min, set.max, true, compile(set.next, end, next))
            }
            is DotQuantifierSet -> {
                val min = if (set.type.toChar() == '+') 1 else 0
                repeat(set.innerSet, null, min, Quantifier.INF, true, compile(set.next, end, next))
            }

            is LeafSet, is SupplementaryRangeSet, is CompositeRangeSet, is DotSet -> compileChars(set, compile(set.next, end, next))
            else -> throw Unsupported()
        }
    }

    private fun afterGroup(set: JointSet, end: AbstractSet?, next: Int): Int =
        if (set.fSet is FinalSet) MATCH else compile(set.next, end, next)

    /** Translates a [set] that reads a fixed string or a single char, without what comes next in the pattern. */
    private fun compileChars(set: AbstractSet, next: Int): Int = when (set) {
        is EmptySet -> next
        // A surrogate is accepted or not depending on its neighbors, but no other char is accepted.
        is LowSurrogateCharSet, is HighSurrogateCharSet, is SurrogateRangeSet -> throw Unsupported()
        is CharSet -> addChar(if (set.ignoreCase) CharTest.LowercaseLiteral(set.char) else CharTest.Literal(set.char, false), next)
        is SequenceSet -> set.patternString.foldRight(next) { char, result -> addChar(CharTest.Literal(char, set.ignoreCase), result) }
        is RangeSet -> addChar(CharTest.Range(set), next)
        is SupplementaryRangeSet -> addChar(CharTest.SupplementaryRange(set), next)
        // The other part accepts only surrogates.
        is CompositeRangeSet -> compileChars(set.withoutSurrogates, next)
        is DotSet -> addChar(CharTest.Dot(set.lt, set.matchLineTerminator), next)
        else -> throw Unsupported()
    }

    /** Translates [min] to [max] repetitions of [set], which ends at [end] or, if that is null, consists of a single set of chars. */
    private fun repeat(set: AbstractSet, end: AbstractSet?, min: Int, max: Int, greedy: Boolean, next: Int): Int {
        fun once(next: Int): Int {
            val first = if (end == null) compileChars(set, next) else compile(set, end, next)
            // The repetition of an empty string ends early.
            if (isReachable(first, next)) throw Unsupported()
            return first
        }

        fun setFork(fork: Int, again: Int) {
            this.next[fork] = if (greedy) again else next
            this.otherNext[fork] = if (greedy) next else again
        }

        var result: Int
        if (max == Quantifier.INF) {
            result = addNode(FORK, next, next)
            setFork(result, once(result))
        } else {
            result = next
            for (count in min until max) {
                val again = once(result)
                result = addNode(FORK, next, next)
                setFork(result, again)
            }
        }
        for (count in 0 until min) result = once(result)
        return result
    }

    /** [DotQuantifierSet.find] gives up at an empty line, which must not depend on the way of searching. */
    private fun isFoundByDotPlus(set: AbstractSet): Boolean = when (set) {
        is SingleSet -> isFoundByDotPlus(set.kid)
        is DotQuantifierSet -> set.type.toChar() == '+' || isFoundByDotPlus(set.next)
        is UnifiedQuantifierSet -> isFoundByDotPlus(set.next)
        else -> false
    }

    /** Returns true if no char has to be read between the two nodes. */
    private fun isReachable(from: Int, to: Int): Boolean {
        val visited = BooleanArray(size)
        fun search(node: Int): Boolean {
            if (node == to) return true
            if (node == MATCH || visited[node] || test[node] != FORK) return false
            visited[node] = true
            return search(next[node]) || search(otherNext[node])
        }
        return search(from)
    }

    companion object {
        const val MATCH = 0

        // Tests with a special meaning.
        const val ANY = -1
        const val FORK = -2

        private const val MAX_SIZE = 1000
        const val MAX_PREFIX = 8

        /** Returns `null` if the pattern isn't supported, or if another search is faster. */
        fun create(pattern: AbstractSet, hasGroups: Boolean): SearchProgram? =
            try {
                SearchProgram(pattern, hasGroups)
            } catch (_: Unsupported) {
                null
            }
    }
}

/** Provides each thread that searches for the same pattern with a [LinearSearch] of its own. */
@OptIn(ExperimentalAtomicApi::class)
internal class LinearSearchPool(private val pattern: AbstractSet, private val hasGroups: Boolean) {
    private class Program(val value: SearchProgram?)
    private class Free(val search: LinearSearch, val next: Free?)

    private val program = AtomicReference<Program?>(null)
    private val free = AtomicReference<Free?>(null)

    // Building an automaton only pays off if it reads enough text. Several threads may write this, it doesn't have to be exact.
    private var searchedLength = 0

    /**
     * Returns the start and, in the upper 32 bits, the end of the leftmost match in [text] that isn't before [from],
     * or [LinearSearch.NOT_FOUND], or [LinearSearch.GAVE_UP].
     */
    fun find(text: CharSequence, from: Int): Long {
        if (searchedLength < MIN_LENGTH) {
            searchedLength += minOf(text.length - from, MIN_LENGTH)
            if (searchedLength < MIN_LENGTH) return LinearSearch.GAVE_UP.toLong()
        }
        val program = program.load() ?: Program(SearchProgram.create(pattern, hasGroups)).also { program.store(it) }
        if (program.value == null) return LinearSearch.GAVE_UP.toLong()
        val search = take() ?: LinearSearch(program.value)
        val start = search.find(text, from)
        val result = if (start < 0) start.toLong() else (search.foundEnd.toLong() shl 32) or start.toLong()
        giveBack(search)
        return result
    }

    private fun take(): LinearSearch? {
        while (true) {
            val first = free.load() ?: return null
            if (free.compareAndSet(first, first.next)) return first.search
        }
    }

    private fun giveBack(search: LinearSearch) {
        while (true) {
            val first = free.load()
            if (free.compareAndSet(first, Free(search, first))) return
        }
    }

    private companion object {
        const val MIN_LENGTH = 1000
    }
}
