package com.biasnil.audioforge.ui

import androidx.activity.compose.BackHandler
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.LazyListScope
import androidx.compose.foundation.lazy.itemsIndexed
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Scaffold
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.MutableState
import androidx.compose.runtime.Stable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.produceState
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.pluralStringResource
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import com.biasnil.audioforge.R
import com.biasnil.audioforge.data.DuplicateGroup
import com.biasnil.audioforge.data.DuplicateResult
import com.biasnil.audioforge.data.Track
import com.biasnil.audioforge.data.findDuplicates
import com.biasnil.audioforge.data.pairsAmong
import com.biasnil.audioforge.data.pairsForSelection
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import java.util.Locale

@Stable
private class CopySelection(active: MutableState<Boolean>, uris: MutableState<Set<String>>) {
    var active by active
        private set
    var uris by uris
        private set

    fun start() {
        active = true
    }

    fun end() {
        active = false
        uris = emptySet()
    }

    fun toggle(uri: String) {
        uris = if (uri in uris) uris - uri else uris + uri
    }
}

@Composable
private fun rememberCopySelection(): CopySelection {
    val active = rememberSaveable { mutableStateOf(false) }
    val uris = rememberSaveable { mutableStateOf(emptySet<String>()) }
    return remember { CopySelection(active, uris) }
}

/**
 * Settings -> Find Duplicates: copies of the same song, "Same song" (same title and
 * artist) first, then "Similar names". Copies can be deleted or marked "Not duplicates",
 * which stops them showing up. Nothing is ever deleted automatically.
 */
@Composable
fun DuplicatesPage(onBack: () -> Unit) {
    val container = LocalAppContainer.current
    val context = LocalContext.current
    val library by container.library.tracks.collectAsStateWithLifecycle()
    val dismissed by container.duplicateDismissals.pairs.collectAsStateWithLifecycle()
    val playback by container.playback.state.collectAsStateWithLifecycle()
    val trackActions = LocalTrackActions.current
    val result by produceState<DuplicateResult?>(null, library, dismissed) {
        value = withContext(Dispatchers.Default) { findDuplicates(library, dismissed) }
    }
    val title = stringResource(R.string.duplicates)

    val selection = rememberCopySelection()
    var showDismissed by rememberSaveable { mutableStateOf(false) }
    BackHandler(enabled = selection.active, onBack = selection::end)

    /** Dismisses the pairs, with Undo. */
    val dismiss: (Set<String>) -> Unit = { pairs ->
        if (pairs.isNotEmpty()) {
            val before = container.duplicateDismissals.pairs.value
            container.duplicateDismissals.dismiss(pairs)
            trackActions.showUndoable(context.getString(R.string.duplicates_dismissed_message)) {
                container.duplicateDismissals.set(before)
            }
        }
    }
    val play: (DuplicateGroup, Int) -> Unit = { group, index -> container.playback.playQueue(group.tracks, index, from = title) }

    Scaffold(
        topBar = { DuplicatesTopBar(title, selection, canSelect = result?.groups?.isNotEmpty() == true, onBack) },
        bottomBar = {
            if (selection.active) SelectionBar(selection, result?.groups.orEmpty(), onDismiss = dismiss, onDelete = trackActions.delete)
        },
    ) { innerPadding ->
        val found = result
        if (found == null) {
            Box(Modifier.padding(innerPadding).fillMaxSize(), contentAlignment = Alignment.Center) {
                CircularProgressIndicator()
            }
            return@Scaffold
        }
        val (similar, same) = found.groups.partition { it.similar }
        LazyColumn(Modifier.padding(innerPadding).fillMaxSize()) {
            if (found.groups.isEmpty()) item(key = "none") { NoDuplicates(found.dismissed.size) }
            val isPlaying = { track: Track -> track.uri == playback.current?.uri }
            if (same.isNotEmpty()) {
                item(key = "same") { SectionHeader(stringResource(R.string.duplicates_same_song, same.size)) }
                foundGroups("same", same, selection, isPlaying, play, dismiss)
            }
            if (similar.isNotEmpty()) {
                item(key = "similar") { SectionHeader(stringResource(R.string.duplicates_similar_names, similar.size)) }
                foundGroups("similar", similar, selection, isPlaying, play, dismiss)
            }
            if (found.dismissed.isNotEmpty()) {
                item(key = "dismissed") {
                    ShowDismissedButton(showDismissed, found.dismissed.size, onClick = { showDismissed = !showDismissed })
                }
                if (showDismissed) dismissedGroups(found.dismissed, play, onRestore = container.duplicateDismissals::restore)
            }
            item(key = "end") { Box(Modifier.padding(bottom = 24.dp)) }
        }
    }
}

