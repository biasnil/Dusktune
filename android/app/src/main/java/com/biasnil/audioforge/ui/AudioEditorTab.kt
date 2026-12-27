package com.biasnil.audioforge.ui

import androidx.compose.animation.AnimatedVisibility
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Button
import androidx.compose.material3.FilledIconButton
import androidx.compose.material3.FilledTonalButton
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.Slider
import androidx.compose.material3.SnackbarHost
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import com.biasnil.audioforge.R
import com.biasnil.audioforge.data.Track
import com.biasnil.audioforge.data.formatTime
import com.biasnil.audioforge.edit.AudioEdit
import com.biasnil.audioforge.edit.EditSaver
import com.biasnil.audioforge.edit.PcmSource
import java.io.File

/**
 * The song editor's Audio tab: a big waveform to work on directly, the
 * common tools below it, the rest under More tools. Nothing touches the
 * song until Save. For a [ringtone], setting it takes Save's place.
 */
@Composable
internal fun AudioTab(track: Track, source: PcmSource, workDir: File, ringtone: Boolean) {
    val library = LocalAppContainer.current.library
    val context = LocalContext.current
    val scope = rememberCoroutineScope()
    val editor = rememberAudioEditorState(source, ringtone, scope)
    val output = remember(track, editor) { AudioEditorOutput(context, library, scope, track, editor, workDir) }
    val writeFile = rememberTrackFileWriter()
    var askSave by remember { mutableStateOf(false) }
    var chooseUse by remember { mutableStateOf(false) }

    Column(Modifier.fillMaxSize()) {
        WaveOverview(
            source = source,
            edit = editor.edit,
            view = editor.view,
            playhead = editor.position,
            onJump = editor::centerOn,
            modifier = Modifier.fillMaxWidth().height(40.dp).padding(horizontal = 16.dp, vertical = 4.dp),
        )
        Box(Modifier.weight(1f).fillMaxWidth().padding(horizontal = 16.dp)) {
            EditorWaveform(editor, Modifier.fillMaxSize())
            SnackbarHost(editor.snackbar, Modifier.align(Alignment.TopCenter))
        }
        PositionRow(editor)
        SelectionInfo(editor)
        SelectionButtons(editor)
        Surface(color = MaterialTheme.colorScheme.surfaceContainer, modifier = Modifier.fillMaxWidth()) {
            EditorTools(editor, ringtone, saving = output.progress, onSave = { askSave = true }, onSetRingtone = { chooseUse = true })
        }
    }

    RingtoneDialogs(
        choosing = chooseUse,
        onDismiss = { chooseUse = false },
        onUse = output::setSound,
        onFailed = { output.message = context.getString(R.string.ringtone_failed) },
    )
    if (askSave) {
        SaveEditDialog(canReplace = EditSaver.canReplace(track), onDismiss = { askSave = false }) { replace ->
            askSave = false
            output.save(replace, writeFile)
        }
    }
    output.message?.let { text -> EditorMessageDialog(text, onDismiss = { output.message = null }) }
}

@Composable
private fun PositionRow(editor: AudioEditorState) {
    Row(Modifier.fillMaxWidth().padding(horizontal = 8.dp), verticalAlignment = Alignment.CenterVertically) {
        Text(
            editor.timeOf(editor.position) + " / " + formatTime(editor.source.framesToMs(editor.edit.length)),
            style = MaterialTheme.typography.labelLarge,
            modifier = Modifier.padding(start = 8.dp).weight(1f),
        )
        IconButton(onClick = editor::zoomOut, enabled = editor.canZoomOut) {
            Icon(AppIcons.ZoomOut, contentDescription = stringResource(R.string.editor_zoom_out))
        }
        IconButton(onClick = editor::zoomIn, enabled = editor.canZoomIn) {
            Icon(AppIcons.ZoomIn, contentDescription = stringResource(R.string.editor_zoom_in))
        }
    }
}

