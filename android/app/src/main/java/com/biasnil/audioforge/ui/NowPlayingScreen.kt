package com.biasnil.audioforge.ui

import android.graphics.Bitmap
import androidx.compose.foundation.layout.ColumnScope
import com.biasnil.audioforge.data.Track

import androidx.compose.foundation.ExperimentalFoundationApi
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.basicMarquee
import androidx.compose.foundation.clickable
import androidx.compose.foundation.combinedClickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.systemBarsPadding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Slider
import androidx.compose.material3.SliderDefaults
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.draw.blur
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.shadow
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.min
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import com.biasnil.audioforge.R
import com.biasnil.audioforge.data.AppSettings
import com.biasnil.audioforge.data.formatTime
import com.biasnil.audioforge.lyrics.LyricsState
import com.biasnil.audioforge.playback.PlaybackState
import com.biasnil.audioforge.playback.RepeatMode
import com.biasnil.audioforge.playback.ShuffleMode
import com.biasnil.audioforge.ui.theme.DusktuneTheme
import com.biasnil.audioforge.ui.theme.isDark
import com.biasnil.audioforge.ui.theme.themeStyle
import kotlin.math.roundToInt

/**
 * The full-screen player, laid out like the iOS app's (long-press the cover for the song menu).
 * The background is the blurred cover tinted with its colour, or the song's video wallpaper;
 * the controls take the cover's colour.
 */
@Composable
fun NowPlayingScreen(onBack: () -> Unit, onOpenPage: (Page) -> Unit) {
    // The music plays on the paired device: that player instead of this phone's paused one.
    val playsThere = playsOnOther()
    if (playsThere != null) {
        RemoteNowPlayingScreen(playsThere, onBack)
        return
    }
    val container = LocalAppContainer.current
    val state by container.playback.state.collectAsStateWithLifecycle()
    val settings by container.store.settings.collectAsStateWithLifecycle()
    val track = state.current
    if (track == null) {
        LaunchedEffect(Unit) { onBack() }
        return
    }

    val cover by rememberCoverArt(track, decodeSize = 300.dp)
    val themeColor = remember(cover) { cover?.themeColor() }

    DusktuneTheme(darkTheme = isDark(settings.appearance), style = settings.themeStyle, accent = themeColor) {
        Box(
            Modifier
                .fillMaxSize()
                .background(MaterialTheme.colorScheme.background)
        ) {
            NowPlayingBackground(track, settings, cover, themeColor)
            NowPlayingContent(track, state, cover, themeColor, onBack, onOpenPage)
        }
    }
}

@Composable
private fun NowPlayingBackground(track: Track, settings: AppSettings, cover: Bitmap?, themeColor: Color?) {
    val wallpapers = LocalAppContainer.current.wallpapers
    // Live video wallpaper: the song's own video, else the global one (see WallpaperRepository).
    val videoUri = if (settings.videoWallpaperEnabled) wallpapers.resolveVideoFor(track.uri, settings) else null
    var videoFailed by remember(videoUri) { mutableStateOf(false) }

    if (videoUri != null && !videoFailed) {
        VideoWallpaper(
            videoUri = videoUri,
            opacity = settings.videoWallpaperOpacityPercent / 100f,
            onFailed = { videoFailed = true },
            modifier = Modifier.fillMaxSize(),
        )
        Box(
            Modifier
                .fillMaxSize()
                .background(MaterialTheme.colorScheme.background.copy(alpha = 0.35f))
        )
    } else {
        BlurredCover(cover, themeColor)
    }
}

@Composable
private fun BlurredCover(cover: Bitmap?, themeColor: Color?) {
    cover?.let { bitmap ->
        val image = remember(bitmap) { bitmap.asImageBitmap() }
        Image(
            bitmap = image,
            contentDescription = null,
            contentScale = ContentScale.Crop,
            modifier = Modifier
                .fillMaxSize()
                .blur(48.dp)
                .alpha(0.35f),
        )
    }
    if (themeColor != null) {
        Box(
            Modifier
                .fillMaxSize()
                .background(Brush.verticalGradient(listOf(themeColor.copy(alpha = 0.35f), Color.Transparent)))
        )
    }
}

