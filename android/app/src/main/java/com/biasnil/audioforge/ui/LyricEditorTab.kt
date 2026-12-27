package com.biasnil.audioforge.ui

import android.content.Context
import android.content.Intent
import android.net.Uri
import android.provider.DocumentsContract
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.itemsIndexed
import androidx.compose.foundation.lazy.rememberLazyListState
import androidx.compose.material3.Button
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.FilledTonalButton
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.Stable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import com.biasnil.audioforge.AppContainer
import com.biasnil.audioforge.R
import com.biasnil.audioforge.data.Track
import com.biasnil.audioforge.edit.AudioEdit
import com.biasnil.audioforge.edit.EditPreview
import com.biasnil.audioforge.edit.PcmSource
import com.biasnil.audioforge.lyrics.EditLine
import com.biasnil.audioforge.lyrics.LyricsState
import com.biasnil.audioforge.lyrics.editLinesFrom
import com.biasnil.audioforge.lyrics.formatLrc
import com.biasnil.audioforge.lyrics.shiftedBy
import com.biasnil.audioforge.lyrics.withTime
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

@Stable
private class LyricEditorState {
    var lines by mutableStateOf<List<EditLine>?>(null)
        private set
    var changed by mutableStateOf(false)
        private set
    var selected by mutableIntStateOf(-1)
    var message by mutableStateOf<String?>(null)

    suspend fun load(container: AppContainer, track: Track) {
        val state = container.lyrics.lyricsFor(track)
        lines = if (state is LyricsState.Synced || state is LyricsState.Plain) {
            editLinesFrom(state, container.songData.statsFor(track.uri).lyricsOffsetMs)
        } else emptyList()
    }

    suspend fun save(container: AppContainer, track: Track, lines: List<EditLine>) {
        container.lyrics.saveSynced(track, formatLrc(lines))
        // The new times already include any sync offset.
        container.songData.setLyricsOffset(track.uri, 0)
        changed = false
    }

    fun shiftAll(deltaMs: Long) = update(lines.orEmpty().shiftedBy(deltaMs))

    /** The selected line starts at [timeMs]; on to the next line, ready for its moment. */
    fun setSelectedTime(timeMs: Long) {
        val all = lines.orEmpty()
        update(all.withTime(selected, timeMs))
        selected = (selected + 1).coerceAtMost(all.lastIndex)
    }

    fun nudgeSelected(deltaMs: Long) {
        val all = lines.orEmpty()
        val timeMs = all.getOrNull(selected)?.timeMs ?: return
        update(all.withTime(selected, timeMs + deltaMs))
    }

    private fun update(next: List<EditLine>) {
        lines = next
        changed = true
    }
}

@Composable
internal fun LyricTab(track: Track, source: PcmSource) {
    val container = LocalAppContainer.current
    val context = LocalContext.current
    val scope = rememberCoroutineScope()
    val preview = remember(source) { EditPreview(source, scope) }
    DisposableEffect(preview) { onDispose { preview.stop() } }
    val playing by preview.playing.collectAsStateWithLifecycle()
    val position by preview.position.collectAsStateWithLifecycle()

    val editor = remember { LyricEditorState() }
    LaunchedEffect(track.uri) { editor.load(container, track) }

    // Android's "save as" screen, starting in the song's folder, with the song's name.
    val saveAsLrc = remember(track) { CreateLrcDocument(initialFolderOf(track)) }
    val export = rememberLauncherForActivityResult(saveAsLrc) { uri ->
        val current = editor.lines ?: return@rememberLauncherForActivityResult
        if (uri == null) return@rememberLauncherForActivityResult
        scope.launch {
            val exported = exportLrc(context, container, track, current, uri)
            editor.message = context.getString(if (exported) R.string.editor_lrc_exported else R.string.editor_save_failed)
        }
    }

    val lines = editor.lines
    if (lines == null) {
        Box(Modifier.fillMaxWidth().padding(32.dp), contentAlignment = Alignment.Center) { CircularProgressIndicator() }
        return
    }
    if (lines.isEmpty()) {
        CenteredText(stringResource(R.string.editor_no_lyrics), Modifier.fillMaxWidth().padding(32.dp))
        return
    }

    Column(Modifier.fillMaxSize()) {
        LyricPlayback(source, preview, playing, position, lines, onShiftAll = editor::shiftAll)
        LyricLines(
            editor = editor,
            lines = lines,
            positionMs = source.framesToMs(position),
            playing = playing,
            onSeek = { preview.seek(source.msToFrames(it)) },
            modifier = Modifier.weight(1f),
        )
        LyricSaveButtons(
            canSave = editor.changed,
            onSave = {
                scope.launch {
                    editor.save(container, track, lines)
                    editor.message = context.getString(R.string.editor_lyrics_saved)
                }
            },
            onExport = { export.launch(track.fileName.substringBeforeLast('.').ifEmpty { track.title } + ".lrc") },
        )
    }

    editor.message?.let { text -> EditorMessageDialog(text, onDismiss = { editor.message = null }) }
}

