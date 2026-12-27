package com.biasnil.audioforge.ui

import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Scaffold
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import com.biasnil.audioforge.R
import com.biasnil.audioforge.data.DetectedGenre
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import com.biasnil.audioforge.tags.TagEditException
import com.biasnil.audioforge.tags.TagFileEditor
import java.io.IOException

/**
 * The desktop's manual tag editor: one row per field, core fields (Title,
 * Artist, Album...) always shown, "+ Add field" for anything else the
 * format supports, X to delete a field. Save writes into the music file;
 * Android asks first for songs from the phone's library, and added folders
 * need write access granted once.
 */
@Composable
fun TagEditorPage(trackUri: String, onBack: () -> Unit) {
    val container = LocalAppContainer.current
    val track = remember(trackUri) { container.trackInLibraryOrPlaying(trackUri) }
    if (track == null) {
        LaunchedEffect(Unit) { onBack() }
        return
    }

    val writeFile = rememberTrackFileWriter()
    val state = rememberTagEditorState(track, writeFile)
    LaunchedEffect(trackUri) { state.load() }
    val pickFolder = rememberLauncherForActivityResult(ActivityResultContracts.OpenDocumentTree()) { picked ->
        state.lrcFolderPicked(picked, onDone = onBack)
    }
    var addingField by remember { mutableStateOf(false) }

    Scaffold(
        topBar = {
            DetailTopBar(stringResource(R.string.tags_title), onBack) {
                TextButton(onClick = { state.save(onDone = onBack) }, enabled = state.changed && !state.saving) {
                    Text(stringResource(R.string.save))
                }
            }
        },
    ) { innerPadding ->
        TagEditorContent(state, writeFile, onAddField = { addingField = true }, Modifier.padding(innerPadding))
    }

    if (state.asksForLrcFolder) {
        val leaveLrc = {
            state.skipLrc()
            onBack()
        }
        LrcFolderDialog(
            onChoose = { pickFolder.launch(container.sidecarLyrics.folderOf(track)) },
            onNever = {
                container.sidecarLyrics.mayAsk = false
                leaveLrc()
            },
            onSkip = leaveLrc,
        )
    }

    if (addingField) {
        val present = state.fields.orEmpty().map { it.first }.toSet()
        AddFieldDialog(
            keys = state.addableKeys.filter { it !in present },
            onDismiss = { addingField = false },
            onAdd = { key ->
                addingField = false
                state.setField(key, "")
            },
        )
    }
}

@Composable
private fun TagEditorContent(state: TagEditorState, writeFile: WriteTrackFile, onAddField: () -> Unit, modifier: Modifier) {
    Column(modifier.fillMaxSize()) {
        if (state.saving) LinearProgressIndicator(Modifier.fillMaxWidth())
        state.saveError?.let { message ->
            Text(
                text = message,
                color = MaterialTheme.colorScheme.error,
                modifier = Modifier.padding(horizontal = 16.dp, vertical = 8.dp),
            )
        }
        val loadError = state.loadError
        val fields = state.fields
        when {
            loadError != null -> Box(Modifier.fillMaxSize().padding(24.dp), contentAlignment = Alignment.Center) {
                CenteredText(loadError)
            }
            fields == null -> Box(Modifier.fillMaxSize(), contentAlignment = Alignment.Center) {
                CenteredText(stringResource(R.string.tags_loading))
            }
            else -> TagFieldList(state, fields, writeFile, onAddField)
        }
    }
}

@Composable
private fun TagFieldList(
    state: TagEditorState,
    fields: List<Pair<String, String>>,
    writeFile: WriteTrackFile,
    onAddField: () -> Unit,
) {
    val container = LocalAppContainer.current
    val context = LocalContext.current
    val scope = rememberCoroutineScope()
    val trackActions = LocalTrackActions.current
    val track = state.track
    val enabled = !state.saving
    LazyColumn(Modifier.fillMaxSize()) {
        item { FileHeader(state, onChangeCover = { trackActions.changeCover(track) }) }
        item {
            FindMissingInfoSection(
                fields = fields,
                enabled = enabled,
                onFill = { state.fields = it },
                onUseCover = { bytes ->
                    CoverWriter(container.tagEditor, context, scope, writeFile, trackActions.showMessage)
                        .change(track, onError = { state.saveError = it }) { container.tagEditor.prepareCoverBytes(bytes) }
                },
            )
        }
        items(fields, key = { it.first }) { (key, value) ->
            TagFieldRow(
                key = key,
                value = value,
                removable = key !in TagFileEditor.CORE_KEYS,
                enabled = enabled,
                onValueChange = { state.setField(key, it) },
                onRemove = { state.removeField(key) },
            )
        }
        item {
            TextButton(onClick = onAddField, enabled = enabled, modifier = Modifier.padding(8.dp)) {
                Text(stringResource(R.string.tags_add_field))
            }
        }
        // The analysis can fill the BPM and Key tags (when this format has them).
        val analysis = container.analysis.analysisFor(track)
        if (analysis != null && state.canFillFrom(analysis)) {
            item {
                TextButton(
                    onClick = { state.fillFrom(analysis) },
                    enabled = enabled,
                    modifier = Modifier.padding(horizontal = 8.dp),
                ) { Text(stringResource(R.string.tags_fill_from_analysis)) }
            }
        }
        val genre = container.genres.genreFor(track)?.takeIf { it.status == DetectedGenre.Status.OK }
        if (genre?.label != null) item { DetectedGenreItem(genre, state) }
    }
}

