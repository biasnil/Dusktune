package com.biasnil.audioforge.ui

import android.content.Context
import android.net.Uri
import androidx.compose.runtime.Composable
import androidx.compose.runtime.MutableState
import androidx.compose.runtime.Stable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.saveable.listSaver
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.platform.LocalContext
import com.biasnil.audioforge.AppContainer
import com.biasnil.audioforge.data.SongAnalysis
import com.biasnil.audioforge.data.Track
import com.biasnil.audioforge.data.safeFileName
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

/** Ordered (field key, value) pairs; saved as "KEY\u0000value" strings so edits survive rotation. */
private val FieldListSaver = listSaver<List<Pair<String, String>>?, String>(
    save = { fields -> fields.orEmpty().map { (key, value) -> key + "\u0000" + value } },
    restore = { saved ->
        saved.takeIf { it.isNotEmpty() }?.map { entry -> entry.substringBefore('\u0000') to entry.substringAfter('\u0000') }
    },
)

private val Track.fileBaseName: String get() = fileName.substringBeforeLast('.')

/** What changed that the song's .lrc should follow (null = unchanged). */
private data class LrcSync(val title: String?, val artist: String?, val newBase: String?) {
    val isEmpty: Boolean get() = title == null && artist == null && newBase == null
}

@Composable
internal fun rememberTagEditorState(track: Track, writeFile: WriteTrackFile): TagEditorState {
    val container = LocalAppContainer.current
    val context = LocalContext.current
    val scope = rememberCoroutineScope()
    val fields = rememberSaveable(stateSaver = FieldListSaver) { mutableStateOf<List<Pair<String, String>>?>(null) }
    val fileBase = rememberSaveable { mutableStateOf(track.fileBaseName) }
    return remember { TagEditorState(track, container, context, scope, writeFile, fields, fileBase) }
}

/** The tag editor's fields and file name, and saving them. */
@Stable
internal class TagEditorState(
    val track: Track,
    private val container: AppContainer,
    private val context: Context,
    private val scope: CoroutineScope,
    private val writeFile: WriteTrackFile,
    fields: MutableState<List<Pair<String, String>>?>,
    fileBase: MutableState<String>,
) {
    /** What the file had when the editor opened (the baseline for "what changed"). */
    private var original by mutableStateOf<Map<String, String>?>(null)
    var addableKeys by mutableStateOf(emptyList<String>())
        private set
    /** Null until the file has been read. */
    var fields by fields
    var loadError by mutableStateOf<String?>(null)
        private set
    var saveError by mutableStateOf<String?>(null)
    var saving by mutableStateOf(false)
        private set

    val extension = track.fileName.substringAfterLast('.', "")
    /** Only phone-library songs: an added folder's file would get a new identity, and lose its playlists and stats. */
    val canRename = track.sourceFolder == null && track.fileName.isNotEmpty()
    /** The file's name without its extension. */
    var fileBase by fileBase
    private val newBase: String get() = safeFileName(fileBase).ifEmpty { track.fileBaseName }
    private val renamed: Boolean get() = canRename && newBase != track.fileBaseName

    /** Waiting for the song's folder, to update the .lrc in it. */
    private var lrcWaiting by mutableStateOf<LrcSync?>(null)
    val asksForLrcFolder: Boolean get() = lrcWaiting != null

    val changed: Boolean
        get() = original != null && fields != null && (fields.orEmpty().toMap() != original || renamed)

    suspend fun load() {
        try {
            val read = container.tagEditor.read(track)
            original = read.values
            addableKeys = read.addableKeys
            if (fields == null) fields = read.values.toList()
        } catch (e: Exception) {
            loadError = errorMessage(context, e)
        }
    }

    private fun hasField(key: String): Boolean = fields.orEmpty().any { it.first == key }

    fun canHold(key: String): Boolean = hasField(key) || key in addableKeys

    fun setField(key: String, value: String) {
        val current = fields.orEmpty()
        fields = if (hasField(key)) current.map { if (it.first == key) key to value else it } else current + (key to value)
    }

    fun removeField(key: String) {
        fields = fields.orEmpty().filterNot { it.first == key }
    }

    fun canFillFrom(analysis: SongAnalysis): Boolean =
        (analysis.bpm != null || analysis.key != null) && (canHold("BPM") || canHold("KEY"))

    fun fillFrom(analysis: SongAnalysis) {
        analysis.bpm?.let { if (canHold("BPM")) setField("BPM", Math.round(it).toString()) }
        analysis.key?.let { if (canHold("KEY")) setField("KEY", it.tagValue) }
    }

    fun save(onDone: () -> Unit) {
        val baseline = original ?: return
        val edited = fields?.toMap() ?: return
        if (saving) return
        saving = true
        saveError = null
        val base = newBase
        val rename = renamed
        writeFile(track, {
            // Rename first: writing the tags makes Android re-read the file by its name, and
            // renaming while that's pending makes it drop the song from its index.
            if (rename) container.tagEditor.renameFile(track, if (extension.isEmpty()) base else "$base.$extension")
            if (edited != baseline) container.tagEditor.write(track, baseline, edited)
        }) { error ->
            saving = false
            when (error) {
                null -> {
                    if (rename) container.library.refresh()
                    val sync = LrcSync(
                        title = edited["TITLE"]?.takeIf { it != baseline["TITLE"] },
                        artist = edited["ARTIST"]?.takeIf { it != baseline["ARTIST"] },
                        newBase = base.takeIf { rename },
                    )
                    if (sync.isEmpty) onDone() else syncLrc(sync, onDone)
                }
                WriteCancelled -> Unit
                else -> saveError = errorMessage(context, error)
            }
        }
    }

    /** After saving: the .lrc next to the song follows a new file name, title or artist. */
    private fun syncLrc(sync: LrcSync, onDone: () -> Unit) {
        val lyrics = container.sidecarLyrics
        scope.launch {
            val lrc = withContext(Dispatchers.IO) { lyrics.find(track) }
            when {
                lrc != null -> {
                    withContext(Dispatchers.IO) { lyrics.update(track, lrc, sync.title, sync.artist, sync.newBase) }
                    onDone()
                }
                lyrics.couldAskForFolder(track) && lyrics.mayAsk -> lrcWaiting = sync
                else -> onDone()
            }
        }
    }

    fun lrcFolderPicked(folder: Uri?, onDone: () -> Unit) {
        val sync = lrcWaiting
        lrcWaiting = null
        if (folder != null && sync != null) {
            container.sidecarLyrics.grantFolder(folder)
            syncLrc(sync, onDone)
        } else {
            onDone()
        }
    }

    fun skipLrc() {
        lrcWaiting = null
    }
}
