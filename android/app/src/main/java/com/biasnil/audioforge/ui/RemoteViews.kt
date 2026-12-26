package com.biasnil.audioforge.ui

import android.graphics.Bitmap
import android.graphics.BitmapFactory
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.systemBarsPadding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.selection.selectable
import androidx.compose.foundation.selection.selectableGroup
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.FilledIconButton
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.ModalBottomSheet
import androidx.compose.material3.RadioButton
import androidx.compose.material3.Slider
import androidx.compose.material3.SnackbarHostState
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.material3.rememberModalBottomSheetState
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.State
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.produceState
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.runtime.staticCompositionLocalOf
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.LiveRegionMode
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.liveRegion
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.semantics.stateDescription
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.min
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.compose.LocalLifecycleOwner
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import androidx.lifecycle.repeatOnLifecycle
import com.biasnil.audioforge.R
import com.biasnil.audioforge.data.formatTime
import com.biasnil.audioforge.sync.PlayOn
import com.biasnil.audioforge.sync.RemoteNotice
import com.biasnil.audioforge.sync.RemotePlayer
import com.biasnil.audioforge.sync.SyncFeature
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import kotlin.math.roundToInt

/** Sync, while a device is paired; null otherwise, and then nothing of it was made. */
val LocalPairedSync = staticCompositionLocalOf<SyncFeature?> { null }

/** For [LocalPairedSync]. Looks again when [recheck] changes: a device may have been paired on the Sync page. */
@Composable
fun rememberPairedSync(recheck: Any?): SyncFeature? {
    val container = LocalAppContainer.current
    val sync by produceState<SyncFeature?>(null, container, recheck) {
        if (value == null && withContext(Dispatchers.IO) { container.syncPaired() }) value = container.sync
    }
    val none = remember { MutableStateFlow<String?>(null) }
    val name by (sync?.link?.pairedName ?: none).collectAsState()
    return sync?.takeIf { name != null }
}

@Composable
private fun pairedDeviceName(sync: SyncFeature): String {
    val name by sync.link.pairedName.collectAsStateWithLifecycle()
    return plainText(name.orEmpty()).ifEmpty { stringResource(R.string.sync_other_device) }
}

/** The other device when the music plays only there; Now Playing then shows its player. */
@Composable
fun playsOnOther(): SyncFeature? {
    val sync = LocalPairedSync.current ?: return null
    val playOn by sync.remote.playOn.collectAsStateWithLifecycle()
    return sync.takeIf { playOn == PlayOn.There }
}

/** Now Playing's "Play on" button, only there when a device is paired. */
@Composable
fun PlayOnButton() {
    val sync = LocalPairedSync.current ?: return
    val playOn by sync.remote.playOn.collectAsStateWithLifecycle()
    var open by rememberSaveable { mutableStateOf(false) }
    val where = playOnName(playOn, pairedDeviceName(sync))
    IconButton(onClick = { open = true }) {
        Icon(
            AppIcons.Devices,
            contentDescription = stringResource(R.string.sync_play_on_now, where),
            tint = if (playOn == PlayOn.Here) MaterialTheme.colorScheme.onSurface else MaterialTheme.colorScheme.primary,
        )
    }
    if (open) PlayOnSheet(sync, onClose = { open = false })
}

@Composable
private fun playOnName(target: PlayOn, device: String): String = when (target) {
    PlayOn.Here -> stringResource(R.string.sync_this_phone)
    PlayOn.There -> device
    PlayOn.Both -> stringResource(R.string.sync_both)
}

