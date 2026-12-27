package com.biasnil.audioforge.ui

import android.app.Activity
import android.net.Uri
import android.provider.MediaStore
import android.util.Log
import androidx.activity.compose.ManagedActivityResultLauncher
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.ActivityResult
import androidx.activity.result.IntentSenderRequest
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.selection.toggleable
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.Button
import androidx.compose.material3.Checkbox
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Scaffold
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.pluralStringResource
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import com.biasnil.audioforge.R
import com.biasnil.audioforge.tags.CleanUpResult
import com.biasnil.audioforge.tags.NameCleanUp
import com.biasnil.audioforge.tags.NameFix
import com.biasnil.audioforge.tags.nameFixes

/**
 * Settings -> Library -> Clean up song names: songs whose name looks like a video title,
 * with what it would become. Fix writes the title and artist tags into the files, and goes
 * on if the page is left ([NameCleanUp]). Nothing is looked up online; the phrases are Download from link's.
 */
@Composable
fun CleanUpNamesPage(onBack: () -> Unit) {
    val container = LocalAppContainer.current
    val tracks by container.library.tracks.collectAsStateWithLifecycle()
    val settings by container.store.settings.collectAsStateWithLifecycle()
    val fixes = rememberInBackground(tracks, settings.titleRules) { nameFixes(tracks, settings.titleRules) }
    val cleanUp = container.nameCleanUp
    val ticks by cleanUp.ticks.collectAsStateWithLifecycle()
    val edits by cleanUp.edits.collectAsStateWithLifecycle()
    val progress by cleanUp.progress.collectAsStateWithLifecycle()
    val stopping by cleanUp.stopping.collectAsStateWithLifecycle()
    val result by cleanUp.result.collectAsStateWithLifecycle()
    var editing by remember { mutableStateOf<NameFix?>(null) }
    val askAndRun = rememberAskAndRun(cleanUp)

    Scaffold(topBar = { DetailTopBar(stringResource(R.string.cleanup_title), onBack) }) { innerPadding ->
        LazyColumn(Modifier.padding(innerPadding).fillMaxSize()) {
            item(key = "note") { SettingsNote(stringResource(R.string.cleanup_note), Modifier.padding(bottom = 8.dp)) }
            item(key = "status") {
                Column(Modifier.padding(horizontal = 16.dp)) {
                    progress?.let { (done, total) -> CleanUpProgress(done, total, stopping, onStop = cleanUp::stop) }
                    result?.let { CleanUpResultText(it) }
                }
            }
            when {
                fixes == null -> item(key = "loading") {
                    Box(Modifier.fillMaxWidth().padding(32.dp), contentAlignment = Alignment.Center) { CircularProgressIndicator() }
                }
                fixes.isEmpty() -> item(key = "none") {
                    CenteredText(stringResource(R.string.cleanup_none), Modifier.fillMaxWidth().padding(32.dp))
                }
                else -> {
                    val chosen = fixes.filter { NameCleanUp.isTicked(it, ticks) }
                    item(key = "actions") {
                        CleanUpActions(
                            total = fixes.size,
                            chosen = chosen.size,
                            running = progress != null,
                            onFix = {
                                cleanUp.prepare(chosen.map { NameCleanUp.withEdits(it, edits) }, container.library::hasFolderWriteAccess)
                                askAndRun()
                            },
                            onTickAll = { ticked -> cleanUp.setTicked(fixes.map { it.track.uri }, ticked) },
                        )
                    }
                    items(fixes, key = { it.track.uri }) { fix ->
                        val shown = NameCleanUp.withEdits(fix, edits)
                        NameFixRow(
                            fix = fix,
                            shown = shown,
                            ticked = NameCleanUp.isTicked(fix, ticks),
                            needsCheck = fix.check && fix.track.uri !in edits,
                            enabled = progress == null,
                            onTick = { on -> cleanUp.setTicked(listOf(fix.track.uri), on) },
                            onEdit = { editing = shown },
                        )
                        HorizontalDivider(Modifier.padding(start = 56.dp), thickness = 0.5.dp, color = MaterialTheme.colorScheme.outlineVariant)
                    }
                }
            }
            item(key = "end") { Spacer(Modifier.size(24.dp)) }
        }
    }

    editing?.let { fix ->
        EditNamesDialog(
            fix = fix,
            onSave = { title, artist ->
                cleanUp.edit(fix.track.uri, title, artist)
                editing = null
            },
            onDismiss = { editing = null },
        )
    }
}

/**
 * Asks Android about each group of phone-library songs, up to 500 at a time, then runs
 * the clean-up. Added folders need their own write access.
 */
@Composable
private fun rememberAskAndRun(cleanUp: NameCleanUp): () -> Unit {
    val context = LocalContext.current
    lateinit var writeRequest: ManagedActivityResultLauncher<IntentSenderRequest, ActivityResult>
    fun askNext() {
        val group = cleanUp.nextToAsk ?: return cleanUp.run()
        try {
            val request = MediaStore.createWriteRequest(context.contentResolver, group.map { Uri.parse(it.track.uri) })
            writeRequest.launch(IntentSenderRequest.Builder(request.intentSender).build())
        } catch (e: Exception) {
            Log.w("CleanUpNames", "Couldn't ask to change ${group.size} songs", e)
            cleanUp.couldNotAsk()
            cleanUp.run()
        }
    }
    writeRequest = rememberLauncherForActivityResult(ActivityResultContracts.StartIntentSenderForResult()) { answer ->
        if (answer.resultCode == Activity.RESULT_OK) cleanUp.allowed() else cleanUp.declined()
        askNext()
    }
    return { askNext() }
}

