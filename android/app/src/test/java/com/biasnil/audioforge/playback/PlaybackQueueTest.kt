package com.biasnil.audioforge.playback

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import kotlin.random.Random

class PlaybackQueueTest {

    private val songs = listOf("a", "b", "c", "d", "e")

    private fun queue(
        items: List<String> = songs,
        start: Int = 0,
        shuffle: ShuffleMode = ShuffleMode.Off,
        repeat: RepeatMode = RepeatMode.Off,
        seed: Int = 1,
    ) = PlaybackQueue<String>(Random(seed)).apply {
        while (shuffleMode != shuffle) cycleShuffleMode()
        while (repeatMode != repeat) cycleRepeatMode()
        setQueue(items, start)
    }

    private fun PlaybackQueue<String>.upcomingItems() = upcoming().map { it.item }
    private fun PlaybackQueue<String>.playedItems() = played().map { it.item }
    private fun PlaybackQueue<String>.idOf(item: String) = upcoming().first { it.item == item }.id

    /** Plays on until the queue stops, giving what played after the current song. */
    private fun PlaybackQueue<String>.playToEnd(): List<String> {
        val heard = ArrayList<String>()
        while (moveNext()) {
            heard += currentItem!!
            check(heard.size <= 100) { "never stops" }
        }
        return heard
    }

    // --- A song from a search ---------------------------------------------------------

    @Test
    fun playNowGoesBeforeTheRestOfTheQueue() {
        val q = queue(start = 1)
        q.addToQueue(listOf("added"))
        q.playNow("x")
        assertEquals("x", q.currentItem)
        assertEquals(listOf("added", "c", "d", "e"), q.upcomingItems())
        assertEquals(1, q.queuedCount()) // the one that was added, not the one playing
        assertTrue(q.movePrevious())
        assertEquals("b", q.currentItem)
    }

    @Test
    fun playNowKeepsTheShuffledOrder() {
        for (mode in listOf(ShuffleMode.Smart, ShuffleMode.Random)) for (seed in 1..20) {
            val q = queue(shuffle = mode, seed = seed)
            q.addToQueue(listOf("added"))
            val before = q.upcomingItems()
            q.playNow("x")
            assertEquals("x", q.currentItem)
            assertEquals(before, q.upcomingItems())
            q.playNow("y") // and another one after it
            assertEquals("y", q.currentItem)
            assertEquals(before, q.upcomingItems())
        }
    }

    @Test
    fun playNowAfterTheLastSong() {
        val q = queue(start = 4, repeat = RepeatMode.One)
        q.playNow("x")
        assertEquals("x", q.currentItem)
        assertEquals(emptyList<String>(), q.upcomingItems())
        val empty = PlaybackQueue<String>()
        empty.playNow("x")
        assertTrue(empty.isEmpty)
    }

    // --- Starting -------------------------------------------------------------------

    @Test
    fun emptyQueueGoesNowhere() {
        val q = PlaybackQueue<String>()
        q.setQueue(emptyList(), 0)
        assertTrue(q.isEmpty)
        assertNull(q.currentItem)
        assertFalse(q.peekNext())
        assertFalse(q.moveNext())
        assertFalse(q.movePrevious())
        assertNull(q.save())
        q.playNext(listOf("x"))
        q.addToQueue(listOf("x"))
        assertTrue(q.isEmpty)
    }

    @Test
    fun startIndexIsClamped() {
        assertEquals("e", queue(start = 99).currentItem)
        assertEquals("a", queue(start = -1).currentItem)
    }

    @Test
    fun settingANewQueueForgetsTheOldOne() {
        val q = queue()
        q.moveNext()
        q.playNext(listOf("x"))
        q.peekNext()
        q.setQueue(listOf("m", "n"), 0)
        assertFalse(q.hasPendingNext)
        assertEquals(emptyList<String>(), q.playedItems())
        assertEquals(0, q.queuedCount())
        assertEquals(listOf("n"), q.playToEnd())
    }

    // --- Pending next ---------------------------------------------------------------

    @Test
    fun peekingDoesNotMove() {
        val q = queue()
        val version = q.version
        assertTrue(q.peekNext())
        assertEquals("b", q.pendingNextItem)
        assertEquals("a", q.currentItem)
        assertEquals(listOf("b", "c", "d", "e"), q.upcomingItems())
        assertEquals(version, q.version)
        q.commitPendingNext()
        assertEquals("b", q.currentItem)
        assertFalse(q.hasPendingNext)
        assertEquals(listOf("a"), q.playedItems())
    }