@OptIn(ExperimentalMaterial3Api::class)
@Composable
private fun PlayOnSheet(sync: SyncFeature, onClose: () -> Unit) {
    val container = LocalAppContainer.current
    val name = pairedDeviceName(sync)
    val playOn by sync.remote.playOn.collectAsStateWithLifecycle()
    val peer by sync.link.peer.collectAsStateWithLifecycle()
    val player by sync.remote.player.collectAsStateWithLifecycle()
    val state by container.playback.state.collectAsStateWithLifecycle()
    val track = state.current
    val music = track != null && !track.isRadio && !container.library.isPodcast(track.uri) && !container.library.isAudiobook(track.uri)
    ModalBottomSheet(onDismissRequest = onClose, sheetState = rememberModalBottomSheetState(skipPartiallyExpanded = true)) {
        Column(
            Modifier
                .verticalScroll(rememberScrollState())
                .navigationBarsPadding()
                .padding(bottom = 16.dp),
        ) {
            Text(
                stringResource(R.string.sync_play_on),
                style = MaterialTheme.typography.titleLarge,
                modifier = Modifier
                    .padding(horizontal = 24.dp, vertical = 8.dp)
                    .semantics { heading() },
            )
            Column(Modifier.selectableGroup()) {
                PlayOn.entries.forEach { target ->
                    val choice = playOnChoice(target, playOn, peer?.can, music)
                    val enabled = choice == PlayOnChoice.Ok
                    Row(
                        Modifier
                            .fillMaxWidth()
                            .selectable(selected = target == playOn, enabled = enabled, role = Role.RadioButton) {
                                if (target != playOn) sync.remote.setPlayOn(target)
                                onClose()
                            }
                            .heightIn(min = 64.dp)
                            .padding(horizontal = 24.dp, vertical = 8.dp),
                        verticalAlignment = Alignment.CenterVertically,
                    ) {
                        RadioButton(selected = target == playOn, onClick = null, enabled = enabled)
                        Spacer(Modifier.width(16.dp))
                        Column(Modifier.weight(1f)) {
                            Text(
                                playOnName(target, name),
                                style = MaterialTheme.typography.titleMedium,
                                color = if (enabled) MaterialTheme.colorScheme.onSurface else MaterialTheme.colorScheme.onSurfaceVariant,
                            )
                            Text(
                                when (choice) {
                                    PlayOnChoice.Ok -> when (target) {
                                        PlayOn.Here -> stringResource(R.string.sync_play_here_note)
                                        PlayOn.There -> stringResource(R.string.sync_play_there_note, name)
                                        PlayOn.Both -> stringResource(R.string.sync_play_both_note)
                                    }
                                    PlayOnChoice.NotConnected -> stringResource(R.string.sync_not_connected)
                                    PlayOnChoice.MusicOnly -> stringResource(R.string.sync_play_music_only)
                                    PlayOnChoice.NeedsUpdate -> stringResource(R.string.sync_play_needs_update, name)
                                },
                                style = MaterialTheme.typography.bodyMedium,
                                color = MaterialTheme.colorScheme.onSurfaceVariant,
                            )
                        }
                    }
                }
            }
            if (peer == null) {
                TextButton(onClick = sync.pairing::connectNow, modifier = Modifier.padding(horizontal = 12.dp)) {
                    Text(stringResource(R.string.sync_try_again))
                }
            } else if (playOn == PlayOn.Here && player?.title?.isNotBlank() == true) {
                // It plays something of its own: that can be controlled without moving any music.
                Text(
                    stringResource(R.string.sync_playing_on, name),
                    style = MaterialTheme.typography.titleSmall,
                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                    modifier = Modifier.padding(start = 24.dp, end = 24.dp, top = 16.dp, bottom = 8.dp),
                )
                RemotePlayerPanel(sync, name, Modifier.padding(horizontal = 24.dp))
            }
        }
    }
}