@Composable
private fun SelectionInfo(editor: AudioEditorState) {
    val picked = editor.selection
    val gap = editor.pickedGap
    Row(
        Modifier.fillMaxWidth().padding(horizontal = 16.dp).height(40.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        when {
            gap != null -> {
                Text(
                    stringResource(R.string.editor_gap, editor.durationOf(gap.source.length)),
                    style = MaterialTheme.typography.bodyMedium,
                    modifier = Modifier.weight(1f),
                )
                FilledTonalButton(onClick = { editor.restore(gap) }) { Text(stringResource(R.string.editor_restore)) }
            }
            picked != null -> Text(
                selectionText(editor, picked),
                style = MaterialTheme.typography.bodyMedium,
                color = MaterialTheme.colorScheme.primary,
                modifier = Modifier.weight(1f),
            )
            else -> Text(
                stringResource(R.string.editor_gesture_hint),
                style = MaterialTheme.typography.bodySmall,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
                maxLines = 2,
                modifier = Modifier.weight(1f),
            )
        }
    }
}

/** Selecting without dragging: from the playhead. */
@Composable
private fun SelectionButtons(editor: AudioEditorState) {
    Row(Modifier.fillMaxWidth().padding(horizontal = 8.dp), horizontalArrangement = Arrangement.spacedBy(4.dp)) {
        TextButton(onClick = editor::selectFromPlayhead) { Text(stringResource(R.string.editor_set_start)) }
        TextButton(onClick = editor::selectToPlayhead) { Text(stringResource(R.string.editor_set_end)) }
        if (editor.selection != null) {
            TextButton(onClick = editor::zoomToSelection) { Text(stringResource(R.string.editor_zoom_selection)) }
        }
    }
}

@Composable
private fun EditorTools(editor: AudioEditorState, ringtone: Boolean, saving: Float?, onSave: () -> Unit, onSetRingtone: () -> Unit) {
    var moreTools by rememberSaveable { mutableStateOf(false) }
    Column(Modifier.padding(horizontal = 8.dp, vertical = 8.dp)) {
        MainTools(editor, moreTools, onToggleMore = { moreTools = !moreTools })
        AnimatedVisibility(moreTools) {
            Column(Modifier.padding(horizontal = 8.dp, vertical = 4.dp)) {
                VolumeControl(editor)
                Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    OutlinedButton(onClick = editor::normalize) { Text(stringResource(R.string.editor_normalize)) }
                    OutlinedButton(onClick = editor::restoreAll, enabled = editor.edit.changed) { Text(stringResource(R.string.editor_restore_all)) }
                }
                if (!ringtone) {
                    OutlinedButton(onClick = onSetRingtone, enabled = saving == null) { Text(stringResource(R.string.ringtone_set)) }
                }
            }
        }
        Row(Modifier.fillMaxWidth().padding(top = 8.dp), verticalAlignment = Alignment.CenterVertically) {
            Text(
                stringResource(if (ringtone) R.string.ringtone_hint else R.string.editor_original_safe),
                style = MaterialTheme.typography.bodySmall,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
                modifier = Modifier.weight(1f).padding(horizontal = 8.dp),
            )
            if (ringtone) Button(onClick = onSetRingtone, enabled = saving == null) { Text(stringResource(R.string.ringtone_set)) }
            else Button(onClick = onSave, enabled = editor.edit.changed && saving == null) { Text(stringResource(R.string.editor_save)) }
        }
        if (saving != null) {
            LinearProgressIndicator(progress = { saving }, modifier = Modifier.fillMaxWidth().padding(top = 6.dp))
        }
    }
}

@Composable
private fun MainTools(editor: AudioEditorState, moreTools: Boolean, onToggleMore: () -> Unit) {
    Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceEvenly, verticalAlignment = Alignment.CenterVertically) {
        ToolButton(
            icon = if (editor.playing) AppIcons.Pause else AppIcons.Play,
            label = stringResource(if (editor.playing) R.string.editor_stop else R.string.editor_play),
            primary = true,
            onClick = editor::togglePlay,
        )
        ToolButton(AppIcons.Cut, stringResource(R.string.editor_cut), enabled = editor.canCut, onClick = editor::cut)
        ToolButton(AppIcons.Trim, stringResource(R.string.editor_trim), enabled = editor.canCut, onClick = editor::trim)
        ToolButton(AppIcons.Undo, stringResource(R.string.editor_undo), enabled = editor.canUndo, onClick = editor::undo)
        ToolButton(AppIcons.Redo, stringResource(R.string.editor_redo), enabled = editor.canRedo, onClick = editor::redo)
        ToolButton(AppIcons.Tune, stringResource(R.string.editor_more), selected = moreTools, onClick = onToggleMore)
    }
}

@Composable
private fun VolumeControl(editor: AudioEditorState) {
    val gainDb = editor.edit.gainDb
    Row(verticalAlignment = Alignment.CenterVertically) {
        Text(stringResource(R.string.editor_volume), style = MaterialTheme.typography.titleSmall)
        InfoButton(stringResource(R.string.editor_volume_explanation), title = stringResource(R.string.editor_volume))
        Spacer(Modifier.weight(1f))
        Text(formatGain(gainDb), style = MaterialTheme.typography.labelLarge)
    }
    Slider(
        value = gainDb,
        onValueChange = editor::dragVolume,
        onValueChangeFinished = editor::endVolumeDrag,
        valueRange = -AudioEdit.MAX_GAIN_DB..AudioEdit.MAX_GAIN_DB,
    )
}

/** An icon with its name under it, so every tool says what it does. */
@Composable
private fun ToolButton(
    icon: ImageVector,
    label: String,
    enabled: Boolean = true,
    primary: Boolean = false,
    selected: Boolean = false,
    onClick: () -> Unit,
) {
    Column(horizontalAlignment = Alignment.CenterHorizontally, modifier = Modifier.width(60.dp)) {
        if (primary) {
            FilledIconButton(onClick = onClick, enabled = enabled, modifier = Modifier.size(48.dp)) {
                Icon(icon, contentDescription = label)
            }
        } else {
            IconButton(
                onClick = onClick,
                enabled = enabled,
                modifier = Modifier
                    .size(48.dp)
                    .clip(RoundedCornerShape(12.dp))
                    .background(if (selected) MaterialTheme.colorScheme.secondaryContainer else MaterialTheme.colorScheme.surfaceContainer),
            ) {
                Icon(icon, contentDescription = label)
            }
        }
        Text(
            label,
            style = MaterialTheme.typography.labelSmall,
            textAlign = TextAlign.Center,
            maxLines = 1,
            color = if (enabled) MaterialTheme.colorScheme.onSurface else MaterialTheme.colorScheme.onSurface.copy(alpha = 0.38f),
        )
    }
}
