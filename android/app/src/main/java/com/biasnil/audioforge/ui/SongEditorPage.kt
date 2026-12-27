package com.biasnil.audioforge.ui

import android.content.Context
import android.net.Uri
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.Scaffold
import androidx.compose.material3.Tab
import androidx.compose.material3.TabRow
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.Stable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalSoftwareKeyboardController
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import com.biasnil.audioforge.R
import com.biasnil.audioforge.edit.PcmSource
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import java.io.File
import java.util.Locale

/**
 * Edit this song: the Audio tab cuts, trims and changes the volume; the
 * Lyric tab times the synced lyrics. With [ringtone], Audio starts with a
 * part selected and its button sets that as the phone's ringtone.
 */
@Composable
fun SongEditorPage(trackUri: String, ringtone: Boolean, onBack: () -> Unit) {
    val container = LocalAppContainer.current
    val context = LocalContext.current
    val track = remember(trackUri) { container.library.trackFor(trackUri) ?: container.playback.state.value.current?.takeIf { it.uri == trackUri } }
    if (track == null) {
        Scaffold(topBar = { DetailTopBar(stringResource(R.string.editor_title), onBack) }) { padding ->
            CenteredText(stringResource(R.string.editor_missing), Modifier.padding(padding).padding(32.dp))
        }
        return
    }

    val song = remember { SongDecoder() }
    val workDir = remember { File(context.cacheDir, "song-editor") }

    // The song playing in the app would talk over the preview; a keyboard left open (from a search) covers the editor.
    val keyboard = LocalSoftwareKeyboardController.current
    LaunchedEffect(Unit) {
        container.playback.pause()
        keyboard?.hide()
    }
    LaunchedEffect(trackUri) { song.decode(context, Uri.parse(trackUri), workDir) }
    DisposableEffect(Unit) { onDispose { workDir.deleteRecursively() } }

    var tab by rememberSaveable { mutableIntStateOf(0) }
    Scaffold(topBar = { DetailTopBar(track.title, onBack) }) { padding ->
        Column(Modifier.padding(padding).fillMaxSize()) {
            TabRow(selectedTabIndex = tab) {
                Tab(selected = tab == 0, onClick = { tab = 0 }, text = { Text(stringResource(R.string.editor_audio)) })
                Tab(selected = tab == 1, onClick = { tab = 1 }, text = { Text(stringResource(R.string.editor_lyric)) })
            }
            val source = song.source
            when {
                song.failed -> CenteredText(stringResource(R.string.editor_cant_open), Modifier.fillMaxWidth().padding(32.dp))
                source == null -> Column(Modifier.fillMaxWidth().padding(32.dp), horizontalAlignment = Alignment.CenterHorizontally) {
                    Text(stringResource(R.string.editor_opening))
                    LinearProgressIndicator(progress = { song.progress }, modifier = Modifier.fillMaxWidth().padding(top = 12.dp))
                }
                // Each tab has its own preview, stopped when the tab is left.
                tab == 0 -> AudioTab(track, source, workDir, ringtone)
                else -> LyricTab(track, source)
            }
        }
    }
}

@Stable
private class SongDecoder {
    var source by mutableStateOf<PcmSource?>(null)
        private set
    var progress by mutableFloatStateOf(0f)
        private set
    var failed by mutableStateOf(false)
        private set

    suspend fun decode(context: Context, uri: Uri, workDir: File) {
        try {
            source = withContext(Dispatchers.IO) {
                workDir.deleteRecursively()
                workDir.mkdirs()
                PcmSource.decode(context, uri, File(workDir, "source.pcm")) { progress = it }
            }
        } catch (e: CancellationException) {
            throw e
        } catch (e: Exception) {
            failed = true
        }
    }
}

/** "1:02.35" */
internal fun formatPrecise(ms: Long): String {
    val centis = ms.coerceAtLeast(0) / 10
    return String.format(Locale.ROOT, "%d:%02d.%02d", centis / 6000, centis / 100 % 60, centis % 100)
}