/** The mini player while the music plays on the other device. */
@Composable
fun RemoteMiniPlayer(sync: SyncFeature, onOpen: () -> Unit, modifier: Modifier = Modifier) {
    val name = pairedDeviceName(sync)
    val player by sync.remote.player.collectAsStateWithLifecycle()
    val cover by rememberRemoteCover(sync)
    val playing = player?.playing == true
    Surface(
        onClick = onOpen,
        color = MaterialTheme.colorScheme.surfaceContainerHigh,
        shape = RoundedCornerShape(16.dp),
        shadowElevation = 6.dp,
        modifier = modifier
            .fillMaxWidth()
            .padding(horizontal = 10.dp, vertical = 4.dp),
    ) {
        Row(Modifier.padding(start = 8.dp, end = 4.dp, top = 8.dp, bottom = 8.dp), verticalAlignment = Alignment.CenterVertically) {
            RemoteCover(cover, Modifier.size(40.dp))
            Spacer(Modifier.width(12.dp))
            Column(Modifier.weight(1f)) {
                Text(
                    plainText(player?.title.orEmpty()).ifEmpty { stringResource(if (player == null) R.string.sync_not_connected else R.string.sync_nothing_playing) },
                    style = MaterialTheme.typography.bodyMedium, fontWeight = FontWeight.SemiBold, maxLines = 1, overflow = TextOverflow.Ellipsis,
                )
                Text(
                    stringResource(R.string.sync_playing_on, name),
                    style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant, maxLines = 1, overflow = TextOverflow.Ellipsis,
                )
            }
            if (player != null) {
                IconButton(onClick = { if (playing) sync.remote.pause() else sync.remote.play() }) {
                    Icon(if (playing) AppIcons.Pause else AppIcons.Play, contentDescription = stringResource(if (playing) R.string.pause else R.string.play))
                }
                IconButton(onClick = sync.remote::next, enabled = player?.hasNext == true) {
                    Icon(AppIcons.FastForward, contentDescription = stringResource(R.string.next))
                }
            }
        }
    }
}

/** Now Playing while the music plays on the other device: its song and its controls. */
@Composable
fun RemoteNowPlayingScreen(sync: SyncFeature, onBack: () -> Unit) {
    val name = pairedDeviceName(sync)
    val player by sync.remote.player.collectAsStateWithLifecycle()
    BoxWithConstraints(
        Modifier
            .fillMaxSize()
            .background(MaterialTheme.colorScheme.background)
            .systemBarsPadding(),
    ) {
        val cover: Dp = min(min(maxWidth - 56.dp, maxHeight * 0.45f), 340.dp)
        Column(
            Modifier
                .fillMaxSize()
                .verticalScroll(rememberScrollState())
                .padding(horizontal = 28.dp, vertical = 12.dp),
            verticalArrangement = Arrangement.spacedBy(14.dp),
        ) {
            Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
                IconButton(onClick = onBack) { Icon(AppIcons.Back, contentDescription = stringResource(R.string.back)) }
                Text(
                    stringResource(R.string.sync_playing_on, name),
                    style = MaterialTheme.typography.titleSmall,
                    maxLines = 2,
                    overflow = TextOverflow.Ellipsis,
                    modifier = Modifier.weight(1f),
                )
                PlayOnButton()
            }
            if (player == null) {
                StepTitle(stringResource(R.string.sync_not_connected))
                StepText(stringResource(R.string.sync_remote_lost, name))
                MainButton(stringResource(R.string.sync_try_again), sync.pairing::connectNow)
            } else {
                RemotePlayerPanel(sync, name, coverSize = cover)
            }
            OtherButton(stringResource(R.string.sync_play_here), { sync.remote.setPlayOn(PlayOn.Here) })
        }
    }
}

/**
 * The other device's player: what it plays, and its buttons. With
 * [coverSize] the cover stands above, else it's small beside the title.
 */
