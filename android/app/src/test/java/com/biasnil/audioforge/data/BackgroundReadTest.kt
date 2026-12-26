package com.biasnil.audioforge.data

import kotlinx.coroutines.flow.MutableStateFlow
import org.junit.Assert.assertEquals
import org.junit.Assert.assertSame
import org.junit.Assert.assertThrows
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.IOException
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicInteger
import kotlin.concurrent.thread

class BackgroundReadTest {

    @Test
    fun startsByItselfOnAnotherThread() {
        val started = CountDownLatch(1)
        var reader: Thread? = null
        val loading = BackgroundRead { reader = Thread.currentThread(); started.countDown(); 7 }
        assertTrue(started.await(10, TimeUnit.SECONDS))
        assertEquals(7, loading.get())
        assertTrue(reader !== Thread.currentThread())
    }

    @Test
    fun readsOnceHoweverOftenItIsAsked() {
        val reads = AtomicInteger()
        val loading = BackgroundRead { reads.incrementAndGet(); listOf("a") }
        val first = loading.get()
        repeat(5) { assertSame(first, loading.get()) }
        assertEquals(1, reads.get())
    }

    /** The stores' pattern: a change made while the file is still being read is added to what it holds. */
    @Test
    fun aChangeBeforeTheReadIsDoneKeepsTheSavedData() {
        val started = CountDownLatch(1)
        val finish = CountDownLatch(1)
        val loading = BackgroundRead { started.countDown(); finish.await(); listOf("saved") }
        val flow by lazy { MutableStateFlow(loading.get()) }
        assertTrue(started.await(10, TimeUnit.SECONDS))
        val change = thread { flow.value = flow.value + "new" }
        change.join(100)
        assertTrue("didn't wait", change.isAlive)
        finish.countDown()
        change.join(10_000)
        assertEquals(listOf("saved", "new"), flow.value)
    }

    @Test
    fun aFailureReachesTheOneWhoAsks() {
        val loading = BackgroundRead<Int> { throw IOException("gone") }
        assertThrows(IOException::class.java) { loading.get() }
    }
}
