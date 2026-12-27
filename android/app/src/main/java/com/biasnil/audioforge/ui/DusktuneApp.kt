package com.biasnil.audioforge.ui

import android.app.Activity
import android.net.Uri
import android.provider.MediaStore
import androidx.activity.compose.BackHandler
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.IntentSenderRequest
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.statusBarsPadding
import androidx.compose.material3.SnackbarDuration
import androidx.compose.material3.SnackbarHost
import androidx.compose.material3.SnackbarHostState
import androidx.compose.material3.SnackbarResult
import androidx.compose.material3.Surface
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.key
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.compose.LocalLifecycleOwner
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import androidx.lifecycle.repeatOnLifecycle
import com.biasnil.audioforge.AppContainer
import com.biasnil.audioforge.R
import com.biasnil.audioforge.data.LinkTarget
import com.biasnil.audioforge.linkdownload.LinkDownloadFeature
import com.biasnil.audioforge.data.audioPermission
import com.biasnil.audioforge.data.parseChartKey
import com.biasnil.audioforge.data.tracksByArtist
import com.biasnil.audioforge.data.tracksInAlbum
import com.biasnil.audioforge.data.tracksInGenre
import com.biasnil.audioforge.playback.PlaybackError
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.awaitCancellation
import kotlinx.coroutines.launch

@Composable
fun DusktuneApp(container: AppContainer) {
    CompositionLocalProvider(LocalAppContainer provides container) {
        var stack by rememberSaveable(stateSaver = PageStackSaver) { mutableStateOf(emptyList<Page>()) }
        val openPage: (Page) -> Unit = { page -> stack = stack + page }
        val closePage: () -> Unit = { stack = stack.dropLast(1) }

        val requestAudioPermission = rememberAudioPermissionRequest()
        val snackbarHostState = remember { SnackbarHostState() }
        val scope = rememberCoroutineScope()
        val undoLabel = stringResource(R.string.undo)
        val trackActions = rememberTrackActions(
            onOpenPage = openPage,
            showMessage = { message -> scope.launch { snackbarHostState.showSnackbar(message) } },
            showUndoable = { message, undo ->
                scope.launch {
                    val result = snackbarHostState.showSnackbar(message, actionLabel = undoLabel, duration = SnackbarDuration.Long)
                    if (result == SnackbarResult.ActionPerformed) undo()
                }
            },
        )
        OpenSharedLinks { link ->
            // Over an earlier shared link, it takes its place: one Back leaves the page.
            if (stack.lastOrNull() is Page.LinkDownload) closePage()
            openPage(Page.LinkDownload(LinkTarget.Songs, link, request = System.currentTimeMillis()))
        }
        var chartsRequest by remember { mutableIntStateOf(0) }
        OpenRequestedCharts {
            stack = emptyList()
            chartsRequest++
        }
        PlaybackErrorNotices(snackbarHostState)
        LengthNotice(snackbarHostState, onShow = { openPage(Page.LeftOutByLength) })
        RepairNotice(snackbarHostState)

        // Looked for again after each page: a device may have been paired on Settings -> Sync.
        val pairedSync = rememberPairedSync(stack.size)
        if (pairedSync != null) RemoteNotices(pairedSync, snackbarHostState)

        CompositionLocalProvider(LocalTrackActions provides trackActions, LocalPairedSync provides pairedSync) {
            Box(Modifier.fillMaxSize()) {
                // The library stays composed underneath the pages, so its tab,
                // search text and scroll position are still there on the way back.
                LibraryScreen(onOpenPage = openPage, onRequestAudioPermission = requestAudioPermission, chartsRequest = chartsRequest)
                // After the library's own back handlers (leave the More tab, end
                // a selection): the last one registered wins, and an open page
                // has to close first. A page's own handlers come later still.
                BackHandler(enabled = stack.isNotEmpty(), onBack = closePage)

                stack.lastOrNull()?.let { page ->
                    Surface(Modifier.fillMaxSize()) {
                        // Each page its own state, also when it opens over one of the same kind (a second
                        // shared link). By encode(): an enum's hash changes when the app restarts.
                        key(page.encode()) { PageContent(page, onOpenPage = openPage, onBack = closePage) }
                    }
                }

                // At the top, like the iOS app's notice banner (clear of the tab bar and mini player).
                SnackbarHost(
                    hostState = snackbarHostState,
                    modifier = Modifier
                        .align(Alignment.TopCenter)
                        .statusBarsPadding()
                        .padding(top = 8.dp),
                )
            }
        }
    }
}