@Composable
private fun FileHeader(state: TagEditorState, onChangeCover: () -> Unit) {
    val track = state.track
    Row(Modifier.padding(16.dp), verticalAlignment = Alignment.CenterVertically) {
        CoverImage(track, decodeSize = 72.dp, modifier = Modifier.size(72.dp))
        Spacer(Modifier.width(16.dp))
        Column(Modifier.weight(1f)) {
            if (state.canRename) {
                OutlinedTextField(
                    value = state.fileBase,
                    onValueChange = { state.fileBase = it },
                    label = { Text(stringResource(R.string.tags_file_name)) },
                    suffix = { if (state.extension.isNotEmpty()) Text(".${state.extension}") },
                    singleLine = true,
                    enabled = !state.saving,
                )
            } else {
                Text(
                    text = track.fileName,
                    style = MaterialTheme.typography.bodyMedium,
                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                    maxLines = 3,
                    overflow = TextOverflow.Ellipsis,
                )
            }
            TextButton(onClick = onChangeCover, enabled = !state.saving) {
                Text(stringResource(R.string.cover_change))
            }
        }
    }
}

/** Genre detection can fill the GENRE tag: the subgenre if one stood out, else the broad genre. */
@Composable
private fun DetectedGenreItem(genre: DetectedGenre, state: TagEditorState) {
    Column(Modifier.padding(horizontal = 8.dp, vertical = 4.dp)) {
        Text(
            text = stringResource(R.string.genre_detected, genre.label!!),
            style = MaterialTheme.typography.bodyMedium,
            color = MaterialTheme.colorScheme.onSurfaceVariant,
            modifier = Modifier.padding(horizontal = 12.dp),
        )
        if (state.canHold("GENRE")) {
            TextButton(
                onClick = { state.setField("GENRE", genre.subgenre ?: genre.broad!!) },
                enabled = !state.saving,
            ) { Text(stringResource(R.string.tags_fill_genre)) }
        }
    }
}

@Composable
private fun LrcFolderDialog(onChoose: () -> Unit, onNever: () -> Unit, onSkip: () -> Unit) {
    AlertDialog(
        onDismissRequest = onSkip,
        title = { Text(stringResource(R.string.lrc_access_title)) },
        text = { Text(stringResource(R.string.lrc_access_text)) },
        confirmButton = {
            TextButton(onClick = onChoose) { Text(stringResource(R.string.lrc_access_choose)) }
        },
        dismissButton = {
            Row {
                TextButton(onClick = onNever) { Text(stringResource(R.string.lrc_access_never)) }
                TextButton(onClick = onSkip) { Text(stringResource(R.string.lrc_access_skip)) }
            }
        },
    )
}

@Composable
private fun TagFieldRow(
    key: String,
    value: String,
    removable: Boolean,
    enabled: Boolean,
    onValueChange: (String) -> Unit,
    onRemove: () -> Unit,
) {
    val removeButton: (@Composable () -> Unit)? = if (removable) {
        {
            IconButton(onClick = onRemove, enabled = enabled) {
                Icon(AppIcons.Close, contentDescription = stringResource(R.string.tags_remove_field))
            }
        }
    } else {
        null
    }
    OutlinedTextField(
        value = value,
        onValueChange = onValueChange,
        label = { Text(TagFileEditor.displayName(key)) },
        singleLine = key != "COMMENT" && key != "LYRICS",
        enabled = enabled,
        keyboardOptions = KeyboardOptions(
            keyboardType = if (TagFileEditor.isNumeric(key)) KeyboardType.Number else KeyboardType.Text,
        ),
        trailingIcon = removeButton,
        modifier = Modifier
            .fillMaxWidth()
            .padding(horizontal = 16.dp, vertical = 4.dp),
    )
}

/** Every other field this file's format supports, filterable -- there are over a hundred. */
@Composable
private fun AddFieldDialog(keys: List<String>, onDismiss: () -> Unit, onAdd: (String) -> Unit) {
    var filter by remember { mutableStateOf("") }
    val shown = remember(keys, filter) {
        keys.map { it to TagFileEditor.displayName(it) }
            .filter { (_, name) -> name.contains(filter.trim(), ignoreCase = true) }
            .sortedBy { it.second }
    }
    AlertDialog(
        onDismissRequest = onDismiss,
        title = { Text(stringResource(R.string.tags_add_field)) },
        text = {
            Column {
                OutlinedTextField(
                    value = filter,
                    onValueChange = { filter = it },
                    placeholder = { Text(stringResource(R.string.tags_add_field_filter)) },
                    singleLine = true,
                    modifier = Modifier.fillMaxWidth(),
                )
                LazyColumn(Modifier.heightIn(max = 360.dp)) {
                    items(shown, key = { it.first }) { (key, name) ->
                        Text(
                            text = name,
                            modifier = Modifier
                                .fillMaxWidth()
                                .clickable { onAdd(key) }
                                .padding(vertical = 12.dp),
                        )
                    }
                }
            }
        },
        confirmButton = {},
        dismissButton = {
            TextButton(onClick = onDismiss) { Text(stringResource(R.string.cancel)) }
        },
    )
}

/** A message for a failed tag/cover read or write. */
fun errorMessage(context: android.content.Context, error: Throwable): String = when (error) {
    is TagEditException -> when (error.kind) {
        TagEditException.Kind.UnsupportedFormat -> context.getString(R.string.tags_error_unsupported)
        TagEditException.Kind.InvalidValue -> context.getString(
            R.string.tags_error_not_a_number,
            TagFileEditor.displayName(error.field.orEmpty()),
        )
        TagEditException.Kind.WriteFailed -> context.getString(R.string.tags_error_write)
    }
    is WrongFolderPicked -> context.getString(R.string.tags_error_wrong_folder)
    is SecurityException -> context.getString(R.string.tags_error_permission)
    is IOException -> context.getString(R.string.tags_error_io)
    else -> context.getString(R.string.tags_error_write)
}
