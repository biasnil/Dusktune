package com.biasnil.audioforge.ui

import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.gestures.drag
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.MaterialTheme
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.PathEffect
import androidx.compose.ui.graphics.drawscope.DrawScope
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.layout.onSizeChanged
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.unit.dp
import com.biasnil.audioforge.R
import com.biasnil.audioforge.edit.AudioEdit
import com.biasnil.audioforge.edit.PcmSource
import com.biasnil.audioforge.edit.WaveView

/** The whole edit, small, with [view]'s part outlined; tap or drag to move the view there. */
@Composable
internal fun WaveOverview(
    source: PcmSource,
    edit: AudioEdit,
    view: WaveView,
    playhead: Long,
    onJump: (Long) -> Unit,
    modifier: Modifier = Modifier,
) {
    val colors = MaterialTheme.colorScheme
    var width by remember { mutableIntStateOf(0) }
    val bars = rememberWaveBars(source, edit, 0, edit.length, width)
    val total = edit.length.coerceAtLeast(1)
    val currentOnJump by rememberUpdatedState(onJump)
    val overviewLabel = stringResource(R.string.editor_overview)
    Canvas(
        modifier
            .clip(RoundedCornerShape(6.dp))
            .background(colors.surfaceContainerLow)
            .onSizeChanged { width = it.width }
            .semantics { contentDescription = overviewLabel }
            .pointerInput(total) {
                awaitEachGesture {
                    val down = awaitFirstDown()
                    currentOnJump((down.position.x / size.width * total).toLong())
                    drag(down.id) { change ->
                        currentOnJump((change.position.x / size.width * total).toLong())
                        change.consume()
                    }
                }
            },
    ) {
        drawWaveBars(bars, colors.onSurfaceVariant.copy(alpha = 0.6f), minHalfHeight = 0.5f)
        val left = view.start.toFloat() / total * size.width
        val right = view.end.toFloat() / total * size.width
        val shown = Size((right - left).coerceAtLeast(2f), size.height)
        drawRect(colors.primary.copy(alpha = 0.18f), topLeft = Offset(left, 0f), size = shown)
        drawRect(colors.primary, topLeft = Offset(left, 0f), size = shown, style = Stroke(width = 1.5.dp.toPx()))
        drawVerticalLine(colors.onSurface, playhead.toFloat() / total * size.width, strokeWidth = 1.5.dp.toPx())
    }
}

/**
 * The edit's waveform between [from] and [to] (edited timeline), with the
 * playhead and [markers]. Tap to move the playhead.
 */
@Composable
internal fun Waveform(
    source: PcmSource,
    edit: AudioEdit,
    from: Long,
    to: Long,
    playhead: Long,
    markers: List<Long>,
    onTap: (Long) -> Unit,
    modifier: Modifier = Modifier,
) {
    val colors = MaterialTheme.colorScheme
    val span = (to - from).coerceAtLeast(1)
    var width by remember { mutableIntStateOf(0) }
    val bars = rememberWaveBars(source, edit, from, to, width)
    Canvas(
        modifier
            .clip(RoundedCornerShape(8.dp))
            .background(colors.surfaceContainer)
            .onSizeChanged { width = it.width }
            .pointerInput(from, to) {
                detectTapGestures { onTap(from + (it.x / size.width.coerceAtLeast(1) * span).toLong().coerceIn(0, span)) }
            },
    ) {
        fun xOf(frame: Long) = (frame - from).toFloat() / span * size.width
        drawWaveBars(bars, colors.primary)
        for (marker in markers) {
            if (marker in from..to) drawVerticalLine(colors.tertiary, xOf(marker), strokeWidth = 2f)
        }
        if (playhead in from..to) drawVerticalLine(colors.onSurface, xOf(playhead), strokeWidth = 3f)
    }
}

@Composable
internal fun rememberWaveBars(source: PcmSource, edit: AudioEdit, from: Long, to: Long, width: Int): FloatArray =
    remember(source, edit, from, to, width) { waveBars(source, edit, from, to, width / BAR_PX) }

/** [count] levels (0..1): the loudest moment of each slice of [from, to) of the edit. */
private fun waveBars(source: PcmSource, edit: AudioEdit, from: Long, to: Long, count: Int): FloatArray {
    if (count <= 0) return FloatArray(0)
    val bars = FloatArray(count)
    val perBar = (to - from).toDouble() / count
    for (i in 0 until count) {
        val start = from + (i * perBar).toLong()
        val end = (from + ((i + 1) * perBar).toLong()).coerceAtLeast(start + 1)
        // Walk the parts of the original this slice covers.
        var at = start
        var peak = 0f
        while (at < end) {
            val sourceAt = edit.toSource(at)
            val first = (sourceAt / PcmSource.PEAK_FRAMES).toInt()
            if (first in source.peaks.indices && source.peaks[first] > peak) peak = source.peaks[first]
            at += PcmSource.PEAK_FRAMES
        }
        bars[i] = peak
    }
    return bars
}

internal fun DrawScope.drawWaveBars(bars: FloatArray, color: Color, maxHalfHeight: Float = size.height / 2, minHalfHeight: Float = 1f) {
    val mid = size.height / 2
    val barWidth = size.width / bars.size.coerceAtLeast(1)
    bars.forEachIndexed { i, level ->
        val h = (level * maxHalfHeight).coerceAtLeast(minHalfHeight)
        drawRect(color, topLeft = Offset(i * barWidth, mid - h), size = Size((barWidth - 1f).coerceAtLeast(1f), h * 2))
    }
}

internal fun DrawScope.drawVerticalLine(color: Color, x: Float, strokeWidth: Float, pathEffect: PathEffect? = null) =
    drawLine(color, Offset(x, 0f), Offset(x, size.height), strokeWidth = strokeWidth, pathEffect = pathEffect)

private const val BAR_PX = 3