    @Test
    fun peekingAgainKeepsTheRandomPick() {
        for (seed in 0 until 20) {
            val q = queue(shuffle = ShuffleMode.Random, seed = seed)
            q.peekNext()
            val pick = q.pendingNextEntry
            repeat(10) {
                assertTrue(q.peekNext())
                assertEquals(pick, q.pendingNextEntry)
            }
            q.moveNext()
            assertEquals(pick, q.currentEntry)
        }
    }

    @Test
    fun cancellingAPickSkipsNothing() {
        for (mode in listOf(ShuffleMode.Off, ShuffleMode.Smart)) {
            val q = queue(shuffle = mode)
            val expected = q.upcomingItems()
            q.peekNext()
            q.cancelPendingNext()
            assertFalse(q.hasPendingNext)
            assertNull(q.pendingNextItem)
            assertEquals("a", q.currentItem)
            assertEquals(expected, q.playToEnd())
        }
    }

    @Test
    fun committingWithoutAPickDoesNothing() {
        val q = queue()
        val version = q.version
        q.commitPendingNext()
        assertEquals("a", q.currentItem)
        assertEquals(version, q.version)
    }

    @Test
    fun editsDropThePick() {
        val q = queue()
        q.peekNext()
        q.playNext(listOf("x"))
        assertFalse(q.hasPendingNext)
        q.peekNext()
        assertEquals("x", q.pendingNextItem)
    }

    // --- Repeat ---------------------------------------------------------------------

    @Test
    fun repeatCyclesOffAllOne() {
        val q = queue()
        val seen = List(3) { q.cycleRepeatMode(); q.repeatMode }
        assertEquals(listOf(RepeatMode.All, RepeatMode.One, RepeatMode.Off), seen)
    }

    @Test
    fun repeatOffStopsAfterTheLastSong() {
        val q = queue(start = 3)
        assertTrue(q.moveNext())
        assertFalse(q.moveNext())
        assertFalse(q.hasPendingNext)
        assertEquals("e", q.currentItem)
        assertFalse(q.continuesAfterUpcoming())
    }

    @Test
    fun repeatAllStartsOver() {
        val q = queue(start = 4, repeat = RepeatMode.All)
        assertTrue(q.continuesAfterUpcoming())
        assertTrue(q.moveNext())
        assertEquals("a", q.currentItem)
    }

    @Test
    fun repeatAllWithOneSongPlaysItAgain() {
        for (mode in ShuffleMode.entries) {
            val q = queue(listOf("a"), shuffle = mode, repeat = RepeatMode.All)
            assertTrue("$mode", q.moveNext())
            assertEquals("a", q.currentItem)
        }
    }

    /** Looping the song is the player's job: a Next still advances, and stops at the end like Off. */
    @Test
    fun repeatOneStillMovesOnButDoesNotWrap() {
        val q = queue(start = 3, repeat = RepeatMode.One)
        assertTrue(q.moveNext())
        assertEquals("e", q.currentItem)
        assertFalse(q.moveNext())
        assertEquals("e", q.currentItem)
    }

    @Test
    fun turningRepeatAllOffDropsTheWrapAroundPick() {
        val q = queue(start = 4, repeat = RepeatMode.All)
        assertTrue(q.peekNext())
        q.cycleRepeatMode()
        assertFalse(q.hasPendingNext)
        assertFalse(q.peekNext())
    }

    // --- Shuffle --------------------------------------------------------------------

    @Test
    fun shuffleCyclesOffRandomSmartAndKeepsTheCurrentSong() {
        val q = queue(start = 2)
        for (mode in listOf(ShuffleMode.Random, ShuffleMode.Smart, ShuffleMode.Off)) {
            q.cycleShuffleMode()
            assertEquals(mode, q.shuffleMode)
            assertEquals("c", q.currentItem)
            assertEquals(songs, q.items)
        }
        assertEquals(listOf("d", "e"), q.upcomingItems())
    }

    @Test
    fun smartPlaysEverySongOnce() {
        val orders = HashSet<List<String>>()
        for (seed in 0 until 30) {
            val q = queue(start = 2, shuffle = ShuffleMode.Smart, seed = seed)
            assertEquals("c", q.currentItem)
            val shown = q.upcomingItems()
            val heard = q.playToEnd()
            assertEquals(shown, heard)
            assertEquals(listOf("a", "b", "d", "e"), heard.sorted())
            orders += heard
        }
        assertTrue("always the same order", orders.size > 1)
    }

