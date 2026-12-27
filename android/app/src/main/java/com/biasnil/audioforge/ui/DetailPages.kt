package com.biasnil.audioforge.ui

import android.net.Uri
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.background
import androidx.compose.foundation.lazy.rememberLazyListState
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.LocalContentColor
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.zIndex
import com.biasnil.audioforge.data.Playlist
import kotlinx.coroutines.launch
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.ui.draw.shadow
import androidx.compose.ui.res.pluralStringResource
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.itemsIndexed
import androidx.compose.material3.Checkbox
import androidx.compose.material3.DropdownMenuItem
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.ListItem
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Scaffold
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
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import com.biasnil.audioforge.R
import com.biasnil.audioforge.data.Track
import com.biasnil.audioforge.data.searchTracks

/** Play next / Add to queue for a whole album, artist or playlist. */
@Composable
private fun QueueMenuItems(tracks: List<Track>, close: () -> Unit) {
    val trackActions = LocalTrackActions.current
    DropdownMenuItem(
        text = { Text(stringResource(R.string.queue_play_next)) },
        enabled = tracks.isNotEmpty(),
        onClick = {
            close()
            trackActions.playNext(tracks)
        },
    )
    DropdownMenuItem(
        text = { Text(stringResource(R.string.queue_add)) },
        enabled = tracks.isNotEmpty(),
        onClick = {
            close()
            trackActions.addToQueue(tracks)
        },
    )
}

/**
 * An album's, artist's or genre's songs (the iOS SongCollectionView): a
 * cover header with Play and Shuffle, then the songs. Tapping one plays the
 * group from there.
 */
@Composable
fun GroupPage(title: String, tracks: List<Track>, onBack: () -> Unit, onOpenPage: (Page) -> Unit) {
    val playback = LocalAppContainer.current.playback
    val trackActions = LocalTrackActions.current
    val state by playback.state.collectAsStateWithLifecycle()

    Scaffold(
        topBar = {
            DetailTopBar(title, onBack) {
                OverflowMenu { close -> QueueMenuItems(tracks, close) }
            }
        },
        bottomBar = {
            MiniPlayerBar(
                state = state,
                onOpenNowPlaying = { onOpenPage(Page.NowPlaying) },
                modifier = Modifier.navigationBarsPadding(),
            )
        },
    ) { innerPadding ->
        if (tracks.isEmpty()) {
            // e.g. the group's last track was retagged or its folder removed
            LaunchedEffect(Unit) { onBack() }
            return@Scaffold
        }
        LazyColumn(Modifier.padding(innerPadding)) {
            item(key = "header") {
                GroupPageHeader(
                    tracks = tracks,
                    onPlay = { playback.playQueue(tracks, 0, from = title) },
                    onShuffle = { playback.playShuffled(tracks, from = title) },
                )
            }
            itemsIndexed(tracks, key = { _, track -> track.uri }) { index, track ->
                TrackRow(
                    track = track,
                    isCurrent = track.uri == state.current?.uri,
                    onClick = { playback.playQueue(tracks, index, from = title) },
                    onLongClick = { trackActions.showMenu(track) },
                )
            }
        }
    }
}

@Composable
private fun GroupPageHeader(tracks: List<Track>, onPlay: () -> Unit, onShuffle: () -> Unit) {
    Column(
        modifier = Modifier
            .fillMaxWidth()
            .padding(16.dp),
        horizontalAlignment = Alignment.CenterHorizontally,
    ) {
        CoverImage(
            track = tracks.firstOrNull { it.folderCoverUri != null } ?: tracks.first(),
            decodeSize = 220.dp,
            cornerRadius = 10.dp,
            modifier = Modifier
                .size(220.dp)
                .shadow(12.dp, RoundedCornerShape(10.dp)),
        )
        Spacer(Modifier.height(12.dp))
        Text(
            text = pluralStringResource(R.plurals.song_count, tracks.size, tracks.size),
            style = MaterialTheme.typography.bodyMedium,
            color = MaterialTheme.colorScheme.onSurfaceVariant,
        )
        Spacer(Modifier.height(12.dp))
        PlayShuffleButtons(onPlay = onPlay, onShuffle = onShuffle)
    }
}

/**
 * One playlist, like the iOS PlaylistDetailView: its cover (tap to change), Play / Shuffle, then
 * the songs. A song that's no longer in the library stays listed, so it can be removed.
 */