@Composable
private fun DuplicatesTopBar(title: String, selection: CopySelection, canSelect: Boolean, onBack: () -> Unit) {
    DetailTopBar(
        title = if (selection.active) stringResource(R.string.selected_count, selection.uris.size) else title,
        onBack = if (selection.active) selection::end else onBack,
    ) {
        if (canSelect) {
            TextButton(onClick = { if (selection.active) selection.end() else selection.start() }) {
                Text(stringResource(if (selection.active) R.string.done else R.string.duplicates_select))
            }
        }
    }
}

/** "Not duplicates" and "Delete" for the ticked copies. */
@Composable
private fun SelectionBar(
    selection: CopySelection,
    groups: List<DuplicateGroup>,
    onDismiss: (Set<String>) -> Unit,
    onDelete: (List<Track>) -> Unit,
) {
    Column(Modifier.background(MaterialTheme.colorScheme.surfaceContainer)) {
        HorizontalDivider(thickness = 0.5.dp, color = MaterialTheme.colorScheme.outlineVariant)
        Row(
            modifier = Modifier
                .fillMaxWidth()
                .navigationBarsPadding()
                .padding(horizontal = 8.dp, vertical = 4.dp),
            horizontalArrangement = Arrangement.SpaceBetween,
        ) {
            TextButton(
                enabled = selection.uris.isNotEmpty(),
                onClick = {
                    val pairs = pairsWithRestOfGroup(selection.uris, groups)
                    selection.end()
                    onDismiss(pairs)
                },
            ) { Text(stringResource(R.string.duplicates_not_duplicates)) }
            TextButton(
                enabled = selection.uris.isNotEmpty(),
                onClick = {
                    val picked = groups.flatMap { it.tracks }.filter { it.uri in selection.uris }.distinctBy { it.uri }
                    selection.end()
                    onDelete(picked) // asks first, then the system confirms too
                },
            ) { Text(stringResource(R.string.delete_ellipsis), color = MaterialTheme.colorScheme.error) }
        }
    }
}

/** "These copies aren't copies of the rest of their group." */
private fun pairsWithRestOfGroup(selected: Set<String>, groups: List<DuplicateGroup>): Set<String> {
    val pairs = HashSet<String>()
    for (group in groups) {
        val uris = group.tracks.map { it.uri }
        val chosen = uris.filter { it in selected }
        if (chosen.isNotEmpty()) pairs += pairsForSelection(chosen, uris)
    }
    return pairs
}

@Composable
private fun NoDuplicates(dismissedCount: Int) {
    Column(
        Modifier.fillMaxWidth().padding(horizontal = 24.dp, vertical = 48.dp),
        horizontalAlignment = Alignment.CenterHorizontally,
    ) {
        CenteredText(stringResource(R.string.duplicates_none))
        if (dismissedCount > 0) {
            Text(
                text = pluralStringResource(R.plurals.duplicates_dismissed_count, dismissedCount, dismissedCount),
                style = MaterialTheme.typography.bodySmall,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
                modifier = Modifier.padding(top = 8.dp),
            )
        }
    }
}

@Composable
private fun ShowDismissedButton(shown: Boolean, count: Int, onClick: () -> Unit) {
    TextButton(onClick = onClick, modifier = Modifier.padding(horizontal = 8.dp, vertical = 12.dp)) {
        Text(
            if (shown) stringResource(R.string.duplicates_hide_dismissed)
            else stringResource(R.string.duplicates_show_dismissed, count)
        )
    }
}