@Composable
fun RemotePlayerPanel(sync: SyncFeature, name: String, modifier: Modifier = Modifier, coverSize: Dp? = null) {
    val remote = sync.remote
    val state by remote.player.collectAsStateWithLifecycle()
    val player = state ?: return
    val cover by rememberRemoteCover(sync)
    val title = remember(player.title) { plainText(player.title) }.ifEmpty { stringResource(R.string.sync_nothing_playing) }
    val artist = remember(player.artist) { plainText(player.artist) }
    Column(modifier.fillMaxWidth(), verticalArrangement = Arrangement.spacedBy(8.dp)) {
        if (coverSize != null) {
            RemoteCover(cover, Modifier.size(coverSize).align(Alignment.CenterHorizontally))
            Column(Modifier.fillMaxWidth(), horizontalAlignment = Alignment.CenterHorizontally) {
                Text(title, style = MaterialTheme.typography.titleLarge, fontWeight = FontWeight.Bold, maxLines = 2, overflow = TextOverflow.Ellipsis)
                Text(artist, style = MaterialTheme.typography.bodyLarge, color = MaterialTheme.colorScheme.onSurfaceVariant, maxLines = 1, overflow = TextOverflow.Ellipsis)
            }
        } else {
            Row(verticalAlignment = Alignment.CenterVertically) {
                RemoteCover(cover, Modifier.size(56.dp))
                Spacer(Modifier.width(12.dp))
                Column(Modifier.weight(1f)) {
                    Text(title, style = MaterialTheme.typography.titleMedium, maxLines = 2, overflow = TextOverflow.Ellipsis)
                    Text(artist, style = MaterialTheme.typography.bodyMedium, color = MaterialTheme.colorScheme.onSurfaceVariant, maxLines = 1, overflow = TextOverflow.Ellipsis)
                }
            }
        }
        if (player.live) {
            Text(stringResource(R.string.radio_live), style = MaterialTheme.typography.labelLarge)
        } else if (player.durMs > 0) {
            RemoteSeekBar(player, sync.link::clock, remote::seekTo)
        }
        RemoteButtons(sync, player)
        RemoteVolume(player, name, sync.link::clock, remote::setVolume)
    }
}

@Composable
private fun RemoteCover(cover: Bitmap?, modifier: Modifier) {
    Box(
        modifier
            .clip(RoundedCornerShape(10.dp))
            .background(MaterialTheme.colorScheme.surfaceVariant),
        contentAlignment = Alignment.Center,
    ) {
        if (cover != null) {
            val image = remember(cover) { cover.asImageBitmap() }
            Image(image, contentDescription = null, contentScale = ContentScale.Crop, modifier = Modifier.fillMaxSize())
        } else {
            Icon(AppIcons.MusicNote, contentDescription = null, tint = MaterialTheme.colorScheme.onSurfaceVariant.copy(alpha = 0.6f), modifier = Modifier.fillMaxSize(0.4f))
        }
    }
}

@Composable
private fun rememberRemoteCover(sync: SyncFeature): State<Bitmap?> {
    val jpeg by sync.remote.cover.collectAsStateWithLifecycle()
    return produceState<Bitmap?>(null, jpeg) { value = jpeg?.let { withContext(Dispatchers.Default) { decodeCover(it) } } }
}

/** Null for anything that isn't a picture of a sensible size: a small file can unpack to a huge one. */
private fun decodeCover(jpeg: ByteArray): Bitmap? {
    val size = BitmapFactory.Options().apply { inJustDecodeBounds = true }
    BitmapFactory.decodeByteArray(jpeg, 0, jpeg.size, size)
    if (size.outWidth !in 1..1024 || size.outHeight !in 1..1024) return null
    return BitmapFactory.decodeByteArray(jpeg, 0, jpeg.size)
}

/** Its position counted on 4x a second while the screen is on. */
@Composable
private fun rememberRemotePosition(player: RemotePlayer, clock: () -> Long): State<Long> {
    val owner = LocalLifecycleOwner.current
    return produceState(remotePositionMs(player, clock()), player, owner) {
        value = remotePositionMs(player, clock())
        if (player.playing) owner.repeatOnLifecycle(Lifecycle.State.STARTED) {
            while (true) {
                value = remotePositionMs(player, clock())
                delay(250)
            }
        }
    }
}