@Composable
fun PlaylistPage(playlistId: String, onBack: () -> Unit, onOpenPage: (Page) -> Unit) {
    val container = LocalAppContainer.current
    val settings by container.store.settings.collectAsStateWithLifecycle()
    val state by container.playback.state.collectAsStateWithLifecycle()
    val changeCover = rememberPlaylistCoverPicker()
    var confirmingDelete by rememberSaveable { mutableStateOf(false) }
    var renaming by rememberSaveable { mutableStateOf(false) }

    val playlist = settings.playlists.firstOrNull { it.id == playlistId }
    if (playlist == null) {
        LaunchedEffect(Unit) { onBack() } // deleted
        return
    }
    val entries = rememberPlaylistRows(playlist)
    val playable = remember(entries) { entries.mapNotNull { it.track } }
    val export = rememberM3uExport(playlist.name, playable)

    Scaffold(
        topBar = {
            DetailTopBar(playlist.name, onBack) {
                IconButton(onClick = { onOpenPage(Page.AddTracks(playlistId)) }) {
                    Icon(AppIcons.Add, contentDescription = stringResource(R.string.playlist_add_tracks))
                }
                PlaylistMenu(
                    playable = playable,
                    hasOwnCover = playlist.coverFile != null,
                    onChangeCover = { changeCover(playlistId) },
                    onUseAlbumCovers = { container.library.removePlaylistCover(playlistId) },
                    onExport = export,
                    onRename = { renaming = true },
                    onDelete = { confirmingDelete = true },
                )
            }
        },
        bottomBar = {
            MiniPlayerBar(
                state = state,
                onOpenNowPlaying = { onOpenPage(Page.NowPlaying) },
                modifier = Modifier.navigationBarsPadding(),
            )
        },
    ) { innerPadding ->
        PlaylistSongs(
            playlist = playlist,
            entries = entries,
            playable = playable,
            currentUri = state.current?.uri,
            onChangeCover = { changeCover(playlistId) },
            modifier = Modifier.padding(innerPadding),
        )
    }

    if (renaming) RenamePlaylistDialog(playlist, onDismiss = { renaming = false })
    if (confirmingDelete) DeletePlaylistDialog(playlist, onDismiss = { confirmingDelete = false })
}

/** The playlist's songs, each keyed by URI + which copy of it this is, so reordering keeps identities. */
@Composable
private fun rememberPlaylistRows(playlist: Playlist): List<PlaylistRow> {
    val library = LocalAppContainer.current.library
    val libraryTracks by library.tracks.collectAsStateWithLifecycle()
    return remember(playlist.trackUris, libraryTracks) {
        val seen = HashMap<String, Int>()
        playlist.trackUris.map { uri ->
            val copy = seen.merge(uri, 1, Int::plus) ?: 1
            PlaylistRow("$uri#$copy", uri, library.trackFor(uri))
        }
    }
}

@Composable
private fun rememberM3uExport(playlistName: String, playable: List<Track>): () -> Unit {
    val library = LocalAppContainer.current.library
    val trackActions = LocalTrackActions.current
    val context = LocalContext.current
    val scope = rememberCoroutineScope()
    val launcher = rememberLauncherForActivityResult(ActivityResultContracts.CreateDocument("audio/x-mpegurl")) { uri ->
        if (uri == null) return@rememberLauncherForActivityResult
        scope.launch {
            try {
                library.exportM3u(playable, uri)
                trackActions.showMessage(context.getString(R.string.m3u_exported, playlistName))
            } catch (e: Exception) {
                trackActions.showMessage(context.getString(R.string.m3u_export_failed))
            }
        }
    }
    return { launcher.launch(playlistName.replace('/', '-') + ".m3u8") }
}

