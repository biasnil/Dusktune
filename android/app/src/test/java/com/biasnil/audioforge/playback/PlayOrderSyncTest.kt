package com.biasnil.audioforge.playback

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test
import kotlin.random.Random

/** What the queue does for Sync: modes set from outside, and its order for another device. */
class PlayOrderSyncTest {
    private fun queue(mode: ShuffleMode, start: Int = 0) = PlaybackQueue<String>(Random(3)).apply {
        setShuffleMode(mode)
        setQueue(listOf("a", "b", "c", "d", "e"), start)
    }

    @Test
    fun empty() {
        val q = PlaybackQueue<String>()
        assertEquals(emptyList<String>() to 0, q.playOrder())
        assertFalse(q.hasNext)
        assertFalse(q.jumpToFirst { true })
    }

    @Test
    fun inOrder() {
        val q = queue(ShuffleMode.Off, 2)
        q.playNext(listOf("x"))
        assertEquals(listOf("a", "b", "c", "x", "d", "e") to 2, q.playOrder())
    }

    @Test
    fun smartIsTheOrderItWillPlay() {
        val q = queue(ShuffleMode.Smart, 2)
        q.moveNext()
        val (order, index) = q.playOrder()
        assertEquals(1, index)
        assertEquals(q.currentItem, order[1])
        assertEquals(q.upcoming().map { it.item }, order.drop(2))
        assertEquals(5, order.toSet().size)
    }

    @Test
    fun randomHasEverySongOnce() {
        val q = queue(ShuffleMode.Random, 2)
        repeat(3) { q.moveNext() }
        q.addToQueue(listOf("x"))
        val (order, index) = q.playOrder()
        assertEquals(q.currentItem, order[index])
        assertEquals("x", order[index + 1])
        assertEquals(listOf("a", "b", "c", "d", "e", "x"), order.sorted())
    }

    @Test
    fun hasNextAgreesWithPeekAndPicksNothing() {
        for (mode in ShuffleMode.entries) for (repeat in RepeatMode.entries) {
            val q = queue(mode)
            q.setRepeatMode(repeat)
            repeat(12) {
                val said = q.hasNext
                assertFalse(q.hasPendingNext)
                assertEquals("$mode $repeat", q.peekNext(), said)
                q.moveNext()
            }
        }
    }

    @Test
    fun modesAreSetNotToggled() {
        val q = queue(ShuffleMode.Off)
        q.setShuffleMode(ShuffleMode.Smart)
        val order = q.playOrder()
        q.setShuffleMode(ShuffleMode.Smart)
        assertEquals(order, q.playOrder()) // asked twice, shuffled once
        q.setRepeatMode(RepeatMode.One)
        q.setRepeatMode(RepeatMode.One)
        assertEquals(RepeatMode.One, q.repeatMode)
        assertTrue(q.jumpToFirst { it == "d" })
        assertEquals("d", q.currentItem)
    }
}
