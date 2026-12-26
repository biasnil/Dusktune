package com.biasnil.audioforge.ui

import com.biasnil.audioforge.sync.SyncAddress
import com.biasnil.audioforge.sync.SyncPairing
import com.biasnil.audioforge.sync.SyncQr
import com.google.zxing.BarcodeFormat
import com.google.zxing.common.BitMatrix
import com.google.zxing.oned.Code128Writer
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import kotlin.random.Random

class SyncQrCodeTest {
    private val text = SyncQr(
        "Büro PC 桌面", "pc", List(4) { SyncAddress("192.168.100.10$it", 45833) }, ByteArray(32) { it.toByte() }, SyncPairing.newQrSecret(),
    ).encode()

    /** [matrix] as a camera would see it: [scale] pixels a square, somewhere in a grey picture with padded lines. */
    private fun picture(matrix: BitMatrix, scale: Int, width: Int, height: Int, rowStride: Int): ByteArray {
        val left = (width - matrix.width * scale) / 2
        val top = (height - matrix.height * scale) / 2
        val random = Random(1)
        return ByteArray(rowStride * height) { i ->
            val x = i % rowStride
            val y = i / rowStride
            val inside = x in left until left + matrix.width * scale && y in top until top + matrix.height * scale
            val level = when {
                x >= width -> 0
                !inside -> 120
                matrix.get((x - left) / scale, (y - top) / scale) -> 40
                else -> 210
            }
            (level + random.nextInt(-15, 16)).coerceIn(0, 255).toByte()
        }
    }

    @Test
    fun theLongestCodeIsReadBackFromACameraPicture() {
        val matrix = qrMatrix(text)
        assertEquals(text, readQr(picture(matrix, 6, 1280, 720, 1344), 1344, 1280, 720))
    }

    @Test
    fun hasAWhiteBorderOfFourSquares() {
        val matrix = qrMatrix(text)
        for (i in 0 until matrix.width) for (edge in 0 until 4) {
            assertFalse(matrix.get(i, edge) || matrix.get(edge, i) || matrix.get(i, matrix.height - 1 - edge) || matrix.get(matrix.width - 1 - edge, i))
        }
        assertTrue(matrix.get(4, 4))
    }

    @Test
    fun noCodeIsNull() {
        assertNull(readQr(ByteArray(640 * 480) { 100 }, 640, 640, 480))
        assertNull(readQr(Random(3).nextBytes(640 * 480), 640, 640, 480))
    }

    @Test
    fun onlyQrCodes() {
        val bars = Code128Writer().encode("AFSYNC:1?n=x", BarcodeFormat.CODE_128, 600, 200)
        assertNull(readQr(picture(bars, 1, 640, 480, 640), 640, 640, 480))
    }

    @Test
    fun aDamagedPictureOrWrongSizesAreNull() {
        val good = picture(qrMatrix(text), 6, 1280, 720, 1280)
        for (y in 200 until 520) good.fill(0, y * 1280, y * 1280 + 1280)
        assertNull(readQr(good, 1280, 1280, 720))
        assertNull(readQr(ByteArray(10), 640, 640, 480))
        assertNull(readQr(ByteArray(0), 0, 0, 0))
        assertNull(readQr(ByteArray(100), 5, 10, 10))
    }
}