@Composable
private fun PlaylistSongs(
    playlist: Playlist,
    entries: List<PlaylistRow>,
    playable: List<Track>,
    currentUri: String?,
    onChangeCover: () -> Unit,
    modifier: Modifier = Modifier,
) {
    val container = LocalAppContainer.current
    val playback = container.playback
    val listState = rememberLazyListState()
    val reorder = remember(listState) { ReorderState<PlaylistRow>(listState) { it.key } }
    LaunchedEffect(playlist.trackUris) { reorder.clear() }
    val latestEntries = rememberUpdatedState(entries)
    val shown = reorder.order ?: entries

    LazyColumn(state = listState, modifier = modifier) {
        item(key = "header") {
            PlaylistHeader(
                playlist = playlist,
                playable = playable,
                onChangeCover = onChangeCover,
                onPlay = { playback.playQueue(playable, 0, from = playlist.name) },
                onShuffle = { playback.playShuffled(playable, from = playlist.name) },
            )
        }
        if (entries.isEmpty()) {
            item(key = "empty") {
                CenteredText(
                    stringResource(R.string.playlist_is_empty),
                    modifier = Modifier
                        .fillMaxWidth()
                        .padding(24.dp),
                )
            }
        }
        itemsIndexed(shown, key = { _, row -> row.key }) { index, row ->
            PlaylistSongRow(
                row = row,
                currentUri = currentUri,
                // Queue = the playlist's playable tracks, starting at this one.
                // (counted by position, so a song that's in the playlist twice starts from this copy)
                onPlay = { playback.playQueue(playable, shown.take(index).count { it.track != null }, from = playlist.name) },
                modifier = if (row.key == reorder.draggedKey) Modifier.dragged(reorder, MaterialTheme.colorScheme.background) else Modifier.animateItem(),
            ) {
                RemoveAndDragControls(
                    onRemove = {
                        val position = entries.indexOfFirst { it.key == row.key }
                        if (position >= 0) container.library.removeFromPlaylist(playlist.id, position)
                    },
                    dragHandle = reorder.handleModifier(row.key, { latestEntries.value }) { moved ->
                        container.library.setPlaylistUris(playlist.id, moved.map { it.uri })
                    },
                )
            }
        }
    }
}

private fun Modifier.dragged(reorder: ReorderState<PlaylistRow>, background: Color): Modifier =
    this
        .zIndex(1f)
        .graphicsLayer { translationY = reorder.offset }
        .shadow(8.dp)
        .background(background)

@Composable
private fun PlaylistHeader(
    playlist: Playlist,
    playable: List<Track>,
    onChangeCover: () -> Unit,
    onPlay: () -> Unit,
    onShuffle: () -> Unit,
) {
    Column(
        modifier = Modifier
            .fillMaxWidth()
            .padding(16.dp),
        horizontalAlignment = Alignment.CenterHorizontally,
    ) {
        PlaylistCover(
            playlist = playlist,
            tracks = playable,
            size = 200.dp,
            modifier = Modifier
                .shadow(12.dp, RoundedCornerShape(10.dp))
                .clickable(onClick = onChangeCover),
        )
        if (playable.isNotEmpty()) {
            Spacer(Modifier.height(16.dp))
            PlayShuffleButtons(onPlay = onPlay, onShuffle = onShuffle)
        }
    }
}

@Composable
private fun PlaylistSongRow(
    row: PlaylistRow,
    currentUri: String?,
    onPlay: () -> Unit,
    modifier: Modifier,
    trailing: @Composable () -> Unit,
) {
    val trackActions = LocalTrackActions.current
    val track = row.track
    if (track != null) {
        TrackRow(
            track = track,
            isCurrent = track.uri == currentUri,
            onClick = onPlay,
            onLongClick = { trackActions.showMenu(track) },
            trailing = trailing,
            modifier = modifier,
        )
    } else {
        ListItem(
            headlineContent = {
                Text(
                    text = unavailableTrackLabel(row.uri),
                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                    maxLines = 1,
                    overflow = TextOverflow.Ellipsis,
                )
            },
            supportingContent = { Text(stringResource(R.string.playlist_track_unavailable)) },
            trailingContent = trailing,
            modifier = modifier,
        )
    }
}

/** A playlist page's ⋮ menu: queueing, the cover, .m3u export, rename and delete. */
@Composable
private fun PlaylistMenu(
    playable: List<Track>,
    hasOwnCover: Boolean,
    onChangeCover: () -> Unit,
    onUseAlbumCovers: () -> Unit,
    onExport: () -> Unit,
    onRename: () -> Unit,
    onDelete: () -> Unit,
) {
    OverflowMenu { close ->
        QueueMenuItems(playable, close)
        HorizontalDivider()
        DropdownMenuItem(text = { Text(stringResource(R.string.cover_change)) }, onClick = {
            close()
            onChangeCover()
        })
        if (hasOwnCover) {
            DropdownMenuItem(text = { Text(stringResource(R.string.playlist_use_album_covers)) }, onClick = {
                close()
                onUseAlbumCovers()
            })
        }
        DropdownMenuItem(text = { Text(stringResource(R.string.m3u_export)) }, enabled = playable.isNotEmpty(), onClick = {
            close()
            onExport()
        })
        DropdownMenuItem(text = { Text(stringResource(R.string.rename)) }, onClick = {
            close()
            onRename()
        })
        DropdownMenuItem(
            text = { Text(stringResource(R.string.playlist_delete), color = MaterialTheme.colorScheme.error) },
            onClick = {
                close()
                onDelete()
            },
        )
    }
}