@Composable
private fun RemoteSeekBar(player: RemotePlayer, clock: () -> Long, onSeek: (Long) -> Unit) {
    val position by rememberRemotePosition(player, clock)
    var dragged by remember { mutableStateOf<Float?>(null) }
    // Where it was let go, until the other device says where it is: the thumb mustn't jump back in between.
    var sought by remember(player) { mutableStateOf<Float?>(null) }
    LaunchedEffect(sought) {
        if (sought != null) {
            delay(3_000)
            sought = null
        }
    }
    val duration = player.durMs.toFloat()
    val shown = (dragged ?: sought)?.toLong() ?: position
    val label = stringResource(R.string.sync_position)
    val spoken = formatTime(shown) + " / " + formatTime(player.durMs)
    Column {
        Slider(
            value = shown.toFloat().coerceIn(0f, duration),
            onValueChange = { dragged = it },
            onValueChangeFinished = {
                dragged?.let {
                    sought = it
                    onSeek(it.toLong())
                }
                dragged = null
            },
            valueRange = 0f..duration,
            modifier = Modifier.semantics {
                contentDescription = label
                stateDescription = spoken
            },
        )
        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween) {
            Text(formatTime(shown), style = MaterialTheme.typography.labelMedium, color = MaterialTheme.colorScheme.onSurfaceVariant)
            Text(formatTime(player.durMs), style = MaterialTheme.typography.labelMedium, color = MaterialTheme.colorScheme.onSurfaceVariant)
        }
    }
}

@Composable
private fun RemoteButtons(sync: SyncFeature, player: RemotePlayer) {
    val remote = sync.remote
    val muted = MaterialTheme.colorScheme.onSurfaceVariant
    val accent = MaterialTheme.colorScheme.primary
    Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween, verticalAlignment = Alignment.CenterVertically) {
        val shuffle = stringResource(
            when (player.shuffle) {
                "random" -> R.string.shuffle_random
                "smart" -> R.string.shuffle_smart
                else -> R.string.mode_off
            }
        )
        IconButton(onClick = { remote.setShuffle(nextShuffle(player.shuffle)) }) {
            Icon(
                if (player.shuffle == "smart") AppIcons.Sparkle else AppIcons.Shuffle,
                contentDescription = stringResource(R.string.shuffle) + ": " + shuffle,
                tint = if (player.shuffle == "off") muted else accent,
            )
        }
        IconButton(onClick = remote::previous, enabled = player.hasPrevious) {
            Icon(AppIcons.FastRewind, contentDescription = stringResource(R.string.previous), modifier = Modifier.size(32.dp))
        }
        // Says what it does, never a toggle: a late tap mustn't do the opposite.
        FilledIconButton(onClick = if (player.playing) remote::pause else remote::play, modifier = Modifier.size(64.dp)) {
            Icon(
                if (player.playing) AppIcons.Pause else AppIcons.Play,
                contentDescription = stringResource(if (player.playing) R.string.pause else R.string.play),
                modifier = Modifier.size(36.dp),
            )
        }
        IconButton(onClick = remote::next, enabled = player.hasNext) {
            Icon(AppIcons.FastForward, contentDescription = stringResource(R.string.next), modifier = Modifier.size(32.dp))
        }
        val repeat = stringResource(
            when (player.repeat) {
                "all" -> R.string.repeat_all
                "one" -> R.string.repeat_one
                else -> R.string.mode_off
            }
        )
        IconButton(onClick = { remote.setRepeat(nextRepeat(player.repeat)) }) {
            Icon(
                if (player.repeat == "one") AppIcons.RepeatOne else AppIcons.Repeat,
                contentDescription = stringResource(R.string.repeat) + ": " + repeat,
                tint = if (player.repeat == "off") muted else accent,
            )
        }
    }
}