@Composable
private fun NowPlayingContent(
    track: Track,
    state: PlaybackState,
    cover: Bitmap?,
    themeColor: Color?,
    onBack: () -> Unit,
    onOpenPage: (Page) -> Unit,
) {
    val container = LocalAppContainer.current
    val playback = container.playback
    val lyrics by container.lyrics.state.collectAsStateWithLifecycle()
    val position by rememberPlaybackPositionMs()
    var showLyrics by rememberSaveable { mutableStateOf(false) }
    var showVisualizer by rememberSaveable { mutableStateOf(false) }
    val lyricsAvailable = lyrics is LyricsState.Plain || lyrics is LyricsState.Synced
    val lyricsMode = showLyrics && lyricsAvailable

    Column(
        modifier = Modifier
            .fillMaxSize()
            .systemBarsPadding()
            .padding(horizontal = 28.dp, vertical = 12.dp),
        verticalArrangement = Arrangement.spacedBy(14.dp),
    ) {
        TopBar(
            track = track,
            onBack = onBack,
            onUpNext = { onOpenPage(Page.UpNext) },
            onFullLyrics = if (lyricsMode) ({ onOpenPage(Page.FullLyrics) }) else null,
        )
        if (lyricsMode) {
            TitleAndLyrics(track, state.liveTitle, lyrics, position, onSeek = playback::seekTo)
        } else {
            CoverAndTitle(track, state.liveTitle, cover, themeColor, showVisualizer)
        }

        if (track.isRadio) LiveBadge() else ProgressBar(state, position, onSeek = playback::seekTo)
        if (state.isLongTrack && !track.isRadio) SkipButtons(onSkip = playback::skipBy)
        if (container.library.isAudiobook(track.uri)) BookBar(track, position, onOpenPage)
        Controls(state, playback::cycleShuffleMode, playback::previous, playback::togglePlayPause, playback::next, playback::cycleRepeatMode)
        VolumeRow(state.volumePercent, playback::setVolume, playback::saveVolume)
        NowPlayingExtras(
            state = state,
            playback = playback,
            live = track.isRadio,
            lyrics = when {
                lyricsMode -> LyricsButtonState.Showing
                lyricsAvailable -> LyricsButtonState.Available
                lyrics == LyricsState.Loading -> LyricsButtonState.Loading
                else -> LyricsButtonState.Unavailable
            },
            onToggleLyrics = { showLyrics = !showLyrics },
            visualizerOn = showVisualizer,
            onToggleVisualizer = { showVisualizer = !showVisualizer },
        )
    }
}

@Composable
private fun ColumnScope.TitleAndLyrics(
    track: Track,
    liveTitle: String?,
    lyrics: LyricsState,
    position: Long,
    onSeek: (Long) -> Unit,
) {
    val stats by LocalAppContainer.current.songData.stats.collectAsStateWithLifecycle()
    Row(verticalAlignment = Alignment.CenterVertically) {
        CoverImage(track, decodeSize = 56.dp, modifier = Modifier.size(56.dp))
        Spacer(Modifier.width(12.dp))
        val (title, subtitle) = nowPlayingText(track, liveTitle)
        TitleBlock(title, subtitle, large = false, modifier = Modifier.weight(1f))
    }
    LyricsContent(
        lyrics = lyrics,
        positionMs = position,
        offsetMs = stats[track.uri]?.lyricsOffsetMs ?: 0L,
        onSeek = onSeek,
        modifier = Modifier
            .fillMaxWidth()
            .weight(1f),
    )
}