    @Test
    fun smartLapsEachPlayEverySongWithoutAnImmediateRepeat() {
        for (seed in 0 until 30) {
            val q = queue(shuffle = ShuffleMode.Smart, repeat = RepeatMode.All, seed = seed)
            val heard = mutableListOf(q.currentItem!!)
            repeat(songs.size * 4 - 1) {
                assertTrue(q.moveNext())
                heard += q.currentItem!!
            }
            for (lap in heard.chunked(songs.size)) assertEquals(songs, lap.sorted())
            heard.zipWithNext { x, y -> assertNotEquals("seed $seed", x, y) }
        }
    }

    @Test
    fun cancellingANewLapKeepsTheFinishedOne() {
        val q = queue(shuffle = ShuffleMode.Smart, repeat = RepeatMode.All)
        repeat(4) { q.moveNext() }
        val last = q.currentItem
        assertTrue(q.peekNext())
        q.cancelPendingNext()
        assertEquals(last, q.currentItem)
        assertEquals(emptyList<String>(), q.upcomingItems())
    }

    @Test
    fun smartOrderIsFollowedAndCarriesOnFromTheLastSong() {
        val q = queue(repeat = RepeatMode.All)
        // Backwards from the starting song.
        q.smartOrder = { items, start -> items.indices.map { (start - it).mod(items.size) } }
        q.cycleShuffleMode()
        q.cycleShuffleMode()
        assertEquals(listOf("e", "d", "c", "b"), q.upcomingItems())
        repeat(4) { q.moveNext() }
        assertEquals("b", q.currentItem)
        q.moveNext()
        assertEquals("a", q.currentItem)
        assertEquals(listOf("e", "d", "c", "b"), q.upcomingItems())
    }

    @Test
    fun reshuffleKeepsAddedSongsFirst() {
        val q = queue(shuffle = ShuffleMode.Smart)
        q.playNext(listOf("x", "y"))
        q.smartOrder = { items, start -> listOf(start) + (items.indices - start).reversed() }
        q.reshuffle()
        assertEquals("a", q.currentItem)
        assertEquals(listOf("x", "y", "e", "d", "c", "b"), q.upcomingItems())
        assertEquals(2, q.queuedCount())
    }

    @Test
    fun randomNeverRepeatsTheCurrentSongAndStopsAfterAQueuesWorth() {
        for (seed in 0 until 30) {
            val q = queue(shuffle = ShuffleMode.Random, seed = seed)
            assertTrue(q.continuesAfterUpcoming())
            val heard = listOf("a") + q.playToEnd()
            assertEquals(songs.size, heard.size)
            assertTrue(songs.containsAll(heard))
            heard.zipWithNext { x, y -> assertNotEquals("seed $seed", x, y) }
            assertFalse(q.continuesAfterUpcoming())
        }
    }

    @Test
    fun randomWithRepeatAllGoesOn() {
        val q = queue(shuffle = ShuffleMode.Random, repeat = RepeatMode.All)
        repeat(50) { assertTrue(q.moveNext()) }
    }

    @Test
    fun addedSongsStayFirstThroughEveryShuffleMode() {
        val q = queue()
        q.addToQueue(listOf("x", "y"))
        q.cycleShuffleMode() // Random
        assertEquals(listOf("x", "y"), q.upcomingItems())
        q.cycleShuffleMode() // Smart
        assertEquals(listOf("x", "y"), q.upcomingItems().take(2))
        assertEquals((songs - "a").toSet(), q.upcomingItems().drop(2).toSet())
        q.cycleShuffleMode() // Off
        assertEquals(listOf("x", "y", "b", "c", "d", "e"), q.upcomingItems())
        assertEquals(2, q.queuedCount())
    }

    // --- History --------------------------------------------------------------------

    @Test
    fun previousRetracesShuffledSongs() {
        for (mode in listOf(ShuffleMode.Random, ShuffleMode.Smart)) {
            val q = queue(start = 2, shuffle = mode)
            val heard = mutableListOf(q.currentItem)
            repeat(3) { q.moveNext(); heard += q.currentItem }
            assertEquals(heard.dropLast(1), q.playedItems())
            for (song in heard.dropLast(1).reversed()) {
                assertTrue(q.movePrevious())
                assertEquals(song, q.currentItem)
            }
            assertFalse("$mode", q.movePrevious())
            assertEquals("c", q.currentItem)
        }
    }

