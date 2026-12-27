package com.biasnil.audioforge.ui

import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.DropdownMenu
import androidx.compose.material3.DropdownMenuItem
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import com.biasnil.audioforge.R
import com.biasnil.audioforge.data.formatTime
import com.biasnil.audioforge.playback.AbRepeat
import com.biasnil.audioforge.playback.PlaybackManager
import com.biasnil.audioforge.playback.PlaybackState
import com.biasnil.audioforge.playback.SleepTimer
import kotlinx.coroutines.delay

private val RATES = listOf(0.5f, 0.75f, 1f, 1.25f, 1.5f, 2f)
private val SLEEP_MINUTES = listOf(15, 30, 45, 60)

internal enum class LyricsButtonState { Unavailable, Loading, Available, Showing }

@Composable
internal fun NowPlayingExtras(
    state: PlaybackState,
    playback: PlaybackManager,
    /** Radio: no speed or A-B repeat (a live stream). */
    live: Boolean,
    lyrics: LyricsButtonState,
    onToggleLyrics: () -> Unit,
    visualizerOn: Boolean,
    onToggleVisualizer: () -> Unit,
) {
    Row(
        modifier = Modifier.fillMaxWidth(),
        horizontalArrangement = Arrangement.SpaceBetween,
        verticalAlignment = Alignment.CenterVertically,
    ) {
        var speedMenu by remember { mutableStateOf(false) }
        if (!live) SpeedButton(state.rate, playback::setRate, menuOpen = speedMenu, onMenuOpenChange = { speedMenu = it })
        LyricsButton(lyrics, onToggleLyrics)
        VisualizerButton(visualizerOn, lyricsShowing = lyrics == LyricsButtonState.Showing, onClick = onToggleVisualizer)
        if (!live) AbRepeatButton(state.abRepeat, playback::cycleAbRepeat)
        SleepTimerButton(state.sleepTimer, state.sleepEndsAtMs, playback::setSleepTimer)
    }
}

@Composable
private fun SpeedButton(current: Float, onRate: (Float) -> Unit, menuOpen: Boolean, onMenuOpenChange: (Boolean) -> Unit) {
    Box {
        Text(
            text = rateText(current),
            style = MaterialTheme.typography.labelLarge,
            fontWeight = FontWeight.Bold,
            modifier = Modifier
                .clip(RoundedCornerShape(50))
                .background(MaterialTheme.colorScheme.onSurface.copy(alpha = 0.12f))
                .clickable { onMenuOpenChange(true) }
                .padding(horizontal = 12.dp, vertical = 6.dp),
        )
        DropdownMenu(expanded = menuOpen, onDismissRequest = { onMenuOpenChange(false) }) {
            RATES.forEach { rate ->
                MenuChoice(rateText(rate), selected = rate == current) {
                    onMenuOpenChange(false)
                    onRate(rate)
                }
            }
        }
    }
}

@Composable
private fun LyricsButton(state: LyricsButtonState, onClick: () -> Unit) {
    val normal = MaterialTheme.colorScheme.onSurface
    IconButton(onClick = onClick, enabled = state == LyricsButtonState.Available || state == LyricsButtonState.Showing) {
        Icon(
            imageVector = AppIcons.Lyrics,
            contentDescription = stringResource(R.string.show_lyrics),
            tint = when (state) {
                LyricsButtonState.Showing -> MaterialTheme.colorScheme.primary
                LyricsButtonState.Available -> normal
                LyricsButtonState.Loading -> normal.copy(alpha = 0.6f)
                LyricsButtonState.Unavailable -> normal.copy(alpha = 0.3f)
            },
        )
    }
}

@Composable
private fun VisualizerButton(on: Boolean, lyricsShowing: Boolean, onClick: () -> Unit) {
    val normal = MaterialTheme.colorScheme.onSurface
    IconButton(onClick = onClick, enabled = !lyricsShowing) {
        Icon(
            imageVector = AppIcons.Waveform,
            contentDescription = stringResource(R.string.visualizer),
            tint = when {
                lyricsShowing -> normal.copy(alpha = 0.3f)
                on -> MaterialTheme.colorScheme.primary
                else -> normal
            },
        )
    }
}

@Composable
private fun AbRepeatButton(abRepeat: AbRepeat, onClick: () -> Unit) {
    val accent = MaterialTheme.colorScheme.primary
    Text(
        text = if (abRepeat is AbRepeat.ASet) "A–" else "A–B",
        style = MaterialTheme.typography.labelLarge,
        fontWeight = FontWeight.Bold,
        color = when (abRepeat) {
            AbRepeat.Off -> MaterialTheme.colorScheme.onSurface
            is AbRepeat.ASet -> accent
            is AbRepeat.Looping -> Color.White
        },
        modifier = Modifier
            .clip(RoundedCornerShape(50))
            .then(if (abRepeat is AbRepeat.Looping) Modifier.background(accent) else Modifier)
            .clickable(onClick = onClick)
            .padding(horizontal = 8.dp, vertical = 6.dp),
    )
}

@Composable
private fun SleepTimerButton(timer: SleepTimer, endsAtMs: Long?, onPick: (SleepTimer) -> Unit) {
    var menuOpen by remember { mutableStateOf(false) }
    Box {
        Row(
            modifier = Modifier
                .clip(RoundedCornerShape(50))
                .clickable { menuOpen = true }
                .padding(8.dp),
            verticalAlignment = Alignment.CenterVertically,
        ) {
            Icon(
                imageVector = AppIcons.Moon,
                contentDescription = stringResource(R.string.sleep_timer),
                tint = if (timer != SleepTimer.Off) MaterialTheme.colorScheme.primary else MaterialTheme.colorScheme.onSurface,
            )
            endsAtMs?.let { end ->
                Spacer(Modifier.width(4.dp))
                SleepCountdown(end)
            }
        }
        DropdownMenu(expanded = menuOpen, onDismissRequest = { menuOpen = false }) {
            SleepTimerChoices(timer) {
                menuOpen = false
                onPick(it)
            }
        }
    }
}

@Composable
private fun SleepTimerChoices(current: SleepTimer, onPick: (SleepTimer) -> Unit) {
    MenuChoice(stringResource(R.string.mode_off), selected = current == SleepTimer.Off) { onPick(SleepTimer.Off) }
    SLEEP_MINUTES.forEach { minutes ->
        val timer = SleepTimer.Minutes(minutes)
        MenuChoice(stringResource(R.string.sleep_minutes, minutes), selected = current == timer) { onPick(timer) }
    }
    MenuChoice(stringResource(R.string.sleep_end_of_song), selected = current == SleepTimer.EndOfTrack) { onPick(SleepTimer.EndOfTrack) }
}

@Composable
private fun MenuChoice(text: String, selected: Boolean, onClick: () -> Unit) {
    DropdownMenuItem(
        text = { Text(text, color = if (selected) MaterialTheme.colorScheme.primary else Color.Unspecified) },
        onClick = onClick,
    )
}

/** "12:34" left on the sleep timer, ticking. */
@Composable
private fun SleepCountdown(endsAtMs: Long) {
    var now by remember { mutableStateOf(System.currentTimeMillis()) }
    LaunchedEffect(endsAtMs) {
        while (true) {
            now = System.currentTimeMillis()
            delay(1_000)
        }
    }
    Text(
        text = formatTime(endsAtMs - now),
        style = MaterialTheme.typography.labelLarge,
        color = MaterialTheme.colorScheme.primary,
    )
}

private fun rateText(rate: Float): String =
    (if (rate == rate.toInt().toFloat()) rate.toInt().toString() else rate.toString().trimEnd('0')) + "×"