/** A link shared from another app (GitHub version): [onLink] opens Download from link with it. */
@Composable
private fun OpenSharedLinks(onLink: (String) -> Unit) {
    val container = LocalAppContainer.current
    LaunchedEffect(Unit) {
        container.sharedLink.collect { link ->
            if (link != null) {
                container.sharedLink.value = null
                onLink(link)
            }
        }
    }
}

/** A "new songs in your charts" notification: the chart, on the Charts tab with nothing over it ([onOpen]). */
@Composable
private fun OpenRequestedCharts(onOpen: () -> Unit) {
    val container = LocalAppContainer.current
    LaunchedEffect(Unit) {
        container.openChart.collect { key ->
            val (kind, country) = key?.let(::parseChartKey) ?: return@collect
            container.openChart.value = null
            container.store.update { it.copy(chartKind = kind, chartCountry = country, hiddenTabs = it.hiddenTabs - LibraryTab.Charts.name) }
            onOpen()
        }
    }
}

@Composable
private fun PlaybackErrorNotices(snackbar: SnackbarHostState) {
    val playback = LocalAppContainer.current.playback
    val context = LocalContext.current
    LaunchedEffect(Unit) {
        playback.errors.collect { error ->
            val message = when (error) {
                is PlaybackError.Skipped -> context.getString(R.string.error_skipped, error.name)
                is PlaybackError.Failed -> context.getString(R.string.error_cannot_play, error.name)
            }
            snackbar.showSnackbar(message)
        }
    }
}

/** Said once, the first time songs are left out for their length, and only while the app is on screen. */
@Composable
private fun LengthNotice(snackbar: SnackbarHostState, onShow: () -> Unit) {
    val container = LocalAppContainer.current
    val context = LocalContext.current
    val lifecycleOwner = LocalLifecycleOwner.current
    LaunchedEffect(lifecycleOwner) {
        lifecycleOwner.repeatOnLifecycle(Lifecycle.State.STARTED) {
            if (container.store.settings.value.lengthNoticeShown) return@repeatOnLifecycle
            val count = container.library.leftOutByLength.first { it.isNotEmpty() }.size
            val result = snackbar.showSnackbar(
                context.resources.getQuantityString(R.plurals.length_notice, count, count),
                actionLabel = context.getString(R.string.length_notice_show),
                duration = SnackbarDuration.Long,
            )
            container.store.update { it.copy(lengthNoticeShown = true) }
            if (result == SnackbarResult.ActionPerformed) onShow()
        }
    }
}

/** A song that was being saved when the app was closed, and that Android has to allow again. */
@Composable
private fun RepairNotice(snackbar: SnackbarHostState) {
    val container = LocalAppContainer.current
    val context = LocalContext.current
    val lifecycleOwner = LocalLifecycleOwner.current
    val allowRepair = rememberLauncherForActivityResult(ActivityResultContracts.StartIntentSenderForResult()) { result ->
        if (result.resultCode == Activity.RESULT_OK) container.appScope.launch {
            if (container.tagEditor.finishInterrupted()) container.library.refresh()
        }
    }
    LaunchedEffect(lifecycleOwner) {
        lifecycleOwner.repeatOnLifecycle(Lifecycle.State.STARTED) {
            val songs = container.tagEditor.needRepair.first { it.isNotEmpty() }
            val result = snackbar.showSnackbar(
                context.getString(R.string.repair_notice),
                actionLabel = context.getString(R.string.repair_action),
                duration = SnackbarDuration.Indefinite,
                withDismissAction = true,
            )
            if (result != SnackbarResult.ActionPerformed) awaitCancellation() // asked again next time
            try {
                val request = MediaStore.createWriteRequest(context.contentResolver, songs.map(Uri::parse))
                allowRepair.launch(IntentSenderRequest.Builder(request.intentSender).build())
            } catch (e: Exception) {
                snackbar.showSnackbar(context.getString(R.string.repair_failed))
            }
            awaitCancellation()
        }
    }
}

