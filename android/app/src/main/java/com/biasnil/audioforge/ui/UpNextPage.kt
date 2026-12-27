package com.biasnil.audioforge.ui

import androidx.compose.foundation.background
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.LazyListScope
import androidx.compose.foundation.lazy.itemsIndexed
import androidx.compose.foundation.lazy.rememberLazyListState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.CenterAlignedTopAppBar
import androidx.compose.material3.DropdownMenuItem
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Scaffold
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.material3.TopAppBarDefaults
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.draw.shadow
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.zIndex
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import com.biasnil.audioforge.R
import com.biasnil.audioforge.data.Track
import com.biasnil.audioforge.playback.QueueEntry
import com.biasnil.audioforge.playback.RepeatMode
import com.biasnil.audioforge.playback.ShuffleMode

/** How much history Up next shows, like the iOS app. */
private const val HISTORY_SHOWN = 20

/**
 * The queue, laid out like the iOS Up Next sheet: History, Now Playing,
 * the songs you queued by hand ("Playing Next", with Clear), then the rest
 * of the list playback started from ("Next From ..."). Tap a song to play
 * it; drag the handle to reorder within its section, ✕ to remove.
 */
@Composable
fun UpNextPage(onBack: () -> Unit) {
    val playback = LocalAppContainer.current.playback
    val trackActions = LocalTrackActions.current
    val snapshot by playback.queueState.collectAsStateWithLifecycle()
    val state by playback.state.collectAsStateWithLifecycle()
    var savingPlaylist by rememberSaveable { mutableStateOf(false) }

    val current = snapshot.current
    if (current == null) {
        LaunchedEffect(Unit) { onBack() }
        return
    }

    val played = snapshot.played.takeLast(HISTORY_SHOWN)
    val listState = rememberLazyListState(
        // Opens on the current song, with what's been played above it.
        initialFirstVisibleItemIndex = if (played.isEmpty()) 0 else played.size + 1,
    )
    val drag = remember(listState) { QueueDragState(listState) }
    LaunchedEffect(snapshot) { drag.onQueueChanged() }
    val upcoming = drag.order ?: snapshot.upcoming
    val queuedIds = drag.queuedIds ?: snapshot.upcoming.take(snapshot.queuedCount).mapTo(HashSet()) { it.id }
    // Read when a drag starts or ends (the gesture handlers outlive recompositions).
    val latestUpcoming = rememberUpdatedState(snapshot.upcoming)
    val latestQueuedIds = rememberUpdatedState(queuedIds)
    val dragHandle = { id: Long ->
        drag.handleModifier(id, { latestUpcoming.value }, { latestQueuedIds.value }, playback::moveUpcoming)
    }
    val queuedPart = upcoming.filter { it.id in queuedIds }
    val listPart = upcoming.filter { it.id !in queuedIds }
    val randomShuffle = state.shuffleMode == ShuffleMode.Random

    Scaffold(
        topBar = {
            UpNextTopBar(
                canClearQueued = queuedPart.isNotEmpty(),
                onBack = onBack,
                onSavePlaylist = { savingPlaylist = true },
                onClearQueued = playback::clearQueued,
            )
        },
    ) { innerPadding ->
        LazyColumn(
            state = listState,
            modifier = Modifier
                .padding(innerPadding)
                .fillMaxSize()
                .navigationBarsPadding(),
        ) {
            if (played.isNotEmpty()) historyRows(played, onPlay = playback::jumpTo, onLongClick = trackActions.showMenu)
            nowPlayingRow(current.item, onLongClick = trackActions.showMenu)

            if (queuedPart.isNotEmpty()) {
                item(key = "queuedHeader") {
                    GroupedHeader(stringResource(R.string.queue_playing_next)) {
                        TextButton(onClick = playback::clearQueued) { Text(stringResource(R.string.queue_clear)) }
                    }
                }
                upcomingRows(queuedPart, drag, dragHandle, onPlay = playback::jumpTo, onRemove = playback::removeUpcoming)
            }

            item(key = "listHeader") {
                GroupedHeader(
                    snapshot.contextName?.let { stringResource(R.string.queue_next_from, it) }
                        ?: stringResource(R.string.queue_next_from_list)
                )
            }
            when {
                randomShuffle -> item(key = "randomNote") {
                    NoteCard(stringResource(R.string.queue_random_note))
                }
                listPart.isEmpty() -> item(key = "emptyNote") {
                    NoteCard(
                        stringResource(if (state.repeatMode == RepeatMode.Off) R.string.queue_nothing_after else R.string.queue_repeating)
                    )
                }
                else -> upcomingRows(listPart, drag, dragHandle, onPlay = playback::jumpTo, onRemove = playback::removeUpcoming)
            }
            if (state.shuffleMode == ShuffleMode.Smart) item(key = "smartFooter") { SmartShuffleNote() }
        }
    }

    if (savingPlaylist) SaveQueueDialog(onDismiss = { savingPlaylist = false })
}

