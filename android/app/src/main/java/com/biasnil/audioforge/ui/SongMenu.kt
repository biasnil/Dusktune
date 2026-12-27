package com.biasnil.audioforge.ui

import android.content.ClipData
import android.content.Context
import android.content.Intent
import android.net.Uri
import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.IntrinsicSize
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Icon
import androidx.compose.material3.IconToggleButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.ModalBottomSheet
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.rememberModalBottomSheetState
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.rotate
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.res.pluralStringResource
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.role
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.semantics.stateDescription
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import com.biasnil.audioforge.R
import com.biasnil.audioforge.data.Track
import com.biasnil.audioforge.data.formatTime

/** What a song's long-press menu can do; the sheet closes first. */
enum class SongAction { PlayNext, AddToQueue, AddToPlaylist, OpenArtist, OpenAlbum, Share, EditTags, ChangeCover, EditSong, Ringtone, HideFolder, Delete }

/**
 * The menu of a long-pressed song, from the bottom of the screen: the song
 * with its heart, the three things done most, then the rest in groups, with
 * what removes something apart at the end. The song and the three buttons
 * stay put; the rows scroll when they don't fit.
 */
@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun SongMenuSheet(
    track: Track,
    loved: Boolean,
    /** Whether the artist and album have pages to go to (podcasts and audiobooks don't). */
    inLibrary: Boolean,
    /** The phone folder "Hide folder" would hide; null for songs of added folders. */
    folder: String?,
    onLove: () -> Unit,
    onAction: (SongAction) -> Unit,
    onDismiss: () -> Unit,
) {
    var editing by rememberSaveable { mutableStateOf(false) }
    ModalBottomSheet(onDismissRequest = onDismiss, sheetState = rememberModalBottomSheetState(skipPartiallyExpanded = true)) {
        Column(Modifier.navigationBarsPadding()) {
            Row(Modifier.padding(start = 16.dp, end = 8.dp), verticalAlignment = Alignment.CenterVertically) {
                CoverImage(track, decodeSize = 52.dp, modifier = Modifier.size(52.dp), cornerRadius = 8.dp)
                Column(Modifier.weight(1f)) {
                    Text(
                        track.title,
                        style = MaterialTheme.typography.titleMedium,
                        color = MaterialTheme.colorScheme.onSurface,
                        maxLines = 2,
                        overflow = TextOverflow.Ellipsis,
                        modifier = Modifier.padding(start = 12.dp).semantics { heading() },
                    )
                    val artist = track.artist.trim()
                    val length = if (track.durationMs > 0) formatTime(track.durationMs) else ""
                    val opens = inLibrary && artist.isNotEmpty()
                    val details = listOf(artist, length).filter { it.isNotEmpty() }.joinToString(" · ")
                    if (details.isNotEmpty()) {
                        val goToArtist = stringResource(R.string.menu_go_artist)
                        Text(
                            details,
                            style = MaterialTheme.typography.bodyMedium,
                            color = if (opens) MaterialTheme.colorScheme.primary else MaterialTheme.colorScheme.onSurfaceVariant,
                            maxLines = 1,
                            overflow = TextOverflow.Ellipsis,
                            modifier = Modifier
                                .clip(RoundedCornerShape(8.dp))
                                .then(if (opens) Modifier.clickable(onClickLabel = goToArtist, role = Role.Button) { onAction(SongAction.OpenArtist) } else Modifier)
                                .padding(horizontal = 12.dp, vertical = 6.dp),
                        )
                    }
                }
                IconToggleButton(checked = loved, onCheckedChange = { onLove() }) {
                    Icon(
                        if (loved) AppIcons.Heart else AppIcons.HeartOutline,
                        contentDescription = stringResource(if (loved) R.string.unlove else R.string.love),
                        tint = if (loved) Color(0xFFFF2D55) else MaterialTheme.colorScheme.onSurface,
                    )
                }
            }
            QuickButtons(
                Triple(AppIcons.PlaylistPlay, stringResource(R.string.queue_play_next)) { onAction(SongAction.PlayNext) },
                Triple(AppIcons.QueueMusic, stringResource(R.string.queue_add)) { onAction(SongAction.AddToQueue) },
                Triple(AppIcons.PlaylistAdd, stringResource(R.string.playlist_add_to_title)) { onAction(SongAction.AddToPlaylist) },
            )
            Column(Modifier.weight(1f, fill = false).verticalScroll(rememberScrollState()).padding(bottom = 12.dp)) {
                MenuGroup {
                    if (inLibrary && track.album.isNotBlank()) {
                        MenuRow(AppIcons.Album, stringResource(R.string.menu_go_album)) { onAction(SongAction.OpenAlbum) }
                        MenuDivider()
                    }
                    MenuRow(AppIcons.Share, stringResource(R.string.menu_share)) { onAction(SongAction.Share) }
                    MenuDivider()
                    MenuRow(AppIcons.Edit, stringResource(R.string.menu_edit), expanded = editing) { editing = !editing }
                    AnimatedVisibility(editing) {
                        Column {
                            MenuDivider()
                            MenuRow(AppIcons.Tag, stringResource(R.string.tags_edit), inset = true) { onAction(SongAction.EditTags) }
                            MenuDivider()
                            MenuRow(AppIcons.Image, stringResource(R.string.cover_change), inset = true) { onAction(SongAction.ChangeCover) }
                            MenuDivider()
                            MenuRow(AppIcons.Cut, stringResource(R.string.editor_open), inset = true) { onAction(SongAction.EditSong) }
                            MenuDivider()
                            MenuRow(AppIcons.BellOutline, stringResource(R.string.ringtone_set), inset = true) { onAction(SongAction.Ringtone) }
                        }
                    }
                }
                Spacer(Modifier.height(12.dp))
                MenuGroup {
                    if (folder != null) {
                        MenuRow(AppIcons.Hide, stringResource(R.string.folder_hide, folder)) { onAction(SongAction.HideFolder) }
                        MenuDivider()
                    }
                    MenuRow(AppIcons.Delete, stringResource(R.string.delete_song), destructive = true) { onAction(SongAction.Delete) }
                }
            }
        }
    }
}

