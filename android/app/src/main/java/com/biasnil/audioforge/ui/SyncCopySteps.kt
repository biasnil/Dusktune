package com.biasnil.audioforge.ui

import android.text.format.Formatter
import androidx.activity.compose.BackHandler
import androidx.annotation.StringRes
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.LazyListScope
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.lazy.rememberLazyListState
import androidx.compose.foundation.selection.toggleable
import androidx.compose.material3.Checkbox
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.pluralStringResource
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.semantics.stateDescription
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import com.biasnil.audioforge.R
import com.biasnil.audioforge.sync.CopyControl
import com.biasnil.audioforge.sync.CopyProblem
import com.biasnil.audioforge.sync.CopyProgress
import com.biasnil.audioforge.sync.CopyState
import com.biasnil.audioforge.sync.SyncPlan
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

@Composable
private fun sizeText(bytes: Long): String = Formatter.formatFileSize(LocalContext.current, bytes)

/** What a Sync would copy, before anything is copied: the counts, and each song for who wants to choose. */
@Composable
internal fun PlanStep(plan: SyncPlan, copying: CopyControl, name: String, modifier: Modifier) {
    val container = LocalAppContainer.current
    val choices = container.syncPlanChoices
    val settings by container.store.settings.collectAsStateWithLifecycle()
    val ready by choices.view.collectAsStateWithLifecycle()
    val ticks by choices.ticks.collectAsStateWithLifecycle()
    var showHere by rememberSaveable { mutableStateOf(false) }
    var showThere by rememberSaveable { mutableStateOf(false) }
    var showCheck by rememberSaveable { mutableStateOf(false) }
    /** Songs "Don't ask again" was tapped for, until that's confirmed. */
    var dropping by remember { mutableStateOf<List<PlanRow>>(emptyList()) }
    var sent by remember(plan) { mutableStateOf(false) }
    val listState = rememberLazyListState()

    BackHandler(onBack = copying::stop)
    LaunchedEffect(plan) { choices.show(plan) }
    val view = ready
    val totals = rememberInBackground(view, ticks, plan, settings.syncLists) {
        view?.let { planTotals(it, ticks, plan.freeHere, plan.freeThere, settings.syncLists) } ?: PlanTotals(CountAndSize(), CountAndSize(), 0, 0, 0, CopyButton.Close)
    }
    if (view == null || totals == null) {
        Box(modifier.fillMaxSize(), contentAlignment = Alignment.Center) { CircularProgressIndicator() }
        return
    }

    fun copy() {
        if (sent) return
        if (totals.button == CopyButton.Close) return copying.stop()
        sent = true
        container.appScope.launch {
            val (here, there) = withContext(Dispatchers.Default) { tickedIds(view, choices.ticks.value) }
            // Gone meanwhile: the other device stopped, or this page was left.
            if (copying.state.value is CopyState.Ready) copying.copy(here, there)
        }
    }

    Column(modifier.fillMaxSize()) {
        LazyColumn(Modifier.weight(1f).fillMaxWidth(), state = listState) {
            item(key = "title") {
                Column(Modifier.padding(16.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
                    StepTitle(stringResource(if (view.isEmpty) R.string.sync_plan_nothing else R.string.sync_plan_title))
                    if (settings.syncLists) StepText(stringResource(R.string.sync_plan_lists))
                }
            }
            planGroup(view.toHere, "here", showHere, { showHere = !showHere }, ticks, choices, name, onDrop = { dropping = it }) {
                val all = remember(view) { countAndSize(view.toHere) }
                pluralStringResource(R.plurals.sync_to_here, all.songs, all.songs, sizeText(all.bytes))
            }
            planGroup(view.toThere, "there", showThere, { showThere = !showThere }, ticks, choices, name, onDrop = { dropping = it }) {
                val all = remember(view) { countAndSize(view.toThere) }
                pluralStringResource(R.plurals.sync_to_there, all.songs, all.songs, sizeText(all.bytes), name)
            }
            planGroup(view.check, "check", showCheck, { showCheck = !showCheck }, ticks, choices, name, onDrop = { dropping = it }) {
                pluralStringResource(R.plurals.sync_to_check, view.check.size, view.check.size)
            }
            if (totals.unticked > 0) item(key = "never") {
                TextButton(
                    onClick = { dropping = (view.toHere + view.toThere).filter { !isTicked(it, ticks) } },
                    modifier = Modifier.padding(horizontal = 8.dp),
                ) { Text(pluralStringResource(R.plurals.sync_never_unticked, totals.unticked, totals.unticked)) }
            }
            if (plan.unsupportedHere > 0) item(key = "unsupportedHere") {
                SettingsNote(pluralStringResource(R.plurals.sync_unsupported_here, plan.unsupportedHere, plan.unsupportedHere))
            }
            if (plan.unsupportedThere > 0) item(key = "unsupportedThere") {
                SettingsNote(pluralStringResource(R.plurals.sync_unsupported_there, plan.unsupportedThere, plan.unsupportedThere, name))
            }
        }
        // Always on screen, with the reason beside it when it can't be tapped.
        Surface(color = MaterialTheme.colorScheme.surfaceContainer) {
            Column(Modifier.padding(horizontal = 16.dp, vertical = 12.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
                if (totals.shortHere > 0) ErrorText(stringResource(R.string.sync_space_here, sizeText(totals.shortHere)))
                if (totals.shortThere > 0) ErrorText(stringResource(R.string.sync_space_there, name, sizeText(totals.shortThere)))
                val count = totals.here.songs + totals.there.songs
                MainButton(
                    text = when (totals.button) {
                        CopyButton.CopyAllMissing -> stringResource(R.string.sync_copy_all)
                        CopyButton.CopySome -> pluralStringResource(R.plurals.sync_copy_count, count, count)
                        CopyButton.Continue -> stringResource(R.string.sync_continue)
                        CopyButton.Close -> stringResource(R.string.done)
                    },
                    onClick = ::copy,
                    enabled = totals.canCopy && !sent,
                )
                TextButton(onClick = copying::stop) { Text(stringResource(R.string.cancel)) }
            }
        }
    }

    if (dropping.isNotEmpty()) {
        ConfirmDialog(
            title = pluralStringResource(R.plurals.sync_never_title, dropping.size, dropping.size),
            text = stringResource(R.string.sync_never_text),
            action = stringResource(R.string.sync_never),
            onConfirm = {
                val rows = dropping
                choices.dropped(rows)
                copying.neverCopy(rows.mapTo(HashSet()) { it.song.e })
            },
            onClose = { dropping = emptyList() },
        )
    }
}

@Composable
private fun ErrorText(text: String) {
    Text(text, style = MaterialTheme.typography.bodyMedium, color = MaterialTheme.colorScheme.error)
}

/** One group of the plan: its count, and when it's open its songs. */
private fun LazyListScope.planGroup(
    rows: List<PlanRow>,
    key: String,
    open: Boolean,
    onToggle: () -> Unit,
    ticks: Map<String, Boolean>,
    choices: SyncPlanChoices,
    name: String,
    onDrop: (List<PlanRow>) -> Unit,
    title: @Composable () -> String,
) {
    if (rows.isEmpty()) return
    item(key = "group:$key") {
        val state = stringResource(if (open) R.string.sync_songs_open else R.string.sync_songs_closed)
        Column(
            Modifier
                .fillMaxWidth()
                .clickable(role = Role.Button, onClick = onToggle)
                .semantics { stateDescription = state }
                .heightIn(min = 64.dp)
                .padding(horizontal = 16.dp, vertical = 10.dp),
            verticalArrangement = Arrangement.Center,
        ) {
            Text(title(), style = MaterialTheme.typography.titleMedium, modifier = Modifier.semantics { heading() })
            Text(
                stringResource(if (open) R.string.sync_hide_songs else R.string.sync_choose_songs),
                style = MaterialTheme.typography.bodyMedium,
                color = MaterialTheme.colorScheme.primary,
            )
        }
        if (key == "check") SettingsNote(stringResource(R.string.sync_check_note))
    }
    if (open) {
        item(key = "ticks:$key") {
            FlowRow(Modifier.padding(horizontal = 8.dp)) {
                TextButton(onClick = { choices.setTicked(rows, true) }) { Text(stringResource(R.string.select_all)) }
                TextButton(onClick = { choices.setTicked(rows, false) }) { Text(stringResource(R.string.select_none)) }
            }
        }
        items(rows, key = { it.key }, contentType = { "song" }) { row ->
            PlanSongRow(row, isTicked(row, ticks), name, onTick = { choices.setTicked(listOf(row), it) }, onDrop = { onDrop(listOf(row)) })
        }
    }
    item(key = "end:$key") { HorizontalDivider(thickness = 0.5.dp, color = MaterialTheme.colorScheme.outlineVariant) }
}

@Composable
private fun PlanSongRow(row: PlanRow, ticked: Boolean, name: String, onTick: (Boolean) -> Unit, onDrop: () -> Unit) {
    val details = listOfNotNull(
        // "To check" has both directions in one list.
        if (!row.check) null else if (row.toHere) stringResource(R.string.sync_to_this_phone) else stringResource(R.string.sync_to_device, name),
        row.song.artist.ifEmpty { stringResource(R.string.unknown_artist) },
        if (row.song.sizeBytes > 0) sizeText(row.song.sizeBytes) else null,
    ).joinToString(" · ")
    Column {
        Row(
            Modifier
                .fillMaxWidth()
                .toggleable(value = ticked, role = Role.Checkbox, onValueChange = onTick)
                .heightIn(min = 56.dp)
                .padding(start = 4.dp, end = 16.dp),
            verticalAlignment = Alignment.CenterVertically,
        ) {
            Checkbox(checked = ticked, onCheckedChange = null, modifier = Modifier.padding(12.dp))
            Column(Modifier.weight(1f)) {
                Text(row.song.title, style = MaterialTheme.typography.bodyLarge, maxLines = 2, overflow = TextOverflow.Ellipsis)
                Text(
                    details,
                    style = MaterialTheme.typography.bodyMedium,
                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                    maxLines = 2,
                    overflow = TextOverflow.Ellipsis,
                )
            }
        }
        if (!ticked) TextButton(onClick = onDrop, modifier = Modifier.padding(start = 40.dp)) { Text(stringResource(R.string.sync_never)) }
    }
}

@Composable
internal fun CopyingStep(state: CopyState.Copying, name: String, onStop: () -> Unit, modifier: Modifier) {
    // Started on the other device, whose user still looks at what is missing.
    val planning = state.byOther && !state.waiting && state.here.total == 0 && state.there.total == 0
    StepColumn(modifier) {
        StepTitle(stringResource(if (state.waiting) R.string.sync_waiting else if (planning) R.string.sync_reading else R.string.sync_copying))
        if (state.waiting) StepText(stringResource(R.string.sync_waiting_text))
        if (state.byOther) StepText(stringResource(R.string.sync_started_by, name))
        if (!planning) {
            Direction(stringResource(R.string.sync_to_this_phone), state.here)
            Direction(stringResource(R.string.sync_to_device, name), state.there)
        }
        OtherButton(stringResource(R.string.analysis_stop), onStop)
        StepText(stringResource(R.string.sync_copying_note))
    }
}

@Composable
private fun Direction(title: String, progress: CopyProgress) {
    Column(Modifier.fillMaxWidth().padding(vertical = 8.dp), verticalArrangement = Arrangement.spacedBy(6.dp)) {
        Text(title, style = MaterialTheme.typography.titleMedium, modifier = Modifier.semantics { heading() })
        if (progress.total <= 0) {
            StepText(stringResource(R.string.sync_copy_nothing))
            return@Column
        }
        LinearProgressIndicator(progress = { copyFraction(progress) }, modifier = Modifier.fillMaxWidth())
        Text(
            stringResource(
                R.string.sync_copy_progress, progress.done, progress.total,
                sizeText(progress.bytes.coerceAtLeast(0)), sizeText(progress.totalBytes.coerceAtLeast(0)),
            ),
            style = MaterialTheme.typography.bodyLarge,
        )
        val title = remember(progress.title) { plainText(progress.title) }
        if (title.isNotEmpty()) Text(
            title,
            style = MaterialTheme.typography.bodyMedium,
            color = MaterialTheme.colorScheme.onSurfaceVariant,
            maxLines = 1,
            overflow = TextOverflow.Ellipsis,
        )
        if (progress.failed > 0) ErrorText(pluralStringResource(R.plurals.sync_copy_failed, progress.failed, progress.failed))
    }
}

@Composable
internal fun ResultStep(done: CopyState.Done, name: String, onDone: () -> Unit, modifier: Modifier) {
    BackHandler(onBack = onDone)
    val missing = remember(done) { done.missingFromPlaylists.entries.filter { it.value > 0 }.map { plainText(it.key) to it.value } }
    LazyColumn(modifier.fillMaxSize().padding(horizontal = 16.dp), verticalArrangement = Arrangement.spacedBy(12.dp)) {
        item {
            Column(Modifier.padding(top = 16.dp), verticalArrangement = Arrangement.spacedBy(12.dp)) {
                StepTitle(stringResource(if (done.stopped) R.string.sync_stopped else R.string.sync_done))
                if (done.here > 0) StepText(pluralStringResource(R.plurals.sync_done_here, done.here, done.here))
                if (done.there > 0) StepText(pluralStringResource(R.plurals.sync_done_there, done.there, done.there, name))
                if (done.here <= 0 && done.there <= 0) StepText(stringResource(R.string.sync_done_nothing))
                if (done.failed > 0) {
                    ErrorText(pluralStringResource(R.plurals.sync_copy_failed, done.failed, done.failed))
                    StepText(stringResource(R.string.sync_done_failed_text))
                }
            }
        }
        items(missing) { (playlist, count) ->
            StepText(pluralStringResource(R.plurals.sync_playlist_missing, count, count, playlist))
        }
        item { MainButton(stringResource(R.string.done), onDone, Modifier.padding(bottom = 16.dp)) }
    }
}

@StringRes
internal fun copyProblemText(problem: CopyProblem): Int = when (problem) {
    CopyProblem.NotConnected -> R.string.sync_fail_not_connected
    CopyProblem.Busy -> R.string.sync_fail_busy
    CopyProblem.OpenAppOnPhone -> R.string.sync_fail_open_app
    CopyProblem.FolderHere -> R.string.sync_fail_folder
    CopyProblem.NoSpaceHere -> R.string.sync_fail_space_here
    CopyProblem.NoSpaceThere -> R.string.sync_fail_space_there
    CopyProblem.Failed -> R.string.sync_fail_other
}

@Composable
internal fun CopyFailedStep(problem: CopyProblem, name: String, onRetry: () -> Unit, onClose: () -> Unit, modifier: Modifier) {
    BackHandler(onBack = onClose)
    StepColumn(modifier) {
        StepTitle(stringResource(R.string.sync_fail), error = true)
        StepText(stringResource(copyProblemText(problem), name))
        MainButton(stringResource(R.string.sync_try_again), onRetry)
        TextButton(onClick = onClose) { Text(stringResource(R.string.close)) }
    }
}