/** A close-up of the song around the playhead, with a mark where each line starts, and its controls. */
@Composable
private fun LyricPlayback(
    source: PcmSource,
    preview: EditPreview,
    playing: Boolean,
    position: Long,
    lines: List<EditLine>,
    onShiftAll: (Long) -> Unit,
) {
    val whole = remember(source) { AudioEdit.whole(source.frames) }
    val window = source.msToFrames(WINDOW_MS)
    val from = (position - window / 2).coerceIn(0, (source.frames - window).coerceAtLeast(0))
    Column(Modifier.padding(horizontal = 16.dp, vertical = 8.dp)) {
        Waveform(
            source = source,
            edit = whole,
            from = from,
            to = (from + window).coerceAtMost(source.frames),
            playhead = position,
            markers = lines.mapNotNull { it.timeMs?.let(source::msToFrames) },
            onTap = { frame -> preview.seek(frame) },
            modifier = Modifier.fillMaxWidth().height(72.dp),
        )
        Row(verticalAlignment = Alignment.CenterVertically) {
            IconButton(onClick = { if (playing) preview.stop() else preview.play(whole, position) }) {
                Icon(if (playing) AppIcons.Pause else AppIcons.Play, contentDescription = stringResource(if (playing) R.string.editor_stop else R.string.editor_play))
            }
            IconButton(onClick = { preview.seek(position - source.msToFrames(SKIP_MS)) }) {
                Icon(AppIcons.Replay, contentDescription = stringResource(R.string.editor_back_5))
            }
            Text(formatPrecise(source.framesToMs(position)), style = MaterialTheme.typography.labelLarge)
            Spacer(Modifier.weight(1f))
            Text(stringResource(R.string.editor_shift_all), style = MaterialTheme.typography.labelMedium)
            NudgeButtons(onNudge = onShiftAll)
            InfoButton(stringResource(R.string.editor_lyric_explanation), title = stringResource(R.string.editor_lyric))
        }
    }
}

@Composable
private fun LyricLines(
    editor: LyricEditorState,
    lines: List<EditLine>,
    positionMs: Long,
    playing: Boolean,
    onSeek: (Long) -> Unit,
    modifier: Modifier = Modifier,
) {
    val listState = rememberLazyListState()
    val current = currentEditLine(lines, positionMs)
    LaunchedEffect(current, playing) { if (playing && current >= 0) listState.animateScrollToItem((current - 2).coerceAtLeast(0)) }
    LazyColumn(modifier, state = listState) {
        itemsIndexed(lines) { index, line ->
            val isSelected = index == editor.selected
            Column(
                Modifier
                    .fillMaxWidth()
                    .background(if (isSelected) MaterialTheme.colorScheme.surfaceContainerHigh else Color.Transparent)
                    .clickable {
                        editor.selected = index
                        line.timeMs?.let(onSeek)
                    }
                    .padding(horizontal = 16.dp, vertical = 8.dp),
            ) {
                LyricLineText(line, isCurrent = index == current)
                if (isSelected) {
                    Row(verticalAlignment = Alignment.CenterVertically) {
                        FilledTonalButton(onClick = { editor.setSelectedTime(positionMs) }) { Text(stringResource(R.string.editor_set_now)) }
                        Spacer(Modifier.width(8.dp))
                        NudgeButtons(onNudge = editor::nudgeSelected, enabled = line.timeMs != null)
                    }
                }
            }
        }
    }
}