@OptIn(ExperimentalFoundationApi::class) // combinedClickable on older Compose versions
@Composable
private fun ColumnScope.CoverAndTitle(
    track: Track,
    liveTitle: String?,
    cover: Bitmap?,
    themeColor: Color?,
    showVisualizer: Boolean,
) {
    val trackActions = LocalTrackActions.current
    BoxWithConstraints(
        modifier = Modifier
            .fillMaxWidth()
            .weight(1f),
        contentAlignment = Alignment.Center,
    ) {
        val side: Dp = min(min(maxWidth, maxHeight), 340.dp)
        if (showVisualizer) {
            NowPlayingVisualizer(track, themeColor ?: MaterialTheme.colorScheme.primary, cover, Modifier.size(side))
        } else {
            CoverImage(
                track = track,
                decodeSize = 300.dp,
                cornerRadius = 10.dp,
                modifier = Modifier
                    .size(side)
                    .shadow(24.dp, RoundedCornerShape(10.dp), spotColor = themeColor ?: Color.Black)
                    .combinedClickable(onClick = {}, onLongClick = { if (!track.isRadio) trackActions.showMenu(track) }),
            )
        }
    }
    val (title, subtitle) = nowPlayingText(track, liveTitle)
    TitleBlock(title, subtitle, large = true, modifier = Modifier.fillMaxWidth())
}

/** Back and Love on the left; full-screen lyrics (in lyrics mode) and Up next on the right. */
@Composable
private fun TopBar(
    track: Track,
    onBack: () -> Unit,
    onUpNext: () -> Unit,
    onFullLyrics: (() -> Unit)?,
) {
    Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
        IconButton(onClick = onBack) {
            Icon(AppIcons.Back, contentDescription = stringResource(R.string.back))
        }
        LoveButton(track)
        Spacer(Modifier.weight(1f))
        if (onFullLyrics != null) {
            IconButton(onClick = onFullLyrics) {
                Icon(AppIcons.Fullscreen, contentDescription = stringResource(R.string.lyrics_full_screen))
            }
        }
        PlayOnButton()
        IconButton(onClick = onUpNext) {
            Icon(AppIcons.ListBullet, contentDescription = stringResource(R.string.up_next))
        }
    }
}

/** The song's heart; a station's is its place in the Radio tab's Favorites. */
@Composable
private fun LoveButton(track: Track) {
    val container = LocalAppContainer.current
    val stats by container.songData.stats.collectAsStateWithLifecycle()
    val radioFavorites by container.radio.favoriteIds.collectAsStateWithLifecycle()
    val station = track.station
    val loved = if (station != null) station.uuid in radioFavorites else stats[track.uri]?.favorite == true
    IconButton(
        onClick = {
            if (station != null) container.radio.toggleFavorite(station) else container.songData.toggleFavorite(track.uri)
        },
    ) {
        Icon(
            imageVector = if (loved) AppIcons.Heart else AppIcons.HeartOutline,
            contentDescription = stringResource(if (loved) R.string.unlove else R.string.love),
            tint = if (loved) Color(0xFFFF2D55) else MaterialTheme.colorScheme.onSurfaceVariant,
        )
    }
}

@OptIn(ExperimentalFoundationApi::class)
@Composable
private fun TitleBlock(title: String, artist: String, large: Boolean, modifier: Modifier = Modifier) {
    Column(modifier, horizontalAlignment = if (large) Alignment.CenterHorizontally else Alignment.Start) {
        // Long titles scroll instead of wrapping (the desktop's title marquee).
        Text(
            text = title,
            style = if (large) MaterialTheme.typography.titleLarge else MaterialTheme.typography.titleMedium,
            fontWeight = FontWeight.Bold,
            maxLines = 1,
            modifier = Modifier.basicMarquee(),
        )
        Text(
            text = artist.ifEmpty { stringResource(R.string.unknown_artist) },
            style = if (large) MaterialTheme.typography.bodyLarge else MaterialTheme.typography.bodyMedium,
            color = MaterialTheme.colorScheme.onSurfaceVariant,
            maxLines = 1,
        )
    }
}

/** Radio in place of the seek bar: a live stream has no position to show. */
@Composable
private fun LiveBadge() {
    Box(Modifier.fillMaxWidth().height(48.dp), contentAlignment = Alignment.Center) {
        Text(
            text = stringResource(R.string.radio_live_badge),
            style = MaterialTheme.typography.labelLarge,
            fontWeight = FontWeight.Bold,
            color = Color.White,
            modifier = Modifier
                .clip(RoundedCornerShape(50))
                .background(Color(0xFFE53935))
                .padding(horizontal = 12.dp, vertical = 4.dp),
        )
    }
}