    @Test
    fun previousWithoutHistoryStepsBackInOrder() {
        val q = queue(start = 2)
        assertTrue(q.movePrevious())
        assertEquals("b", q.currentItem)
        assertEquals(emptyList<String>(), q.playedItems())
        q.moveNext()
        assertEquals("c", q.currentItem)
        assertTrue(q.movePrevious())
        assertEquals("b", q.currentItem)
        assertTrue(q.movePrevious())
        assertEquals("a", q.currentItem)
        assertFalse(q.movePrevious())
    }

    @Test
    fun previousDropsThePick() {
        val q = queue()
        q.moveNext()
        q.peekNext()
        assertTrue(q.movePrevious())
        assertFalse(q.hasPendingNext)
        q.moveNext()
        assertEquals("b", q.currentItem)
    }

    @Test
    fun previousGoesBackAcrossTheWrapAround() {
        val q = queue(start = 4, repeat = RepeatMode.All)
        q.moveNext()
        assertTrue(q.movePrevious())
        assertEquals("e", q.currentItem)
    }

    @Test
    fun jumpingAheadSkipsTheSongsBetween() {
        for (mode in listOf(ShuffleMode.Off, ShuffleMode.Smart)) {
            val q = queue(shuffle = mode)
            val before = q.upcomingItems()
            assertTrue(q.jumpTo(q.upcoming()[2].id))
            assertEquals(before[2], q.currentItem)
            assertEquals(before.drop(3), q.upcomingItems())
            assertEquals(listOf("a"), q.playedItems())
            q.movePrevious()
            assertEquals("a", q.currentItem)
        }
    }

    @Test
    fun jumpingToTheCurrentOrAnUnknownSongDoesNothing() {
        val q = queue()
        assertFalse(q.jumpTo(q.currentEntry!!.id))
        assertFalse(q.jumpTo(999))
        assertEquals("a", q.currentItem)
    }

    @Test
    fun jumpingBackInSmartLeavesUpcomingAlone() {
        val q = queue(shuffle = ShuffleMode.Smart)
        val first = q.currentEntry!!.id
        repeat(2) { q.moveNext() }
        val upcoming = q.upcomingItems()
        assertTrue(q.jumpTo(first))
        assertEquals("a", q.currentItem)
        assertEquals(upcoming, q.upcomingItems())
    }

    @Test
    fun previousInANewSmartLapTakesTheSongOutOfUpcoming() {
        for (seed in 0 until 30) {
            val q = queue(shuffle = ShuffleMode.Smart, repeat = RepeatMode.All, seed = seed)
            repeat(songs.size) { q.moveNext() } // the first song of the second lap
            repeat(3) {
                assertTrue(q.movePrevious())
                assertFalse("seed $seed", q.currentItem in q.upcomingItems())
            }
            val current = q.currentItem!!
            val played = q.playedItems()
            q.clearUpcoming()
            assertEquals(current, q.currentItem)
            assertTrue(current in q.items)
            assertEquals(emptyList<String>(), q.upcomingItems())
            assertEquals(current, q.save()!!.let { it.items[it.currentIndex] })
            assertEquals(played.filter { it in q.items }, q.playedItems())
        }
    }

    @Test
    fun previousKeepsAddedSongsFirst() {
        for (mode in ShuffleMode.entries) {
            val q = queue(shuffle = mode)
            q.moveNext()
            q.playNext(listOf("x", "y"))
            assertTrue(q.movePrevious())
            assertEquals("a", q.currentItem)
            assertEquals("$mode", listOf("x", "y"), q.upcomingItems().take(2))
            assertEquals(2, q.queuedCount())
            q.clearQueued()
            assertEquals(songs.sorted(), q.items.sorted())
            assertEquals(0, q.queuedCount())
        }
    }

    @Test
    fun steppingBackWithoutHistoryKeepsAddedSongsFirst() {
        val q = queue(start = 2)
        q.playNext(listOf("x"))
        assertTrue(q.movePrevious())
        assertEquals("b", q.currentItem)
        assertEquals(listOf("x", "c", "d", "e"), q.upcomingItems())
        assertEquals(1, q.queuedCount())
    }

