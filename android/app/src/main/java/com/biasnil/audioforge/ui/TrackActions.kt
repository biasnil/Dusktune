package com.biasnil.audioforge.ui

import android.content.Context
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.IntentSenderRequest
import androidx.activity.result.PickVisualMediaRequest
import androidx.activity.result.contract.ActivityResultContracts
import androidx.annotation.PluralsRes
import androidx.annotation.StringRes
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.runtime.staticCompositionLocalOf
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.style.TextOverflow
import com.biasnil.audioforge.AppContainer
import com.biasnil.audioforge.R
import com.biasnil.audioforge.data.Playlist
import com.biasnil.audioforge.data.Track
import com.biasnil.audioforge.data.folderPath
import com.biasnil.audioforge.playback.PlaybackManager
import kotlinx.coroutines.launch

/** What long-pressing a song offers, available anywhere below [AudioForgeApp]. */
class TrackActions(
    /** The long-press menu ([SongMenuSheet]). */
    val showMenu: (Track) -> Unit,
    /** Straight to the image picker (the tag editor's "Change cover" button). */
    val changeCover: (Track) -> Unit,
    /** Long-press menu for an album, artist or playlist: Play next / Add to queue for all of its songs. */
    val showGroupMenu: (title: String, tracks: List<Track>) -> Unit,
    /** Queues the songs (or plays them, if nothing is playing) and says so in a snackbar. */
    val playNext: (List<Track>) -> Unit,
    val addToQueue: (List<Track>) -> Unit,
    /** The app's snackbar. */
    val showMessage: (String) -> Unit,
    /** The snackbar with an Undo button; the lambda runs if it's tapped. */
    val showUndoable: (String, () -> Unit) -> Unit,
    /** Choose a playlist (or make a new one) and add the songs to it. */
    val addToPlaylist: (List<Track>) -> Unit,
    /** Asks, then deletes the songs' files (phone-library files need the system's OK too). */
    val delete: (List<Track>) -> Unit,
)

val LocalTrackActions = staticCompositionLocalOf<TrackActions> { error("TrackActions not provided") }

internal fun AppContainer.trackInLibraryOrPlaying(uri: String): Track? =
    library.trackFor(uri) ?: playback.state.value.current?.takeIf { it.uri == uri }

@Composable
fun rememberTrackActions(
    onOpenPage: (Page) -> Unit,
    showMessage: (String) -> Unit,
    /** A message with an Undo button; the lambda runs if it's tapped. */
    showUndoable: (String, () -> Unit) -> Unit,
): TrackActions {
    val container = LocalAppContainer.current
    val context = LocalContext.current
    var menuTrackUri by rememberSaveable { mutableStateOf<String?>(null) }

    val changeCover = rememberChangeCover(showMessage)
    val queue = remember { QueueActions(container.playback, context, showMessage) }
    val addToPlaylist = rememberAddToPlaylist(showMessage)
    val delete = rememberDeleteSongs()
    val showGroupMenu = rememberGroupMenu(queue)
    val actions = remember {
        TrackActions(
            showMenu = { menuTrackUri = it.uri },
            changeCover = changeCover,
            showGroupMenu = showGroupMenu,
            playNext = queue::playNext,
            addToQueue = queue::addToQueue,
            showMessage = showMessage,
            showUndoable = showUndoable,
            addToPlaylist = addToPlaylist,
            delete = delete,
        )
    }

    menuTrackUri?.let { uri ->
        val track = container.trackInLibraryOrPlaying(uri)
        if (track == null) {
            menuTrackUri = null
        } else {
            SongMenu(track, actions, onOpenPage, onClose = { menuTrackUri = null })
        }
    }
    return actions
}

/** Play next / Add to queue, each with its message. */
private class QueueActions(
    private val playback: PlaybackManager,
    private val context: Context,
    private val showMessage: (String) -> Unit,
) {
    fun playNext(tracks: List<Track>) {
        if (playback.playNext(tracks)) say(tracks, R.string.queue_playing_next_one, R.plurals.queue_playing_next_many)
    }

    fun addToQueue(tracks: List<Track>) {
        if (playback.addToQueue(tracks)) say(tracks, R.string.queue_added_one, R.plurals.queue_added_many)
    }

    private fun say(tracks: List<Track>, @StringRes one: Int, @PluralsRes many: Int) = showMessage(
        if (tracks.size == 1) context.getString(one, tracks[0].title)
        else context.resources.getQuantityString(many, tracks.size, tracks.size)
    )
}