/** The same for an album, artist or playlist: what can be done with all its songs. */
@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun GroupMenuSheet(title: String, tracks: List<Track>, onAction: (SongAction) -> Unit, onDismiss: () -> Unit) {
    ModalBottomSheet(onDismissRequest = onDismiss, sheetState = rememberModalBottomSheetState(skipPartiallyExpanded = true)) {
        Column(Modifier.navigationBarsPadding().verticalScroll(rememberScrollState())) {
            Row(Modifier.padding(horizontal = 16.dp), verticalAlignment = Alignment.CenterVertically) {
                CoverImage(tracks.first(), decodeSize = 52.dp, modifier = Modifier.size(52.dp), cornerRadius = 8.dp)
                Column(Modifier.padding(start = 12.dp)) {
                    Text(
                        title,
                        style = MaterialTheme.typography.titleMedium,
                        color = MaterialTheme.colorScheme.onSurface,
                        maxLines = 2,
                        overflow = TextOverflow.Ellipsis,
                        modifier = Modifier.semantics { heading() },
                    )
                    Text(
                        pluralStringResource(R.plurals.song_count, tracks.size, tracks.size),
                        style = MaterialTheme.typography.bodyMedium,
                        color = MaterialTheme.colorScheme.onSurfaceVariant,
                    )
                }
            }
            QuickButtons(
                Triple(AppIcons.PlaylistPlay, stringResource(R.string.queue_play_next)) { onAction(SongAction.PlayNext) },
                Triple(AppIcons.QueueMusic, stringResource(R.string.queue_add)) { onAction(SongAction.AddToQueue) },
            )
        }
    }
}