    @Test
    fun previousAcrossTheWrapAroundKeepsAddedSongs() {
        val q = queue(start = 4, repeat = RepeatMode.All)
        q.moveNext()
        q.playNext(listOf("x"))
        assertTrue(q.movePrevious())
        assertEquals("e", q.currentItem)
        assertEquals(listOf("x"), q.upcomingItems())
        assertEquals(1, q.queuedCount())
    }

    @Test
    fun jumpingBackKeepsAddedSongsFirst() {
        val q = queue()
        val first = q.currentEntry!!.id
        q.moveNext()
        q.playNext(listOf("x"))
        assertTrue(q.jumpTo(first))
        assertEquals(listOf("x", "b", "c", "d", "e"), q.upcomingItems())
        assertEquals(1, q.queuedCount())
    }

    @Test
    fun removingASongBetweenTwoPlaysOfAnotherLeavesOnePlay() {
        val q = queue()
        val first = q.currentEntry!!.id
        q.jumpTo(q.idOf("c"))
        q.jumpTo(first)
        assertEquals(listOf("a", "c"), q.playedItems())
        q.removeUpcoming(q.idOf("c"))
        assertEquals("a", q.currentItem)
        assertEquals(emptyList<String>(), q.playedItems())
        assertFalse(q.movePrevious())
    }

    // --- Edits ----------------------------------------------------------------------

    @Test
    fun playNextGoesFirstAndAddToQueueAfterOtherAddedSongs() {
        for (mode in ShuffleMode.entries) {
            val q = queue(shuffle = mode)
            val rest = q.upcomingItems()
            q.addToQueue(listOf("x"))
            q.addToQueue(listOf("y"))
            q.playNext(listOf("m", "n"))
            assertEquals("$mode", listOf("m", "n", "x", "y") + rest, q.upcomingItems())
            assertEquals(4, q.queuedCount())
            assertEquals("a", q.currentItem)
            assertEquals(9, q.items.size)
            val heard = List(4) { q.moveNext(); q.currentItem }
            assertEquals(listOf("m", "n", "x", "y"), heard)
            assertEquals(0, q.queuedCount())
        }
    }

    @Test
    fun theSameSongTwiceIsTwoEntries() {
        val q = queue(listOf("a", "b"))
        q.playNext(listOf("b"))
        val (added, original) = q.upcoming()
        assertNotEquals(added.id, original.id)
        q.removeUpcoming(added.id)
        assertEquals(listOf(original), q.upcoming())
    }

    @Test
    fun movingReordersWhatPlays() {
        for (mode in listOf(ShuffleMode.Off, ShuffleMode.Smart)) {
            val q = queue(shuffle = mode)
            val (w, x, y, z) = q.upcomingItems()
            q.moveUpcoming(q.idOf(z), 0)
            assertEquals(listOf(z, w, x, y), q.upcomingItems())
            q.moveUpcoming(q.idOf(z), 99)
            assertEquals(listOf(w, x, y, z), q.upcomingItems())
            q.moveUpcoming(q.idOf(w), 1)
            assertEquals(listOf(x, w, y, z), q.playToEnd())
        }
    }

    @Test
    fun movingAddedSongsInRandom() {
        val q = queue(shuffle = ShuffleMode.Random)
        q.addToQueue(listOf("x", "y", "z"))
        q.moveUpcoming(q.idOf("z"), 0)
        assertEquals(listOf("z", "x", "y"), q.upcomingItems())
        q.moveNext()
        assertEquals("z", q.currentItem)
    }

    @Test
    fun removingAnUpcomingSong() {
        for (mode in listOf(ShuffleMode.Off, ShuffleMode.Smart)) {
            val q = queue(shuffle = mode)
            q.moveNext()
            val current = q.currentItem
            val (gone, next, last) = q.upcomingItems()
            q.removeUpcoming(q.idOf(gone))
            assertEquals(current, q.currentItem)
            assertFalse(gone in q.items)
            assertEquals(listOf(next, last), q.playToEnd())
        }
    }

    @Test
    fun theCurrentAndPlayedSongsCannotBeRemovedOrMoved() {
        for (mode in ShuffleMode.entries) {
            val q = queue(shuffle = mode)
            q.moveNext()
            val current = q.currentEntry!!
            val upcoming = q.upcoming()
            val version = q.version
            for (id in listOf(current.id, q.played().single().id)) {
                q.removeUpcoming(id)
                q.moveUpcoming(id, 0)
            }
            assertEquals(songs, q.items)
            assertEquals(current, q.currentEntry)
            assertEquals(upcoming, q.upcoming())
            assertEquals(version, q.version)
        }
    }