/** Seek bar with elapsed and "-remaining" times; it seeks once, when you let go. */
@Composable
private fun ProgressBar(state: PlaybackState, position: Long, onSeek: (Long) -> Unit) {
    var dragPositionMs by remember { mutableStateOf<Float?>(null) }
    val shown = dragPositionMs?.toLong() ?: position
    val duration = state.durationMs.toFloat().coerceAtLeast(1f)
    Column {
        Slider(
            value = shown.toFloat().coerceIn(0f, duration),
            onValueChange = { dragPositionMs = it },
            onValueChangeFinished = {
                dragPositionMs?.let { onSeek(it.toLong()) }
                dragPositionMs = null
            },
            valueRange = 0f..duration,
            colors = SliderDefaults.colors(
                thumbColor = Color.White,
                activeTrackColor = MaterialTheme.colorScheme.primary,
                inactiveTrackColor = MaterialTheme.colorScheme.onSurface.copy(alpha = 0.2f),
            ),
            modifier = Modifier.height(28.dp),
        )
        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween) {
            Text(formatTime(shown), style = MaterialTheme.typography.labelMedium, color = MaterialTheme.colorScheme.onSurfaceVariant)
            Text(
                "-" + formatTime((state.durationMs - shown).coerceAtLeast(0)),
                style = MaterialTheme.typography.labelMedium,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
            )
        }
    }
}

/** ±15 s for long tracks (audiobooks, mixes). */
@Composable
private fun SkipButtons(onSkip: (Long) -> Unit) {
    Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(48.dp, Alignment.CenterHorizontally)) {
        SkipButton(AppIcons.Replay, stringResource(R.string.back_15)) { onSkip(-15_000) }
        SkipButton(AppIcons.Forward, stringResource(R.string.forward_15)) { onSkip(15_000) }
    }
}

@Composable
private fun SkipButton(icon: ImageVector, description: String, onClick: () -> Unit) {
    IconButton(onClick = onClick) {
        Box(contentAlignment = Alignment.Center) {
            Icon(icon, contentDescription = description, modifier = Modifier.size(32.dp))
            Text("15", style = MaterialTheme.typography.labelSmall, fontWeight = FontWeight.Bold, modifier = Modifier.padding(top = 4.dp))
        }
    }
}

@Composable
private fun Controls(
    state: PlaybackState,
    onShuffle: () -> Unit,
    onPrevious: () -> Unit,
    onPlayPause: () -> Unit,
    onNext: () -> Unit,
    onRepeat: () -> Unit,
) {
    Row(
        modifier = Modifier.fillMaxWidth(),
        horizontalArrangement = Arrangement.SpaceBetween,
        verticalAlignment = Alignment.CenterVertically,
    ) {
        ShuffleButton(state.shuffleMode, onShuffle)
        IconButton(onClick = onPrevious, modifier = Modifier.size(56.dp)) {
            Icon(AppIcons.FastRewind, stringResource(R.string.previous), Modifier.size(40.dp))
        }
        PlayPauseButton(state.isPlaying, onPlayPause)
        IconButton(onClick = onNext, modifier = Modifier.size(56.dp)) {
            Icon(AppIcons.FastForward, stringResource(R.string.next), Modifier.size(40.dp))
        }
        RepeatButton(state.repeatMode, onRepeat)
    }
}

@Composable
private fun ShuffleButton(mode: ShuffleMode, onClick: () -> Unit) {
    val label = stringResource(
        when (mode) {
            ShuffleMode.Off -> R.string.mode_off
            ShuffleMode.Random -> R.string.shuffle_random
            ShuffleMode.Smart -> R.string.shuffle_smart
        }
    )
    Column(
        modifier = Modifier
            .clip(RoundedCornerShape(8.dp))
            .clickable(onClick = onClick)
            .padding(4.dp),
        horizontalAlignment = Alignment.CenterHorizontally,
    ) {
        val color = modeColor(on = mode != ShuffleMode.Off)
        Icon(AppIcons.Shuffle, contentDescription = stringResource(R.string.shuffle) + ": " + label, tint = color)
        Text(label, style = MaterialTheme.typography.labelSmall, color = color)
    }
}