@Composable
private fun SaveQueueDialog(onDismiss: () -> Unit) {
    val container = LocalAppContainer.current
    val trackActions = LocalTrackActions.current
    val context = LocalContext.current
    NewPlaylistDialog(
        onDismiss = onDismiss,
        onCreate = { name ->
            onDismiss()
            // Every song in the queue, in queue order -- not only what's left to play.
            val uris = container.playback.queuedTracks().map { it.uri }
            val id = container.library.createPlaylist(name)
            container.library.addToPlaylist(id, uris)
            trackActions.showMessage(
                context.resources.getQuantityString(R.plurals.queue_saved_playlist, uris.size, uris.size, name.trim())
            )
        },
    )
}

@OptIn(ExperimentalMaterial3Api::class)
@Composable
private fun UpNextTopBar(canClearQueued: Boolean, onBack: () -> Unit, onSavePlaylist: () -> Unit, onClearQueued: () -> Unit) {
    CenterAlignedTopAppBar(
        title = { Text(stringResource(R.string.up_next), fontWeight = FontWeight.SemiBold) },
        navigationIcon = { TextButton(onClick = onBack) { Text(stringResource(R.string.done)) } },
        actions = {
            OverflowMenu { close ->
                DropdownMenuItem(
                    text = { Text(stringResource(R.string.queue_save_playlist)) },
                    onClick = {
                        close()
                        onSavePlaylist()
                    },
                )
                DropdownMenuItem(
                    text = { Text(stringResource(R.string.queue_clear_playing_next)) },
                    enabled = canClearQueued,
                    onClick = {
                        close()
                        onClearQueued()
                    },
                )
            }
        },
        colors = TopAppBarDefaults.centerAlignedTopAppBarColors(
            containerColor = MaterialTheme.colorScheme.background,
        ),
    )
}

private fun LazyListScope.historyRows(played: List<QueueEntry<Track>>, onPlay: (Long) -> Unit, onLongClick: (Track) -> Unit) {
    item(key = "historyHeader") { GroupedHeader(stringResource(R.string.queue_history)) }
    // The same song can be in the history more than once, so these are keyed by position.
    itemsIndexed(played, key = { index, _ -> "played:$index" }) { index, entry ->
        TrackRow(
            track = entry.item,
            isCurrent = false,
            onClick = { onPlay(entry.id) },
            onLongClick = { onLongClick(entry.item) },
            containerColor = MaterialTheme.colorScheme.surfaceContainer,
            shape = groupedShape(index, played.size),
            showDivider = index < played.lastIndex,
            modifier = Modifier
                .padding(horizontal = 16.dp)
                .alpha(0.6f),
        )
    }
}

private fun LazyListScope.nowPlayingRow(track: Track, onLongClick: (Track) -> Unit) {
    item(key = "nowHeader") { GroupedHeader(stringResource(R.string.queue_now_playing)) }
    item(key = "now") {
        TrackRow(
            track = track,
            isCurrent = true,
            onClick = {},
            onLongClick = { onLongClick(track) },
            containerColor = MaterialTheme.colorScheme.surfaceContainer,
            shape = RoundedCornerShape(12.dp),
            showDivider = false,
            modifier = Modifier.padding(horizontal = 16.dp),
        )
    }
}

/** One section's rows (keyed by entry id, a Long -- QueueDragState relies on that). */
private fun LazyListScope.upcomingRows(
    rows: List<QueueEntry<Track>>,
    drag: QueueDragState,
    dragHandle: (Long) -> Modifier,
    onPlay: (Long) -> Unit,
    onRemove: (Long) -> Unit,
) {
    itemsIndexed(rows, key = { _, entry -> entry.id }) { index, entry ->
        val dragged = entry.id == drag.draggedId
        TrackRow(
            track = entry.item,
            isCurrent = false,
            onClick = { onPlay(entry.id) },
            containerColor = MaterialTheme.colorScheme.surfaceContainer,
            shape = groupedShape(index, rows.size),
            showDivider = index < rows.lastIndex,
            modifier = Modifier
                .padding(horizontal = 16.dp)
                .then(
                    if (dragged) {
                        Modifier
                            .zIndex(1f)
                            .graphicsLayer { translationY = drag.offset }
                            .shadow(8.dp, RoundedCornerShape(12.dp))
                    } else {
                        Modifier.animateItem()
                    }
                ),
            trailing = {
                RemoveAndDragControls(
                    onRemove = { onRemove(entry.id) },
                    dragHandle = dragHandle(entry.id),
                    removeTint = MaterialTheme.colorScheme.onSurfaceVariant,
                )
            },
        )
    }
}

@Composable
private fun SmartShuffleNote() {
    Text(
        text = stringResource(R.string.queue_smart_footer),
        style = MaterialTheme.typography.bodySmall,
        color = MaterialTheme.colorScheme.onSurfaceVariant,
        modifier = Modifier.padding(start = 32.dp, end = 32.dp, top = 6.dp, bottom = 16.dp),
    )
}

@Composable
private fun NoteCard(text: String) {
    Text(
        text = text,
        style = MaterialTheme.typography.bodyMedium,
        color = MaterialTheme.colorScheme.onSurfaceVariant,
        modifier = Modifier
            .fillMaxWidth()
            .padding(horizontal = 16.dp)
            .background(MaterialTheme.colorScheme.surfaceContainer, RoundedCornerShape(12.dp))
            .padding(16.dp),
    )
}