private fun LazyListScope.foundGroups(
    section: String,
    groups: List<DuplicateGroup>,
    selection: CopySelection,
    isPlaying: (Track) -> Boolean,
    onPlay: (DuplicateGroup, Int) -> Unit,
    onDismiss: (Set<String>) -> Unit,
) = copyGroups(
    section = section,
    groups = groups,
    headerActions = { group ->
        if (group.similar) SimilarLabel()
        TextButton(onClick = { onDismiss(pairsAmong(group.tracks.map { it.uri })) }) {
            Text(stringResource(R.string.duplicates_not_duplicates))
        }
    },
) { group, index ->
    val track = group.tracks[index]
    CopyRow(
        group = group,
        index = index,
        onClick = { if (selection.active) selection.toggle(track.uri) else onPlay(group, index) },
        isCurrent = !selection.active && isPlaying(track),
        selected = if (selection.active) track.uri in selection.uris else null,
        onLongClick = {
            selection.start()
            selection.toggle(track.uri)
        },
        trailing = if (track.uri == group.best) ({ BestQualityLabel() }) else null,
    )
}

/** Groups marked "Not duplicates", each with Restore. */
private fun LazyListScope.dismissedGroups(
    groups: List<DuplicateGroup>,
    onPlay: (DuplicateGroup, Int) -> Unit,
    onRestore: (Set<String>) -> Unit,
) = copyGroups(
    section = "dismissed",
    groups = groups,
    headerActions = { group ->
        TextButton(onClick = { onRestore(pairsAmong(group.tracks.map { it.uri })) }) {
            Text(stringResource(R.string.duplicates_restore))
        }
    },
) { group, index -> CopyRow(group, index, onClick = { onPlay(group, index) }) }

private fun LazyListScope.copyGroups(
    section: String,
    groups: List<DuplicateGroup>,
    headerActions: @Composable (DuplicateGroup) -> Unit,
    row: @Composable (group: DuplicateGroup, index: Int) -> Unit,
) {
    groups.forEachIndexed { groupIndex, group ->
        item(key = "$section:header:$groupIndex:${group.tracks.first().uri}") {
            GroupedHeader(stringResource(R.string.duplicates_group, group.tracks[0].title, group.tracks.size)) {
                headerActions(group)
            }
        }
        itemsIndexed(group.tracks, key = { _, track -> "$section:$groupIndex:" + track.uri }) { index, _ -> row(group, index) }
    }
}

@Composable
private fun CopyRow(
    group: DuplicateGroup,
    index: Int,
    onClick: () -> Unit,
    isCurrent: Boolean = false,
    selected: Boolean? = null,
    onLongClick: (() -> Unit)? = null,
    trailing: (@Composable () -> Unit)? = null,
) {
    val track = group.tracks[index]
    TrackRow(
        track = track,
        isCurrent = isCurrent,
        selected = selected,
        onClick = onClick,
        onLongClick = onLongClick,
        trailing = trailing,
        containerColor = MaterialTheme.colorScheme.surfaceContainer,
        shape = groupedShape(index, group.tracks.size),
        showDivider = index < group.tracks.lastIndex,
        extraLine = location(LocalAppContainer.current.library.trackPath(track), track),
        modifier = Modifier.padding(horizontal = 16.dp),
    )
}

/** The small "Similar" tag on a Similar names group. */
@Composable
private fun SimilarLabel() {
    Text(
        text = stringResource(R.string.duplicates_similar_label),
        style = MaterialTheme.typography.labelSmall,
        color = MaterialTheme.colorScheme.onSecondaryContainer,
        modifier = Modifier
            .background(MaterialTheme.colorScheme.secondaryContainer, RoundedCornerShape(6.dp))
            .padding(horizontal = 6.dp, vertical = 2.dp),
    )
}

/** On the copy worth keeping: highest bitrate, then lossless. */
@Composable
private fun BestQualityLabel() {
    Text(
        text = stringResource(R.string.duplicates_best),
        style = MaterialTheme.typography.labelSmall,
        color = MaterialTheme.colorScheme.primary,
    )
}

/** "Music/Rock/a.mp3 · 320 kbps · MP3" -- enough to decide which copy to keep. */
private fun location(path: String, track: Track): String {
    val parts = mutableListOf(path)
    if (track.bitrateKbps > 0) parts += "${track.bitrateKbps} kbps"
    track.fileName.substringAfterLast('.', "").takeIf { it.isNotEmpty() }?.let { parts += it.uppercase(Locale.ROOT) }
    return parts.joinToString(" · ")
}