@Composable
private fun CleanUpProgress(done: Int, total: Int, stopping: Boolean, onStop: () -> Unit) {
    Text(stringResource(R.string.cleanup_progress, done, total), style = MaterialTheme.typography.bodyMedium)
    LinearProgressIndicator(
        progress = { done.toFloat() / total.coerceAtLeast(1) },
        modifier = Modifier.fillMaxWidth().padding(vertical = 8.dp),
    )
    TextButton(onClick = onStop, enabled = !stopping) { Text(stringResource(R.string.analysis_stop)) }
}

@Composable
private fun CleanUpResultText(result: CleanUpResult) {
    val lines = buildList {
        when {
            result.askFailed && result.fixed + result.failed == 0 -> Unit
            result.cancelled -> add(stringResource(R.string.cleanup_cancelled))
            result.failed == 0 -> add(pluralStringResource(R.plurals.cleanup_done, result.fixed, result.fixed))
            else -> add(stringResource(R.string.cleanup_some_failed, result.fixed, result.failed))
        }
        if (result.askFailed) add(stringResource(R.string.cleanup_ask_failed))
        if (result.readOnly > 0) add(pluralStringResource(R.plurals.cleanup_read_only, result.readOnly, result.readOnly))
    }
    Text(
        lines.joinToString("\n"),
        style = MaterialTheme.typography.bodyMedium,
        color = if (result.failed > 0 || result.askFailed) MaterialTheme.colorScheme.error else MaterialTheme.colorScheme.onSurface,
        modifier = Modifier.padding(vertical = 8.dp),
    )
}

@Composable
private fun CleanUpActions(total: Int, chosen: Int, running: Boolean, onFix: () -> Unit, onTickAll: (Boolean) -> Unit) {
    Column(Modifier.padding(horizontal = 16.dp)) {
        Text(pluralStringResource(R.plurals.cleanup_count, total, total), style = MaterialTheme.typography.titleMedium)
        Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            Button(onClick = onFix, enabled = chosen > 0 && !running) {
                Text(pluralStringResource(R.plurals.cleanup_fix, chosen, chosen))
            }
            TextButton(onClick = { onTickAll(true) }, enabled = chosen < total) { Text(stringResource(R.string.select_all)) }
            TextButton(onClick = { onTickAll(false) }, enabled = chosen > 0) { Text(stringResource(R.string.select_none)) }
        }
    }
}

@Composable
private fun NameFixRow(
    fix: NameFix,
    shown: NameFix,
    ticked: Boolean,
    needsCheck: Boolean,
    enabled: Boolean,
    onTick: (Boolean) -> Unit,
    onEdit: () -> Unit,
) {
    Row(
        Modifier
            .fillMaxWidth()
            .heightIn(min = 64.dp)
            .toggleable(value = ticked, enabled = enabled, role = Role.Checkbox, onValueChange = onTick)
            .padding(start = 4.dp, end = 8.dp, top = 6.dp, bottom = 6.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        Checkbox(checked = ticked, onCheckedChange = null, modifier = Modifier.padding(12.dp))
        Column(Modifier.weight(1f)) {
            if (needsCheck) {
                Text(
                    stringResource(R.string.cleanup_check),
                    style = MaterialTheme.typography.labelMedium,
                    color = MaterialTheme.colorScheme.primary,
                )
            }
            Text(shown.title, style = MaterialTheme.typography.bodyLarge, fontWeight = FontWeight.Medium, maxLines = 2, overflow = TextOverflow.Ellipsis)
            Text(shown.artist, style = MaterialTheme.typography.bodyMedium, maxLines = 1, overflow = TextOverflow.Ellipsis)
            Text(
                stringResource(R.string.cleanup_was, fix.track.title, fix.track.artist),
                style = MaterialTheme.typography.bodySmall,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
                maxLines = 2,
                overflow = TextOverflow.Ellipsis,
            )
        }
        TextButton(onClick = onEdit, enabled = enabled) { Text(stringResource(R.string.cleanup_edit)) }
    }
}

@Composable
private fun EditNamesDialog(fix: NameFix, onSave: (title: String, artist: String) -> Unit, onDismiss: () -> Unit) {
    var title by remember(fix.track.uri) { mutableStateOf(fix.title) }
    var artist by remember(fix.track.uri) { mutableStateOf(fix.artist) }
    AlertDialog(
        onDismissRequest = onDismiss,
        title = { Text(stringResource(R.string.cleanup_edit)) },
        text = {
            Column {
                OutlinedTextField(title, { title = it }, label = { Text(stringResource(R.string.cleanup_field_title)) }, singleLine = true, modifier = Modifier.fillMaxWidth())
                TextButton(onClick = { val a = artist; artist = title; title = a }, modifier = Modifier.align(Alignment.CenterHorizontally)) {
                    Text(stringResource(R.string.cleanup_swap))
                }
                OutlinedTextField(artist, { artist = it }, label = { Text(stringResource(R.string.cleanup_field_artist)) }, singleLine = true, modifier = Modifier.fillMaxWidth())
            }
        },
        confirmButton = {
            TextButton(onClick = { onSave(title.trim(), artist.trim()) }, enabled = title.isNotBlank()) { Text(stringResource(R.string.save)) }
        },
        dismissButton = { TextButton(onClick = onDismiss) { Text(stringResource(R.string.cancel)) } },
    )
}