    @Test
    fun clearingUpcomingLeavesTheCurrentAndPlayedSongs() {
        for (mode in ShuffleMode.entries) {
            val q = queue(shuffle = mode)
            q.addToQueue(listOf("x"))
            q.moveNext()
            q.clearUpcoming()
            assertEquals("x", q.currentItem)
            assertEquals("$mode", emptyList<String>(), q.upcomingItems())
            assertFalse(q.moveNext())
            assertTrue(q.movePrevious())
            assertEquals("a", q.currentItem)
        }
    }

    @Test
    fun clearingAddedSongsKeepsTheRest() {
        for (mode in ShuffleMode.entries) {
            val q = queue(shuffle = mode)
            val rest = q.upcomingItems()
            q.addToQueue(listOf("x", "y"))
            q.clearQueued()
            assertEquals(rest, q.upcomingItems())
            assertEquals(songs, q.items)
            assertEquals(0, q.queuedCount())
        }
    }

    @Test
    fun updatingItemsKeepsPositionsAndThePick() {
        val q = queue(start = 1)
        val id = q.currentEntry!!.id
        q.peekNext()
        q.updateItems { it.uppercase() }
        assertEquals(QueueEntry(id, "B"), q.currentEntry)
        assertEquals("C", q.pendingNextItem)
        assertEquals(listOf("A", "B", "C", "D", "E"), q.items)
    }

    // --- Saving ---------------------------------------------------------------------

    private fun saved(
        current: Int,
        history: List<Int> = listOf(current),
        order: List<Int> = emptyList(),
        pos: Int = -1,
        userQueued: List<Int> = emptyList(),
        shuffle: ShuffleMode = ShuffleMode.Off,
    ) = SavedQueue(songs, current, history, order, pos, userQueued, shuffle, RepeatMode.All, "Album")

    private fun SavedQueue<String>.without(vararg gone: String) = mapItemsNotNull { s -> s.takeIf { it !in gone } }

    @Test
    fun savingAndRestoringCarriesOnWhereItWas() {
        for (mode in ShuffleMode.entries) {
            val q = queue(start = 1, shuffle = mode, repeat = RepeatMode.All)
            q.moveNext()
            q.addToQueue(listOf("x", "y"))
            val state = q.save()!!
            val back = PlaybackQueue<String>(Random(99)).apply { restore(state) }
            assertEquals(state, back.save())
            assertEquals(q.currentItem, back.currentItem)
            assertEquals("$mode", q.upcomingItems(), back.upcomingItems())
            assertEquals(q.playedItems(), back.playedItems())
            assertEquals(2, back.queuedCount())
            assertEquals(mode, back.shuffleMode)
            assertEquals(RepeatMode.All, back.repeatMode)
        }
    }

    @Test
    fun restoringNothingChangesNothing() {
        val q = queue()
        q.restore(SavedQueue(emptyList(), 0, emptyList(), emptyList(), -1, emptyList(), ShuffleMode.Smart, RepeatMode.All))
        assertEquals("a", q.currentItem)
        assertEquals(ShuffleMode.Off, q.shuffleMode)
    }

    @Test
    fun restoringIgnoresPositionsOutsideTheQueue() {
        val q = PlaybackQueue<String>()
        q.restore(saved(current = 77, history = listOf(1, 50), userQueued = listOf(-1, 60)))
        assertEquals("e", q.currentItem)
        assertEquals(listOf("b"), q.playedItems())
        assertEquals(0, q.queuedCount())
    }

    @Test
    fun restoringABrokenSmartOrderMakesAFreshOne() {
        val broken = listOf(
            saved(1, order = listOf(1, 0), pos = 0, userQueued = listOf(3), shuffle = ShuffleMode.Smart),
            saved(1, order = listOf(1, 0, 0, 2, 3), pos = 0, userQueued = listOf(3), shuffle = ShuffleMode.Smart),
            saved(1, order = listOf(1, 0, 2, 3, 4), pos = 5, userQueued = listOf(3), shuffle = ShuffleMode.Smart),
        )
        for (state in broken) {
            val q = PlaybackQueue<String>(Random(1)).apply { restore(state) }
            assertEquals("b", q.currentItem)
            assertEquals("d", q.upcomingItems().first())
            assertEquals(listOf("a", "c", "d", "e"), q.upcomingItems().sorted())
        }
    }