@Composable
internal fun RemoveAndDragControls(onRemove: () -> Unit, dragHandle: Modifier, removeTint: Color? = null) {
    Row(verticalAlignment = Alignment.CenterVertically) {
        IconButton(onClick = onRemove, modifier = Modifier.size(36.dp)) {
            Icon(
                AppIcons.Close,
                contentDescription = stringResource(R.string.remove),
                tint = removeTint ?: LocalContentColor.current,
                modifier = Modifier.size(18.dp),
            )
        }
        Icon(
            imageVector = AppIcons.DragHandle,
            contentDescription = stringResource(R.string.queue_reorder),
            tint = MaterialTheme.colorScheme.onSurfaceVariant,
            modifier = Modifier
                .size(40.dp)
                .padding(8.dp)
                .then(dragHandle),
        )
    }
}

/** One playlist entry: [key] is unique even when a song is in the playlist twice. */
private data class PlaylistRow(val key: String, val uri: String, val track: Track?)

/** Every library track not already in the playlist, with checkboxes -- the desktop's "Add Tracks..." picker. */
@Composable
fun AddTracksPage(playlistId: String, onBack: () -> Unit) {
    val container = LocalAppContainer.current
    val settings by container.store.settings.collectAsStateWithLifecycle()
    val libraryTracks by container.library.tracks.collectAsStateWithLifecycle()
    var query by rememberSaveable { mutableStateOf("") }
    var selected by rememberSaveable { mutableStateOf(listOf<String>()) }

    val playlist = settings.playlists.firstOrNull { it.id == playlistId }
    if (playlist == null) {
        LaunchedEffect(Unit) { onBack() }
        return
    }
    val groups by container.library.groups.collectAsStateWithLifecycle()
    val alreadyIn = remember(playlist.trackUris) { playlist.trackUris.toSet() }
    val shown = rememberInBackground(groups, alreadyIn, query, debounceMs = if (query.isBlank()) 0 else SEARCH_DELAY_MS) {
        searchTracks(groups.byTitle.filter { it.uri !in alreadyIn }, query)
    }.orEmpty()

    Scaffold(
        topBar = {
            DetailTopBar(stringResource(R.string.playlist_add_to, playlist.name), onBack) {
                TextButton(
                    enabled = selected.isNotEmpty(),
                    onClick = {
                        // Added in list order, not tap order.
                        val chosen = selected.toSet()
                        container.library.addToPlaylist(playlistId, groups.byTitle.map { it.uri }.filter { it in chosen })
                        onBack()
                    },
                ) { Text(stringResource(R.string.playlist_add_count, selected.size)) }
            }
        },
    ) { innerPadding ->
        Column(Modifier.padding(innerPadding)) {
            SearchField(
                query = query,
                onQueryChange = { query = it },
                modifier = Modifier
                    .fillMaxWidth()
                    .padding(horizontal = 16.dp, vertical = 8.dp),
            )
            if (groups.ready && shown.isEmpty() && query.isBlank()) {
                Box(Modifier.fillMaxSize().padding(24.dp), contentAlignment = Alignment.Center) {
                    CenteredText(stringResource(R.string.playlist_nothing_to_add))
                }
            }
            LazyColumn {
                itemsIndexed(shown, key = { _, track -> track.uri }) { _, track ->
                    val checked = track.uri in selected
                    ListItem(
                        leadingContent = { Checkbox(checked = checked, onCheckedChange = null) },
                        headlineContent = { Text(track.title, maxLines = 1, overflow = TextOverflow.Ellipsis) },
                        supportingContent = { Text(trackSubtitle(track), maxLines = 1, overflow = TextOverflow.Ellipsis) },
                        modifier = Modifier.clickable {
                            selected = if (checked) selected - track.uri else selected + track.uri
                        },
                    )
                }
            }
        }
    }
}

/** A readable name for a playlist entry whose file isn't in the library any more. */
@Composable
private fun unavailableTrackLabel(uri: String): String {
    // Document URIs end in e.g. "primary:Music/Song.mp3"; MediaStore ones in a numeric id.
    val name = Uri.parse(uri).lastPathSegment?.substringAfterLast('/')?.substringAfterLast(':')
    return if (name != null && '.' in name) name else stringResource(R.string.playlist_unknown_track)
}