/** Side by side and equally tall, however long their texts are. */
@Composable
private fun QuickButtons(vararg buttons: Triple<ImageVector, String, () -> Unit>) {
    Row(
        Modifier.fillMaxWidth().padding(horizontal = 16.dp, vertical = 12.dp).height(IntrinsicSize.Min),
        horizontalArrangement = Arrangement.spacedBy(8.dp),
    ) {
        buttons.forEach { (icon, label, onClick) ->
            Surface(
                onClick = onClick,
                shape = RoundedCornerShape(12.dp),
                color = MaterialTheme.colorScheme.surfaceContainerHighest,
                modifier = Modifier.weight(1f).fillMaxHeight().heightIn(min = 72.dp).semantics { role = Role.Button },
            ) {
                Column(
                    Modifier.padding(horizontal = 6.dp, vertical = 10.dp),
                    horizontalAlignment = Alignment.CenterHorizontally,
                    verticalArrangement = Arrangement.Center,
                ) {
                    Icon(icon, contentDescription = null, tint = MaterialTheme.colorScheme.primary)
                    Text(
                        label,
                        style = MaterialTheme.typography.labelMedium,
                        textAlign = TextAlign.Center,
                        maxLines = 2,
                        overflow = TextOverflow.Ellipsis,
                        modifier = Modifier.padding(top = 4.dp),
                    )
                }
            }
        }
    }
}

@Composable
private fun MenuGroup(rows: @Composable () -> Unit) {
    Surface(
        shape = RoundedCornerShape(12.dp),
        color = MaterialTheme.colorScheme.surfaceContainerHighest,
        modifier = Modifier.fillMaxWidth().padding(horizontal = 16.dp),
    ) { Column { rows() } }
}

@Composable
private fun MenuDivider() = HorizontalDivider(thickness = 0.5.dp, color = MaterialTheme.colorScheme.outlineVariant)

/** [expanded]: the row opens more rows below it, and says whether they're open. */
@Composable
private fun MenuRow(
    icon: ImageVector,
    text: String,
    destructive: Boolean = false,
    inset: Boolean = false,
    expanded: Boolean? = null,
    onClick: () -> Unit,
) {
    val color = if (destructive) MaterialTheme.colorScheme.error else MaterialTheme.colorScheme.onSurface
    val state = expanded?.let { stringResource(if (it) R.string.menu_expanded else R.string.menu_collapsed) }
    Row(
        Modifier
            .fillMaxWidth()
            .clickable(role = Role.Button, onClick = onClick)
            .semantics { if (state != null) stateDescription = state }
            .heightIn(min = 48.dp)
            .padding(start = if (inset) 32.dp else 16.dp, end = 16.dp, top = 8.dp, bottom = 8.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        Icon(icon, contentDescription = null, tint = if (destructive) color else MaterialTheme.colorScheme.onSurfaceVariant, modifier = Modifier.size(22.dp))
        Spacer(Modifier.width(14.dp))
        Text(text, color = color, maxLines = 2, overflow = TextOverflow.Ellipsis, modifier = Modifier.weight(1f))
        if (expanded != null) {
            val turn by animateFloatAsState(if (expanded) 180f else 0f, label = "edit rows")
            Icon(AppIcons.ExpandMore, contentDescription = null, tint = MaterialTheme.colorScheme.onSurfaceVariant, modifier = Modifier.rotate(turn))
        }
    }
}

/** Hands the song's file to the app picked in Android's share sheet. False when that isn't possible. */
fun shareSong(context: Context, track: Track): Boolean = try {
    val uri = Uri.parse(track.uri)
    val send = Intent(Intent.ACTION_SEND)
        .setType(context.contentResolver.getType(uri) ?: "audio/*")
        .putExtra(Intent.EXTRA_STREAM, uri)
        .putExtra(Intent.EXTRA_TITLE, track.title)
        .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
    send.clipData = ClipData.newRawUri(null, uri) // the chosen app may then read this one file
    context.startActivity(Intent.createChooser(send, track.title))
    true
} catch (e: Exception) {
    false
}
