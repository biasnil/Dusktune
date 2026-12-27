package com.biasnil.audioforge.ui

import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.gestures.calculateCentroid
import androidx.compose.foundation.gestures.calculatePan
import androidx.compose.foundation.gestures.calculateZoom
import androidx.compose.foundation.gestures.drag
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.ColorScheme
import androidx.compose.material3.MaterialTheme
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.PathEffect
import androidx.compose.ui.graphics.drawscope.DrawScope
import androidx.compose.ui.hapticfeedback.HapticFeedback
import androidx.compose.ui.hapticfeedback.HapticFeedbackType
import androidx.compose.ui.input.pointer.AwaitPointerEventScope
import androidx.compose.ui.input.pointer.PointerEvent
import androidx.compose.ui.input.pointer.PointerId
import androidx.compose.ui.input.pointer.PointerInputChange
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.layout.onSizeChanged
import androidx.compose.ui.platform.LocalHapticFeedback
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.CustomAccessibilityAction
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.customActions
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.unit.dp
import com.biasnil.audioforge.R
import com.biasnil.audioforge.edit.Gap
import com.biasnil.audioforge.edit.PcmSource
import com.biasnil.audioforge.edit.WaveView
import kotlin.math.abs

/**
 * The part of the edit on screen: pinch to zoom, swipe to scroll, tap to
 * set the playhead or pick a cut marker, long-press and drag to select,
 * then drag the selection's edges.
 */
@Composable
internal fun EditorWaveform(editor: AudioEditorState, modifier: Modifier = Modifier) {
    val haptics = LocalHapticFeedback.current
    val colors = MaterialTheme.colorScheme
    val source = editor.source
    val view = editor.view
    val selection = editor.selection
    val gaps = editor.gaps
    val pickedGap = editor.pickedGap
    val playhead = editor.position
    var width by remember { mutableIntStateOf(0) }
    val bars = rememberWaveBars(source, editor.edit, view.start, view.end, width)

    val positionText = stringResource(R.string.editor_waveform_desc, editor.timeOf(playhead))
    val description = if (selection == null) positionText else positionText + " " + selectionText(editor, selection)
    val zoomInLabel = stringResource(R.string.editor_zoom_in)
    val zoomOutLabel = stringResource(R.string.editor_zoom_out)

    Canvas(
        modifier
            .clip(RoundedCornerShape(12.dp))
            .background(colors.surfaceContainerLow)
            .onSizeChanged { width = it.width }
            .semantics {
                contentDescription = description
                customActions = listOf(
                    CustomAccessibilityAction(zoomInLabel) { editor.zoomIn(); true },
                    CustomAccessibilityAction(zoomOutLabel) { editor.zoomOut(); true },
                )
            }
            .pointerInput(editor) { awaitEachGesture { handleWaveformTouch(editor, haptics) } },
    ) {
        drawTimeRuler(source, view, colors.outlineVariant)
        selection?.let { drawSelection(it, view, colors.primary) }
        drawWaveBars(bars, colors.primary.copy(alpha = 0.85f), maxHalfHeight = size.height / 2 - 14.dp.toPx())
        for (gap in gaps) drawGapMarker(gap, view, picked = gap == pickedGap, colors)
        if (playhead in view.start..view.end) drawPlayhead(view.xOf(playhead, size.width), colors.onSurface)
    }
}

@Composable
internal fun selectionText(editor: AudioEditorState, range: LongRange): String = stringResource(
    R.string.editor_selected,
    editor.timeOf(range.first),
    editor.timeOf(range.last),
    editor.timeOf(range.last - range.first),
)

private fun WaveView.xOf(frame: Long, width: Float): Float = (frame - start).toFloat() / frames.coerceAtLeast(1) * width

private fun WaveView.frameAt(x: Float, width: Int): Long = (start + (x / width * frames).toLong()).coerceIn(0, total)


private enum class WaveTouch { Tap, Move, LongPress }

private suspend fun AwaitPointerEventScope.handleWaveformTouch(editor: AudioEditorState, haptics: HapticFeedback) {
    val down = awaitFirstDown(requireUnconsumed = false)
    val viewAtDown = editor.view
    val oppositeEdge = editor.selection?.let { oppositeOfTouchedEdge(it, viewAtDown, down.position.x) }
    if (oppositeEdge != null) {
        haptics.performHapticFeedback(HapticFeedbackType.TextHandleMove)
        dragSelection(editor, down.id, anchor = oppositeEdge)
        return
    }
    when (awaitTouchKind(down)) {
        WaveTouch.Tap -> tapAt(down.position.x, viewAtDown, editor)
        WaveTouch.Move -> scrollAndZoom(editor)
        WaveTouch.LongPress -> {
            haptics.performHapticFeedback(HapticFeedbackType.LongPress)
            val anchor = editor.view.frameAt(down.position.x, size.width)
            editor.select(anchor..anchor)
            dragSelection(editor, down.id, anchor)
            // A long press without dragging selects nothing.
            if (editor.selection?.let { it.last == it.first } == true) editor.select(null)
        }
    }
}

private fun AwaitPointerEventScope.oppositeOfTouchedEdge(selection: LongRange, view: WaveView, x: Float): Long? = when {
    isNear(x, selection.last, view) -> selection.first
    isNear(x, selection.first, view) -> selection.last
    else -> null
}