/**
 * "Change cover", the desktop's "Change Cover..." button: pick an image with the
 * system photo picker (no storage permission needed), then write it into the song.
 */
@Composable
private fun rememberChangeCover(showMessage: (String) -> Unit): (Track) -> Unit {
    val container = LocalAppContainer.current
    val context = LocalContext.current
    val scope = rememberCoroutineScope()
    val writeFile = rememberTrackFileWriter()
    var coverTrackUri by rememberSaveable { mutableStateOf<String?>(null) }

    val pickImage = rememberLauncherForActivityResult(ActivityResultContracts.PickVisualMedia()) { imageUri ->
        val target = coverTrackUri?.let(container::trackInLibraryOrPlaying)
        coverTrackUri = null
        if (imageUri == null || target == null) return@rememberLauncherForActivityResult
        CoverWriter(container.tagEditor, context, scope, writeFile, showMessage)
            .change(target, onError = showMessage) { container.tagEditor.prepareCoverImage(imageUri) }
    }
    return { track ->
        coverTrackUri = track.uri
        pickImage.launch(PickVisualMediaRequest(ActivityResultContracts.PickVisualMedia.ImageOnly))
    }
}

@Composable
private fun rememberAddToPlaylist(showMessage: (String) -> Unit): (List<Track>) -> Unit {
    val container = LocalAppContainer.current
    val context = LocalContext.current
    // Not saveable (song lists); after a rotation these dialogs are just gone.
    var playlistPickFor by remember { mutableStateOf<List<Track>?>(null) }
    var newPlaylistFor by remember { mutableStateOf<List<Track>?>(null) }
    fun sayAdded(tracks: List<Track>, playlistName: String) =
        showMessage(context.resources.getQuantityString(R.plurals.playlist_added_songs, tracks.size, tracks.size, playlistName))

    playlistPickFor?.let { tracks ->
        PickPlaylistDialog(
            playlists = container.store.settings.value.playlists,
            onPick = { playlist ->
                playlistPickFor = null
                container.library.addToPlaylistUnique(playlist.id, tracks.map { it.uri })
                sayAdded(tracks, playlist.name)
            },
            onNew = {
                playlistPickFor = null
                newPlaylistFor = tracks
            },
            onDismiss = { playlistPickFor = null },
        )
    }
    newPlaylistFor?.let { tracks ->
        NewPlaylistDialog(
            onDismiss = { newPlaylistFor = null },
            onCreate = { name ->
                newPlaylistFor = null
                val id = container.library.createPlaylist(name)
                container.library.addToPlaylist(id, tracks.map { it.uri })
                sayAdded(tracks, name.trim())
            },
        )
    }
    return { tracks -> if (tracks.isNotEmpty()) playlistPickFor = tracks }
}

@Composable
private fun PickPlaylistDialog(playlists: List<Playlist>, onPick: (Playlist) -> Unit, onNew: () -> Unit, onDismiss: () -> Unit) {
    AlertDialog(
        onDismissRequest = onDismiss,
        title = { Text(stringResource(R.string.playlist_add_to_title)) },
        text = {
            Column(Modifier.verticalScroll(rememberScrollState())) {
                playlists.forEach { playlist ->
                    TextButton(onClick = { onPick(playlist) }, modifier = Modifier.fillMaxWidth()) {
                        Text(playlist.name, maxLines = 1, overflow = TextOverflow.Ellipsis)
                    }
                }
                TextButton(onClick = onNew, modifier = Modifier.fillMaxWidth()) {
                    Text(stringResource(R.string.playlist_new_ellipsis))
                }
            }
        },
        confirmButton = {},
        dismissButton = { TextButton(onClick = onDismiss) { Text(stringResource(R.string.cancel)) } },
    )
}