    @Test
    fun missingSongsAreDroppedAndPositionsRemapped() {
        val state = saved(
            current = 3, history = listOf(0, 1, 3), order = listOf(0, 1, 3, 2, 4), pos = 2,
            userQueued = listOf(2, 4), shuffle = ShuffleMode.Smart,
        )
        val left = state.without("b", "c")
        assertEquals(
            SavedQueue(
                items = listOf("a", "d", "e"), currentIndex = 1, history = listOf(0, 1),
                shuffleOrder = listOf(0, 1, 2), shufflePos = 1, userQueued = listOf(2),
                shuffleMode = ShuffleMode.Smart, repeatMode = RepeatMode.All, context = "Album",
            ),
            left,
        )
        val q = PlaybackQueue<String>().apply { restore(left!!) }
        assertEquals("d", q.currentItem)
        assertEquals(listOf("a"), q.playedItems())
        assertEquals(listOf("e"), q.upcomingItems())
    }

    @Test
    fun aMissingCurrentSongGivesWayToTheNextOneLeft() {
        val state = saved(current = 2, history = listOf(1, 2))
        assertEquals("e", state.without("c", "d")!!.let { it.items[it.currentIndex] })
        val q = PlaybackQueue<String>().apply { restore(state.without("c")!!) }
        assertEquals("d", q.currentItem)
        assertEquals(listOf("b"), q.playedItems())
        assertEquals(listOf("e"), q.upcomingItems())
    }

    @Test
    fun aMissingCurrentSongInSmartPlaysEveryOtherSongOnce() {
        val state = saved(
            current = 2, history = listOf(0, 2), order = listOf(0, 2, 1, 3, 4), pos = 1, shuffle = ShuffleMode.Smart,
        ).copy(repeatMode = RepeatMode.Off)
        val q = PlaybackQueue<String>().apply { restore(state.without("c")!!) }
        assertEquals("d", q.currentItem)
        assertEquals(listOf("b", "e"), q.upcomingItems())
        assertEquals(listOf("b", "e"), q.playToEnd())
    }

    /** Versions up to 1.4.4 could save the current song as still to come. */
    @Test
    fun aCurrentSongSavedAsUpcomingIsNotPlayedAgain() {
        val state = saved(current = 1, order = listOf(0, 2, 1, 3, 4), pos = 0, shuffle = ShuffleMode.Smart)
        val q = PlaybackQueue<String>().apply { restore(state) }
        assertEquals("b", q.currentItem)
        assertEquals(listOf("c", "d", "e"), q.upcomingItems())
        q.clearUpcoming()
        assertEquals(listOf("a", "b"), q.items)
    }

    @Test
    fun anAddedSongThatReplacesAMissingCurrentOneIsNoLongerWaiting() {
        for (mode in ShuffleMode.entries) {
            val state = saved(
                current = 2, order = listOf(2, 3, 4, 0, 1), pos = 0, userQueued = listOf(3, 4), shuffle = mode,
            )
            val q = PlaybackQueue<String>(Random(1)).apply { restore(state.without("c")!!) }
            assertEquals("d", q.currentItem)
            assertEquals("$mode", 1, q.queuedCount())
            assertEquals("e", q.upcomingItems().first())
            assertFalse("d" in q.upcomingItems())
            q.moveNext()
            assertEquals("e", q.currentItem)
        }
    }

    @Test
    fun aMissingSongBetweenTwoPlaysOfAnotherLeavesOnePlay() {
        val state = saved(current = 0, history = listOf(1, 0, 2, 0))
        val q = PlaybackQueue<String>().apply { restore(state.without("c")!!) }
        assertEquals(listOf("b"), q.playedItems())
        assertTrue(q.movePrevious())
        assertEquals("b", q.currentItem)
    }

    @Test
    fun aMissingCurrentSongAtTheEndGivesWayToTheLastOneLeft() {
        assertEquals(2, saved(current = 4).without("d", "e")!!.currentIndex)
    }

    @Test
    fun nothingLeftIsNull() {
        assertNull(saved(current = 0).mapItemsNotNull<String, String> { null })
    }
}