@Composable
private fun PageContent(page: Page, onOpenPage: (Page) -> Unit, onBack: () -> Unit) {
    val container = LocalAppContainer.current
    val tracks by container.library.tracks.collectAsStateWithLifecycle()
    when (page) {
        Page.NowPlaying -> NowPlayingScreen(onBack = onBack, onOpenPage = onOpenPage)
        Page.UpNext -> UpNextPage(onBack = onBack)
        Page.FullLyrics -> FullLyricsPage(onBack = onBack)
        is Page.SmartPlaylistDetail -> SmartPlaylistPage(page.id, onBack = onBack, onOpenPage = onOpenPage)
        is Page.SmartPlaylistEdit -> SmartPlaylistEditorPage(page.id, onBack = onBack, onOpenPage = onOpenPage)
        Page.Duplicates -> DuplicatesPage(onBack = onBack)
        is Page.AlbumDetail -> GroupPage(
            title = page.name.ifEmpty { stringResource(R.string.unknown_album) },
            tracks = remember(tracks, page.name) { tracksInAlbum(tracks, page.name) },
            onBack = onBack,
            onOpenPage = onOpenPage,
        )
        is Page.ArtistDetail -> GroupPage(
            title = page.name.ifEmpty { stringResource(R.string.unknown_artist) },
            tracks = remember(tracks, page.name) { tracksByArtist(tracks, page.name) },
            onBack = onBack,
            onOpenPage = onOpenPage,
        )
        is Page.GenreDetail -> GroupPage(
            title = page.name.ifEmpty { stringResource(R.string.unknown_genre) },
            tracks = remember(tracks, page.name) { tracksInGenre(tracks, page.name) },
            onBack = onBack,
            onOpenPage = onOpenPage,
        )
        is Page.PlaylistDetail -> PlaylistPage(page.id, onBack = onBack, onOpenPage = onOpenPage)
        is Page.AddTracks -> AddTracksPage(page.playlistId, onBack = onBack)
        is Page.EditTags -> TagEditorPage(page.trackUri, onBack = onBack)
        is Page.WallpaperTracks -> WallpaperTracksPage(page.entryId, page.newVideoUri, onBack = onBack)
        Page.Terms -> TermsPage(onBack = onBack)
        Page.Privacy -> PrivacyPage(onBack = onBack)
        Page.Acknowledgements -> AcknowledgementsPage(onBack = onBack, onOpenPage = onOpenPage)
        is Page.LicenseText -> LicenseTextPage(page.id, onBack = onBack)
        is Page.MediaTracks -> MediaTracksPage(page.entryId, page.newUri, onBack = onBack)
        is Page.PodcastShow -> PodcastShowPage(page.name, onBack = onBack)
        Page.Widgets -> WidgetsPage(onBack = onBack)
        Page.ListeningStats -> ListeningStatsPage(onBack = onBack)
        Page.CleanUpNames -> CleanUpNamesPage(onBack = onBack)
        Page.LeftOutByLength -> LeftOutByLengthPage(onBack = onBack)
        is Page.SettingsSectionPage -> SettingsSectionPage(page.key, page.focus, onBack = onBack, onOpenPage = onOpenPage)
        Page.HeadphonePicker -> HeadphonePickerPage(onBack = onBack)
        Page.PodcastSearch -> PodcastSearchPage(onBack = onBack, onOpenPage = onOpenPage)
        Page.PodcastChart -> PodcastChartPage(onBack = onBack, onOpenPage = onOpenPage)
        Page.FreeBookSearch -> FreeBookSearchPage(onBack = onBack, onOpenPage = onOpenPage)
        is Page.FreeBookPage -> FreeBookPage(page.id, onBack = onBack)
        is Page.LinkDownload -> LinkDownloadFeature.Page(page.target, page.link, onBack = onBack)
        is Page.SongEditor -> SongEditorPage(page.trackUri, page.ringtone, onBack = onBack)
        Page.BookChapters -> BookChaptersPage(onBack = onBack)
        is Page.PodcastFeed -> PodcastFeedPage(page.feedUrl, page.artworkUrl, onBack = onBack)
    }
}

/**
 * Asks for [audioPermission] (READ_MEDIA_AUDIO, or storage on Android 12). Asked once at startup if the phone library is
 * on and access isn't granted yet; after that, only from the "Allow access"
 * buttons (Android itself stops showing the prompt after two refusals).
 */
@Composable
private fun rememberAudioPermissionRequest(): () -> Unit {
    val library = LocalAppContainer.current.library
    val settings = LocalAppContainer.current.store.settings
    val launcher = rememberLauncherForActivityResult(ActivityResultContracts.RequestPermission()) {
        library.onAppResumed() // rescans if access changed
    }
    val request = remember(launcher) { { launcher.launch(audioPermission) } }
    var askedAtStartup by rememberSaveable { mutableStateOf(false) }
    LaunchedEffect(Unit) {
        if (!askedAtStartup && settings.value.includePhoneLibrary && !library.hasAudioPermission.value) {
            askedAtStartup = true
            request()
        }
    }
    return request
}