/** Asks, then deletes the songs' files. */
@Composable
private fun rememberDeleteSongs(): (List<Track>) -> Unit {
    val container = LocalAppContainer.current
    val scope = rememberCoroutineScope()
    var pendingDelete by remember { mutableStateOf<List<Track>?>(null) }
    val systemDelete = rememberLauncherForActivityResult(ActivityResultContracts.StartIntentSenderForResult()) {
        container.library.refresh() // whatever the answer, rescan
    }
    pendingDelete?.let { tracks ->
        AlertDialog(
            onDismissRequest = { pendingDelete = null },
            title = {
                Text(
                    if (tracks.size == 1) stringResource(R.string.delete_one_title, tracks[0].title)
                    else stringResource(R.string.delete_many_title, tracks.size)
                )
            },
            text = { Text(stringResource(R.string.delete_warning)) },
            confirmButton = {
                TextButton(onClick = {
                    pendingDelete = null
                    // Don't keep playing a file that's about to go.
                    if (tracks.any { it.uri == container.playback.state.value.current?.uri }) container.playback.next()
                    scope.launch {
                        val request = container.library.deleteTracks(tracks)
                        if (request != null) systemDelete.launch(IntentSenderRequest.Builder(request).build())
                    }
                }) { Text(stringResource(R.string.playlist_delete)) }
            },
            dismissButton = { TextButton(onClick = { pendingDelete = null }) { Text(stringResource(R.string.cancel)) } },
        )
    }
    return { tracks -> if (tracks.isNotEmpty()) pendingDelete = tracks }
}

@Composable
private fun rememberGroupMenu(queue: QueueActions): (String, List<Track>) -> Unit {
    var groupMenu by remember { mutableStateOf<Pair<String, List<Track>>?>(null) }
    groupMenu?.let { (title, tracks) ->
        GroupMenuSheet(
            title = title,
            tracks = tracks,
            onAction = { action ->
                groupMenu = null
                if (action == SongAction.PlayNext) queue.playNext(tracks) else queue.addToQueue(tracks)
            },
            onDismiss = { groupMenu = null },
        )
    }
    return { title, tracks -> if (tracks.isNotEmpty()) groupMenu = title to tracks }
}

@Composable
private fun SongMenu(track: Track, actions: TrackActions, onOpenPage: (Page) -> Unit, onClose: () -> Unit) {
    val container = LocalAppContainer.current
    val context = LocalContext.current
    val uri = track.uri
    var loved by remember(uri) { mutableStateOf(container.songData.isFavorite(uri)) }
    // Phone-library songs only: hide their whole folder (WhatsApp audio, ringtones...).
    val folder = if (track.folderKey.isEmpty()) null else folderPath(track.folderKey).substringAfterLast('/')
    fun hideFolder() {
        container.library.setFolderHidden(track.folderKey, hidden = true)
        actions.showUndoable(context.getString(R.string.folder_hidden, folder)) {
            container.library.setFolderHidden(track.folderKey, hidden = false)
        }
    }
    SongMenuSheet(
        track = track,
        loved = loved,
        inLibrary = remember(uri) { container.library.tracks.value.any { it.uri == uri } },
        folder = folder,
        onLove = {
            container.songData.toggleFavorite(uri)
            loved = container.songData.isFavorite(uri)
        },
        onAction = { action ->
            onClose()
            when (action) {
                SongAction.PlayNext -> actions.playNext(listOf(track))
                SongAction.AddToQueue -> actions.addToQueue(listOf(track))
                SongAction.AddToPlaylist -> actions.addToPlaylist(listOf(track))
                SongAction.OpenArtist -> onOpenPage(Page.ArtistDetail(track.artist.trim()))
                SongAction.OpenAlbum -> onOpenPage(Page.AlbumDetail(track.album.trim()))
                SongAction.Share -> if (!shareSong(context, track)) actions.showMessage(context.getString(R.string.menu_share_failed))
                SongAction.EditTags -> onOpenPage(Page.EditTags(uri))
                SongAction.ChangeCover -> actions.changeCover(track)
                SongAction.EditSong -> onOpenPage(Page.SongEditor(uri))
                SongAction.Ringtone -> onOpenPage(Page.SongEditor(uri, ringtone = true))
                SongAction.HideFolder -> hideFolder()
                SongAction.Delete -> actions.delete(listOf(track))
            }
        },
        onDismiss = onClose,
    )
}