private fun AwaitPointerEventScope.isNear(x: Float, frame: Long, view: WaveView): Boolean =
    abs(x - view.xOf(frame, size.width.toFloat())) < EDGE_TOUCH_DP.dp.toPx()

private suspend fun AwaitPointerEventScope.dragSelection(editor: AudioEditorState, pointer: PointerId, anchor: Long) {
    drag(pointer) { change ->
        val now = editor.view.frameAt(change.position.x, size.width)
        editor.select(minOf(anchor, now)..maxOf(anchor, now))
        change.consume()
    }
}

private suspend fun AwaitPointerEventScope.awaitTouchKind(down: PointerInputChange): WaveTouch =
    withTimeoutOrNull(viewConfiguration.longPressTimeoutMillis) {
        var kind: WaveTouch? = null
        while (kind == null) kind = touchKindOf(awaitPointerEvent(), down, viewConfiguration.touchSlop)
        kind
    } ?: WaveTouch.LongPress

private fun touchKindOf(event: PointerEvent, down: PointerInputChange, slop: Float): WaveTouch? {
    val change = event.changes.firstOrNull { it.id == down.id }
    return when {
        event.changes.count { it.pressed } > 1 -> WaveTouch.Move
        change == null || !change.pressed -> WaveTouch.Tap
        (change.position - down.position).getDistance() > slop -> WaveTouch.Move
        else -> null
    }
}

private fun AwaitPointerEventScope.tapAt(x: Float, view: WaveView, editor: AudioEditorState) {
    val gap = editor.gaps.minByOrNull { abs(view.xOf(it.position, size.width.toFloat()) - x) }
    if (gap != null && isNear(x, gap.position, view)) editor.pickGap(gap)
    else editor.moveTo(editor.view.frameAt(x, size.width))
}

/** Swipe and pinch, until every finger is up. */
private suspend fun AwaitPointerEventScope.scrollAndZoom(editor: AudioEditorState) {
    while (true) {
        val event = awaitPointerEvent()
        if (event.changes.none { it.pressed }) break
        val zoom = event.calculateZoom()
        val pan = event.calculatePan()
        var next = editor.view
        if (zoom != 1f) next = next.zoomed(zoom, next.frameAt(event.calculateCentroid().x, size.width))
        next = next.scrolled((-pan.x / size.width * next.frames).toLong())
        editor.show(next)
        event.changes.forEach { it.consume() }
    }
}

// Drawing

private fun DrawScope.drawTimeRuler(source: PcmSource, view: WaveView, color: Color) {
    val tickMs = rulerStepMs(source.framesToMs(view.frames.coerceAtLeast(1)))
    var tickAt = (source.framesToMs(view.start) / tickMs + 1) * tickMs
    while (true) {
        val x = view.xOf(source.msToFrames(tickAt), size.width)
        if (x > size.width) break
        drawLine(color, Offset(x, 0f), Offset(x, 10.dp.toPx()), strokeWidth = 1.dp.toPx())
        tickAt += tickMs
    }
}

/** A ruler step that gives a tick every 60-ish pixels' worth: 1, 5, 10, 30 or 60 seconds. */
private fun rulerStepMs(visibleMs: Long): Long = when {
    visibleMs <= 15_000 -> 1_000
    visibleMs <= 60_000 -> 5_000
    visibleMs <= 150_000 -> 10_000
    visibleMs <= 600_000 -> 30_000
    else -> 60_000
}

/** The selected part, with a line and a round grip at each edge. */
private fun DrawScope.drawSelection(range: LongRange, view: WaveView, color: Color) {
    val left = view.xOf(range.first, size.width)
    val right = view.xOf(range.last, size.width)
    drawRect(color.copy(alpha = 0.22f), topLeft = Offset(left, 0f), size = Size(right - left, size.height))
    for (x in listOf(left, right)) {
        drawVerticalLine(color, x, strokeWidth = 2.dp.toPx())
        drawCircle(color, radius = 8.dp.toPx(), center = Offset(x, size.height - 12.dp.toPx()))
    }
}

/** Where something was cut: a dashed line with a grip, brighter when [picked]. */
private fun DrawScope.drawGapMarker(gap: Gap, view: WaveView, picked: Boolean, colors: ColorScheme) {
    val x = view.xOf(gap.position, size.width)
    if (x < -1 || x > size.width + 1) return
    val color = if (picked) colors.error else colors.tertiary
    drawVerticalLine(
        color, x,
        strokeWidth = (if (picked) 3 else 2).dp.toPx(),
        pathEffect = PathEffect.dashPathEffect(floatArrayOf(8.dp.toPx(), 6.dp.toPx())),
    )
    drawCircle(color, radius = (if (picked) 9 else 7).dp.toPx(), center = Offset(x, 14.dp.toPx()))
}

private fun DrawScope.drawPlayhead(x: Float, color: Color) {
    drawVerticalLine(color, x, strokeWidth = 2.dp.toPx())
    drawCircle(color, radius = 5.dp.toPx(), center = Offset(x, 4.dp.toPx()))
}

private const val EDGE_TOUCH_DP = 24