/** White circle with a dark symbol, like play.circle.fill. */
@Composable
private fun PlayPauseButton(isPlaying: Boolean, onClick: () -> Unit) {
    Box(
        modifier = Modifier
            .size(72.dp)
            .clip(CircleShape)
            .background(MaterialTheme.colorScheme.onSurface)
            .clickable(onClick = onClick),
        contentAlignment = Alignment.Center,
    ) {
        Icon(
            imageVector = if (isPlaying) AppIcons.Pause else AppIcons.Play,
            contentDescription = stringResource(if (isPlaying) R.string.pause else R.string.play),
            tint = MaterialTheme.colorScheme.background,
            modifier = Modifier.size(40.dp),
        )
    }
}

@Composable
private fun RepeatButton(mode: RepeatMode, onClick: () -> Unit) {
    val label = stringResource(
        when (mode) {
            RepeatMode.Off -> R.string.mode_off
            RepeatMode.All -> R.string.repeat_all
            RepeatMode.One -> R.string.repeat_one
        }
    )
    IconButton(onClick = onClick) {
        Icon(
            imageVector = if (mode == RepeatMode.One) AppIcons.RepeatOne else AppIcons.Repeat,
            contentDescription = stringResource(R.string.repeat) + ": " + label,
            tint = modeColor(on = mode != RepeatMode.Off),
        )
    }
}

@Composable
private fun modeColor(on: Boolean): Color =
    if (on) MaterialTheme.colorScheme.primary else MaterialTheme.colorScheme.onSurfaceVariant

/** The app's own volume, up to 200% (above 100% boosts, and the bar turns orange). */
@Composable
private fun VolumeRow(volumePercent: Int, onVolume: (Int) -> Unit, onDone: () -> Unit) {
    Row(verticalAlignment = Alignment.CenterVertically) {
        Icon(AppIcons.Speaker, contentDescription = stringResource(R.string.volume), tint = MaterialTheme.colorScheme.onSurfaceVariant, modifier = Modifier.size(16.dp))
        Spacer(Modifier.width(10.dp))
        Slider(
            value = volumePercent.toFloat(),
            onValueChange = { onVolume(it.roundToInt()) },
            onValueChangeFinished = onDone,
            valueRange = 0f..AppSettings.MAX_VOLUME_PERCENT.toFloat(),
            colors = SliderDefaults.colors(
                thumbColor = Color.White,
                activeTrackColor = if (volumePercent > 100) Color(0xFFFF9500) else MaterialTheme.colorScheme.primary,
                inactiveTrackColor = MaterialTheme.colorScheme.onSurface.copy(alpha = 0.2f),
            ),
            modifier = Modifier
                .weight(1f)
                .height(28.dp),
        )
        Spacer(Modifier.width(10.dp))
        Text(
            text = "$volumePercent%",
            style = MaterialTheme.typography.labelMedium,
            color = MaterialTheme.colorScheme.onSurfaceVariant,
            textAlign = TextAlign.End,
            modifier = Modifier.width(44.dp),
        )
    }
}

/**
 * The visualizer in place of the cover: the song's own GIF / video (or the
 * global one) if it has one, else the style chosen in Settings, in the
 * cover's colour. Its own composable, so ~30 frames a second only redraw this.
 */
@Composable
private fun NowPlayingVisualizer(track: Track, color: Color, cover: Bitmap?, modifier: Modifier = Modifier) {
    val container = LocalAppContainer.current
    val settings by container.store.settings.collectAsStateWithLifecycle()
    val frame by rememberVisualizerFrame(active = true)
    val media = container.customMedia.resolveFor(track.uri, settings)
    var mediaFailed by remember(media?.uri) { mutableStateOf(false) }
    if (media != null && !mediaFailed) {
        CustomMediaView(media, frame.spinDegrees, onFailed = { mediaFailed = true }, modifier = modifier)
    } else {
        val image = remember(cover) { cover?.asImageBitmap() }
        VisualizerView(settings.visualizerStyle, frame, color, image, modifier)
    }
}