@Composable
private fun LyricLineText(line: EditLine, isCurrent: Boolean) {
    Row(verticalAlignment = Alignment.CenterVertically) {
        Text(
            line.timeMs?.let(::formatPrecise) ?: "--:--.--",
            style = MaterialTheme.typography.labelMedium,
            color = MaterialTheme.colorScheme.onSurfaceVariant,
            modifier = Modifier.width(72.dp),
        )
        Text(
            line.text.ifEmpty { "♪" },
            style = MaterialTheme.typography.bodyLarge,
            fontWeight = if (isCurrent) FontWeight.SemiBold else null,
            color = if (isCurrent) MaterialTheme.colorScheme.primary else MaterialTheme.colorScheme.onSurface,
            maxLines = 2,
            overflow = TextOverflow.Ellipsis,
        )
    }
}

@Composable
private fun NudgeButtons(onNudge: (Long) -> Unit, enabled: Boolean = true) {
    TextButton(onClick = { onNudge(-NUDGE_MS) }, enabled = enabled) { Text("−0.05") }
    TextButton(onClick = { onNudge(NUDGE_MS) }, enabled = enabled) { Text("+0.05") }
}

@Composable
private fun LyricSaveButtons(canSave: Boolean, onSave: () -> Unit, onExport: () -> Unit) {
    Row(Modifier.fillMaxWidth().padding(16.dp), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
        Button(onClick = onSave, enabled = canSave, modifier = Modifier.weight(1f)) { Text(stringResource(R.string.editor_lyrics_save)) }
        OutlinedButton(onClick = onExport, modifier = Modifier.weight(1f)) { Text(stringResource(R.string.editor_lrc_export)) }
    }
}

private suspend fun exportLrc(context: Context, container: AppContainer, track: Track, lines: List<EditLine>, uri: Uri): Boolean =
    withContext(Dispatchers.IO) {
        runCatching {
            context.contentResolver.openOutputStream(uri, "wt")!!.use { it.write(formatLrc(lines, track.title, track.artist).toByteArray()) }
            // So a later rename or retitle of the song can update it too.
            container.sidecarLyrics.rememberExport(track.uri, uri)
        }.isSuccess
    }

/** The line being sung at [positionMs]: the last timed line that's started. */
private fun currentEditLine(lines: List<EditLine>, positionMs: Long): Int {
    var index = -1
    lines.forEachIndexed { i, line -> if (line.timeMs != null && line.timeMs <= positionMs) index = i }
    return index
}

/** Where the "save as" screen starts: the song's folder on the phone's storage, if known. */
private fun initialFolderOf(track: Track): Uri? {
    if (track.sourceFolder != null) return runCatching {
        val docId = DocumentsContract.getDocumentId(Uri.parse(track.uri))
        DocumentsContract.buildDocumentUri("com.android.externalstorage.documents", docId.substringBeforeLast('/', docId))
    }.getOrNull()
    if (track.folderKey.substringBefore('|') != "external_primary") return null
    val path = track.folderKey.substringAfter('|').trimEnd('/')
    return DocumentsContract.buildDocumentUri("com.android.externalstorage.documents", "primary:$path")
}

/** Android's "save as" screen for a .lrc file, opening in [initialFolder]. */
private class CreateLrcDocument(private val initialFolder: Uri?) : ActivityResultContracts.CreateDocument("application/octet-stream") {
    override fun createIntent(context: Context, input: String): Intent =
        super.createIntent(context, input).apply {
            initialFolder?.let { putExtra(DocumentsContract.EXTRA_INITIAL_URI, it) }
        }
}

private const val WINDOW_MS = 10_000L
private const val SKIP_MS = 5_000L
private const val NUDGE_MS = 50L