/** Its volume, to 100 only: a boost set over there shows in the number, but can't be turned up from here. */
@Composable
private fun RemoteVolume(player: RemotePlayer, name: String, clock: () -> Long, onVolume: (Int) -> Unit) {
    var dragged by remember { mutableStateOf<Float?>(null) }
    var chosen by remember(player.volume) { mutableStateOf<Float?>(null) }
    LaunchedEffect(chosen) {
        if (chosen != null) {
            delay(3_000)
            chosen = null
        }
    }
    val limit = remember { SendLimit() }
    val shown = (dragged ?: chosen)?.roundToInt() ?: player.volume.coerceIn(0, 200)
    val label = stringResource(R.string.sync_volume_of, name)
    Row(verticalAlignment = Alignment.CenterVertically) {
        Icon(AppIcons.Speaker, contentDescription = null, tint = MaterialTheme.colorScheme.onSurfaceVariant, modifier = Modifier.size(18.dp))
        Spacer(Modifier.width(10.dp))
        Slider(
            value = shown.coerceAtMost(100).toFloat(),
            onValueChange = {
                dragged = it
                if (limit.allow(clock())) onVolume(it.roundToInt())
            },
            onValueChangeFinished = {
                dragged?.let {
                    chosen = it
                    onVolume(it.roundToInt())
                }
                dragged = null
            },
            valueRange = 0f..100f,
            modifier = Modifier
                .weight(1f)
                .semantics {
                    contentDescription = label
                    stateDescription = "$shown%"
                },
        )
        Spacer(Modifier.width(10.dp))
        Text("$shown%", style = MaterialTheme.typography.labelMedium, color = MaterialTheme.colorScheme.onSurfaceVariant)
    }
}

/**
 * What the other device's player has to say, wherever the user is in the
 * app: a line at the top, or the question whether to copy a missing song.
 */
@Composable
fun RemoteNotices(sync: SyncFeature, snackbar: SnackbarHostState) {
    val context = LocalContext.current
    val owner = LocalLifecycleOwner.current
    val name by rememberUpdatedState(pairedDeviceName(sync))
    val notice by sync.remote.notices.collectAsStateWithLifecycle()
    val scope = rememberCoroutineScope()
    LaunchedEffect(sync, owner) {
        owner.repeatOnLifecycle(Lifecycle.State.STARTED) {
            sync.remote.notices.collect { said ->
                val text = when (said) {
                    is RemoteNotice.OnlyHere -> if (said.here) context.getString(R.string.sync_only_here, name, plainText(said.title))
                        else context.getString(R.string.sync_only_there, name, plainText(said.title))
                    RemoteNotice.NotAllowed -> context.getString(R.string.sync_not_allowed, name)
                    RemoteNotice.DidNotWork -> context.getString(R.string.sync_did_not_work)
                    is RemoteNotice.SongMissing, null -> return@collect
                }
                sync.remote.noticeShown() // before showing it, so that the next one isn't taken away unseen
                snackbar.showSnackbar(text)
            }
        }
    }
    (notice as? RemoteNotice.SongMissing)?.let { missing ->
        AlertDialog(
            onDismissRequest = sync.remote::noticeShown,
            title = { Text(stringResource(R.string.sync_song_missing, name)) },
            text = {
                Text(
                    stringResource(R.string.sync_song_missing_text, plainText(missing.title)),
                    Modifier
                        .verticalScroll(rememberScrollState())
                        .semantics { liveRegion = LiveRegionMode.Polite },
                )
            },
            confirmButton = {
                TextButton(onClick = {
                    sync.remote.copyAndPlay()
                    sync.remote.noticeShown()
                    scope.launch { snackbar.showSnackbar(context.getString(R.string.sync_copying)) }
                }) { Text(stringResource(R.string.sync_copy_and_play)) }
            },
            dismissButton = { TextButton(onClick = sync.remote::noticeShown) { Text(stringResource(R.string.cancel)) } },
        )
    }
}
