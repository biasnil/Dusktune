package com.biasnil.audioforge.ui

import androidx.compose.foundation.gestures.detectDragGestures
import androidx.compose.foundation.lazy.LazyListItemInfo
import androidx.compose.foundation.lazy.LazyListLayoutInfo
import androidx.compose.foundation.lazy.LazyListState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.input.pointer.pointerInput
import com.biasnil.audioforge.data.Track
import com.biasnil.audioforge.playback.QueueEntry

/**
 * A row being dragged by its handle. The order on screen runs ahead of the
 * queue while the finger is down and is committed when it lifts. A row
 * only moves within its own section (Playing Next, or the list).
 */
internal class QueueDragState(private val listState: LazyListState) {
    var draggedId by mutableStateOf<Long?>(null)
        private set
    var order by mutableStateOf<List<QueueEntry<Track>>?>(null)
        private set
    /** Which upcoming entries are in the Playing Next section, fixed for the drag. */
    var queuedIds by mutableStateOf<Set<Long>?>(null)
        private set
    var offset by mutableFloatStateOf(0f)
        private set

    /** Layout index the dragged row should have after the last swap; until the list has been laid out again, no further swaps. */
    private var expectedIndex = -1

    fun start(id: Long, upcoming: List<QueueEntry<Track>>, queued: Set<Long>) {
        draggedId = id
        order = upcoming
        queuedIds = queued
        offset = 0f
        expectedIndex = -1
    }

    fun dragBy(dy: Float) {
        val id = draggedId ?: return
        val current = order ?: return
        val queued = queuedIds ?: return
        offset += dy
        val layout = listState.layoutInfo
        val dragged = layout.visibleItemsInfo.firstOrNull { it.key == id } ?: return
        scrollNearEdge(layout, dragged)

        if (expectedIndex >= 0 && dragged.index != expectedIndex) return
        val center = dragged.offset + offset + dragged.size / 2f
        val inQueued = id in queued
        val target = layout.visibleItemsInfo.firstOrNull {
            val key = it.key
            key is Long && key != id && (key in queued) == inQueued &&
                center >= it.offset && center < it.offset + it.size
        } ?: return
        val from = current.indexOfFirst { it.id == id }
        val to = current.indexOfFirst { it.id == target.key }
        if (from < 0 || to < 0) return
        order = current.toMutableList().apply { add(to, removeAt(from)) }
        expectedIndex = dragged.index + (to - from)
        // Next layout puts the row where the target was; shift the offset so it stays under the finger.
        val newOffset = if (to > from) target.offset + target.size - dragged.size else target.offset
        offset -= newOffset - dragged.offset
    }

    /** Near the top or bottom edge: scrolls, keeping the row under the finger. */
    private fun scrollNearEdge(layout: LazyListLayoutInfo, dragged: LazyListItemInfo) {
        val top = dragged.offset + offset
        val edge = dragged.size / 2f
        val scroll = when {
            top < layout.viewportStartOffset + edge -> -dragged.size / 4f
            top + dragged.size > layout.viewportEndOffset - edge -> dragged.size / 4f
            else -> 0f
        }
        if (scroll != 0f) offset += listState.dispatchRawDelta(scroll)
    }

    /**
     * Ends the drag. Returns the entry and its new position among [upcoming]
     * (the queue as it is now -- a song may have finished meanwhile), or null
     * if it didn't move.
     */
    fun finish(upcoming: List<QueueEntry<Track>>): Pair<Long, Int>? {
        val id = draggedId
        val final = order
        draggedId = null
        offset = 0f
        if (id == null || final == null) {
            reset()
            return null
        }
        val stillQueued = upcoming.mapTo(HashSet()) { it.id }
        val from = upcoming.indexOfFirst { it.id == id }
        val to = final.filter { it.id in stillQueued }.indexOfFirst { it.id == id }
        if (from < 0 || to < 0 || from == to) {
            reset()
            return null
        }
        // [order] stays on screen until the moved queue arrives (onQueueChanged), so the row doesn't flick back for a frame.
        return id to to
    }

    fun cancel() {
        draggedId = null
        offset = 0f
        reset()
    }

    fun onQueueChanged() {
        if (draggedId == null) reset()
    }

    /** The drag handle's gesture. [upcoming] and [queued] are read when the drag starts and ends. */
    fun handleModifier(
        id: Long,
        upcoming: () -> List<QueueEntry<Track>>,
        queued: () -> Set<Long>,
        onMove: (Long, Int) -> Unit,
    ): Modifier = Modifier.pointerInput(id) {
        detectDragGestures(
            onDragStart = { start(id, upcoming(), queued()) },
            onDrag = { change, amount ->
                change.consume()
                dragBy(amount.y)
            },
            onDragEnd = { finish(upcoming())?.let { (moved, to) -> onMove(moved, to) } },
            onDragCancel = { cancel() },
        )
    }

    private fun reset() {
        order = null
        queuedIds = null
    }
}
