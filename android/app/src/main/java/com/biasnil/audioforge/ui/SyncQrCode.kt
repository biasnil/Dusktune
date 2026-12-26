package com.biasnil.audioforge.ui

import com.google.zxing.BarcodeFormat
import com.google.zxing.BinaryBitmap
import com.google.zxing.DecodeHintType
import com.google.zxing.EncodeHintType
import com.google.zxing.PlanarYUVLuminanceSource
import com.google.zxing.ReaderException
import com.google.zxing.common.BitMatrix
import com.google.zxing.common.HybridBinarizer
import com.google.zxing.qrcode.QRCodeReader
import com.google.zxing.qrcode.QRCodeWriter
import com.google.zxing.qrcode.decoder.ErrorCorrectionLevel

// The pairing QR code: made, and found in a camera picture (ZXing). No Android.

/** [text] as a QR code, one element per square, with the four white squares around it that scanners need. */
fun qrMatrix(text: String): BitMatrix = QRCodeWriter().encode(
    text, BarcodeFormat.QR_CODE, 0, 0,
    mapOf(EncodeHintType.MARGIN to 4, EncodeHintType.ERROR_CORRECTION to ErrorCorrectionLevel.M),
)

/**
 * The QR code in a camera picture's brightness plane ([rowStride] bytes a
 * line, of which [width] are picture), or null. Only QR codes: a bar code
 * lying next to the screen is not an answer.
 */
fun readQr(brightness: ByteArray, rowStride: Int, width: Int, height: Int): String? {
    if (width <= 0 || height <= 0 || rowStride < width || brightness.size < rowStride.toLong() * height) return null
    return try {
        val source = PlanarYUVLuminanceSource(brightness, rowStride, height, 0, 0, width, height, false)
        QRCodeReader().decode(BinaryBitmap(HybridBinarizer(source)), mapOf(DecodeHintType.TRY_HARDER to true)).text
    } catch (e: ReaderException) {
        null // no code in this picture, or not a whole one
    } catch (e: RuntimeException) {
        null // a damaged code can lead ZXing outside its arrays
    }
}
