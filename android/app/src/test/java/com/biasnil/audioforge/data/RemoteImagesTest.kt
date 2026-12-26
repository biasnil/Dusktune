package com.biasnil.audioforge.data

import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.IOException
import java.net.SocketTimeoutException
import java.net.UnknownHostException

class RemoteImagesTest {
    @Test
    fun noConnectionIsTriedAgainSoon() {
        assertTrue(retryImageAfterMs(UnknownHostException("host")) <= 10_000)
        assertTrue(retryImageAfterMs(SocketTimeoutException()) <= 10_000)
    }

    @Test
    fun aMissingOrBrokenPictureWaits() {
        assertEquals(600_000L, retryImageAfterMs(IOException("HTTP 404 for https://x")))
        assertEquals(600_000L, retryImageAfterMs(null))
    }
}
