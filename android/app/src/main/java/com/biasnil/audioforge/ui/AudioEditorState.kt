package com.biasnil.audioforge.ui

import android.content.Context
import androidx.compose.material3.SnackbarDuration
import androidx.compose.material3.SnackbarHostState
import androidx.compose.material3.SnackbarResult
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.Stable
import androidx.compose.runtime.State
import androidx.compose.runtime.derivedStateOf
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.platform.LocalContext
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import com.biasnil.audioforge.R
import com.biasnil.audioforge.edit.AudioEdit
import com.biasnil.audioforge.edit.EditPreview
import com.biasnil.audioforge.edit.Gap
import com.biasnil.audioforge.edit.PcmSource
import com.biasnil.audioforge.edit.WaveView
import com.biasnil.audioforge.edit.normalizeGainDb
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.launch
import java.util.Locale
import kotlin.math.roundToInt

@Composable
internal fun rememberAudioEditorState(source: PcmSource, ringtone: Boolean, scope: CoroutineScope): AudioEditorState {
    val context = LocalContext.current
    val preview = remember(source) { EditPreview(source, scope) }
    DisposableEffect(preview) { onDispose { preview.stop() } }
    val playing = preview.playing.collectAsStateWithLifecycle()
    val position = preview.position.collectAsStateWithLifecycle()
    val editor = remember(source) { AudioEditorState(source, preview, playing, position, ringtone, context, scope) }

    // While playing, the view follows the playhead.
    LaunchedEffect(editor.position, editor.playing) { editor.followPlayhead() }
    return editor
}

/**
 * The Audio tab's edit: its undo history, playhead, selection and the part
 * on screen. For a [ringtone] the song's start is selected at first.
 */
@Stable
internal class AudioEditorState(
    val source: PcmSource,
    private val preview: EditPreview,
    playingState: State<Boolean>,
    positionState: State<Long>,
    ringtone: Boolean,
    private val context: Context,
    private val scope: CoroutineScope,
) {
    val playing by playingState
    val position by positionState
    val snackbar = SnackbarHostState()

    /** Every edit is kept; [step] is the one in use. */
    private var history by mutableStateOf(listOf(AudioEdit.whole(source.frames)))
    private var step by mutableIntStateOf(0)
    private var draggingVolume = false

    val edit: AudioEdit get() = history[step]
    val canUndo: Boolean get() = step > 0
    val canRedo: Boolean get() = step < history.lastIndex
    val gaps: List<Gap> by derivedStateOf { edit.gaps(source.frames) }

    private val minFrames = source.msToFrames(MIN_VIEW_MS)
    var view by mutableStateOf(WaveView.whole(source.frames, minFrames))
        private set
    val canZoomIn: Boolean get() = view.frames > minFrames
    val canZoomOut: Boolean get() = view.frames < view.total

    var selection by mutableStateOf<LongRange?>(if (ringtone) 0L..minOf(source.msToFrames(RINGTONE_MS), source.frames) else null)
        private set
    var pickedGap by mutableStateOf<Gap?>(null)
        private set
    val canCut: Boolean get() = selection?.let { it.last > it.first } ?: false

    /** The selected part, or all of the edit when nothing is selected. */
    val selectedPart: AudioEdit
        get() = selection?.takeIf { it.last > it.first }?.let { edit.keepOnly(it.first, it.last) } ?: edit

    fun timeOf(frames: Long): String = formatPrecise(source.framesToMs(frames))

    fun durationOf(frames: Long): String = formatSeconds(source.framesToMs(frames))

    // Playing

    fun togglePlay() {
        if (playing) preview.stop() else preview.play(edit, selection?.first ?: position)
    }

    fun stopPreview() = preview.stop()

    fun moveTo(frame: Long) {
        val wasPlaying = playing
        clearPicked()
        preview.seek(frame)
        if (wasPlaying) preview.play(edit, frame)
    }


    fun show(next: WaveView) {
        view = next
    }

    fun zoomIn() = show(view.zoomed(ZOOM_STEP, position))

    fun zoomOut() = show(view.zoomed(1 / ZOOM_STEP, position))

    fun zoomToSelection() {
        selection?.let { show(view.around(it.first, it.last)) }
    }

    fun centerOn(frame: Long) = show(view.scrolled(frame - (view.start + view.frames / 2)))

    fun followPlayhead() {
        if (playing) show(view.showing(position))
    }

    // Selecting

    fun select(range: LongRange?) {
        selection = range
        pickedGap = null
    }

    fun pickGap(gap: Gap) {
        selection = null
        pickedGap = gap
    }

    fun selectFromPlayhead() {
        val end = selection?.last?.takeIf { it > position } ?: edit.length
        select(position..end)
    }

    fun selectToPlayhead() {
        val start = selection?.first?.takeIf { it < position } ?: 0L
        select(start..position)
    }

    private fun clearPicked() = select(null)

    // Editing

    fun undo() {
        if (canUndo) goToStep(step - 1)
    }

    fun redo() {
        if (canRedo) goToStep(step + 1)
    }

    fun cut() {
        val part = selection ?: return
        change(edit.cut(part.first, part.last), context.getString(R.string.editor_did_cut, durationOf(part.last - part.first)), playheadAt = part.first)
    }

    fun trim() {
        val part = selection ?: return
        change(edit.keepOnly(part.first, part.last), context.getString(R.string.editor_did_trim, durationOf(part.last - part.first)), playheadAt = 0)
    }

    fun restore(gap: Gap) =
        change(edit.restore(gap), context.getString(R.string.editor_did_restore, durationOf(gap.source.length)), playheadAt = gap.position)

    fun restoreAll() = change(AudioEdit.whole(source.frames), context.getString(R.string.editor_did_restore_all), playheadAt = 0)

    fun normalize() {
        val db = normalizeGainDb(source.peakOf(edit))
        change(edit.copy(gainDb = db), context.getString(R.string.editor_did_normalize, formatGain(db)), playheadAt = position)
    }

    /** One undo step per drag of the slider, not one per tick. */
    fun dragVolume(db: Float) {
        val next = edit.copy(gainDb = (db * 2).roundToInt() / 2f)
        history = history.take(if (draggingVolume) step else step + 1) + next
        step = history.lastIndex
        draggingVolume = true
    }

    fun endVolumeDrag() {
        draggingVolume = false
        if (playing) preview.play(edit, position)
    }

    /** Applies [next] as a new step (dropping anything that was undone) and says what happened. */
    private fun change(next: AudioEdit, said: String, playheadAt: Long) {
        history = history.take(step + 1) + next
        goToStep(history.lastIndex)
        preview.seek(playheadAt.coerceIn(0, next.length))
        scope.launch { offerUndo(said) }
    }

    private fun goToStep(next: Int) {
        preview.stop()
        step = next
        view = view.forTotal(edit.length)
        clearPicked()
    }

    private suspend fun offerUndo(said: String) {
        snackbar.currentSnackbarData?.dismiss()
        val result = snackbar.showSnackbar(said, actionLabel = context.getString(R.string.undo), duration = SnackbarDuration.Short)
        if (result == SnackbarResult.ActionPerformed) undo()
    }
}

internal fun formatGain(db: Float): String = String.format(Locale.ROOT, "%+.1f dB", db)

/** "2.5 s" */
private fun formatSeconds(ms: Long): String = String.format(Locale.getDefault(), "%.1f s", ms / 1000.0)

private const val ZOOM_STEP = 2f
/** What's selected at first for a ringtone. */
private const val RINGTONE_MS = 30_000L
/** The closest zoom: half a second across the screen. */
private const val MIN_VIEW_MS = 500L
