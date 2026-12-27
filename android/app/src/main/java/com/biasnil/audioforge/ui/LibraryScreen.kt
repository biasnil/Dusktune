package com.biasnil.audioforge.ui

import androidx.activity.compose.BackHandler
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.itemsIndexed
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Scaffold
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.MutableState
import androidx.compose.runtime.Stable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import com.biasnil.audioforge.R
import com.biasnil.audioforge.data.splitTabBar
import com.biasnil.audioforge.data.tracksByArtist
import com.biasnil.audioforge.data.tracksInGenre

private const val MORE_KEY = "More"

/**
 * The library: the iOS app's tab bar -- the four tabs chosen in Settings ->
 * Tab bar, then "More" listing the rest -- the mini player above it, and
 * each tab under its large title.
 */
@Composable
internal fun LibraryScreen(
    onOpenPage: (Page) -> Unit,
    onRequestAudioPermission: () -> Unit,
    /** Goes up each time the Charts tab has to be shown (a tapped notification). */
    chartsRequest: Int,
) {
    val playback by LocalAppContainer.current.playback.state.collectAsStateWithLifecycle()
    val tabs = rememberLibraryTabs(chartsRequest)
    BackHandler(enabled = tabs.onMore && tabs.moreTab != null) { tabs.backToMoreList() }

    val songsState = remember { SongsTabState() }
    val shownSongs = rememberShownSongs(songsState)
    BackHandler(enabled = songsState.selecting) { songsState.endSelecting() }

    Scaffold(
        bottomBar = {
            Column {
                MiniPlayerBar(state = playback, onOpenNowPlaying = { onOpenPage(Page.NowPlaying) })
                AppTabBar(items = tabs.barItems, selected = tabs.selectedKey, onSelect = tabs::select)
            }
        },
    ) { innerPadding ->
        Column(
            Modifier
                .fillMaxSize()
                .padding(innerPadding)
        ) {
            val tab = tabs.shown
            if (tab == null) {
                MoreList(tabs.moreTabs, onOpen = tabs::openFromMore)
                return@Column
            }
            LibraryTabHeader(tab, onBack = if (tabs.onMore) tabs::backToMoreList else null, songsState, shownSongs, onOpenPage)
            Box(
                Modifier
                    .weight(1f)
                    .fillMaxWidth()
            ) {
                LibraryTabContent(tab, songsState, shownSongs, onOpenPage, onRequestAudioPermission)
            }
        }
    }
}

@Stable
private class LibraryTabsState(
    private val barTabs: List<LibraryTab>,
    val moreTabs: List<LibraryTab>,
    selectedKeyState: MutableState<String>,
    moreTabNameState: MutableState<String?>,
) {
    var selectedKey by selectedKeyState
        private set
    /** The tab opened from the More list, if any. */
    private var moreTabName by moreTabNameState

    val barItems: List<Pair<String, LibraryTab?>> =
        barTabs.map { it.name to it } + if (moreTabs.isNotEmpty()) listOf(MORE_KEY to null) else emptyList()

    val onMore: Boolean get() = selectedKey == MORE_KEY
    val moreTab: LibraryTab? get() = moreTabs.firstOrNull { it.name == moreTabName }
    /** Null: the More list itself. */
    val shown: LibraryTab? get() = if (onMore) moreTab else LibraryTab.valueOf(selectedKey)

    fun select(key: String) {
        if (key == MORE_KEY && onMore) moreTabName = null // tap again: back to the list
        selectedKey = key
    }

    fun openFromMore(tab: LibraryTab) {
        moreTabName = tab.name
    }

    fun backToMoreList() {
        moreTabName = null
    }

    fun show(tab: LibraryTab) {
        if (tab in barTabs) {
            selectedKey = tab.name
        } else {
            selectedKey = MORE_KEY
            moreTabName = tab.name
        }
    }

    /** The open tab may have left the bar. */
    fun selectFirstIfGone() {
        if (barItems.none { it.first == selectedKey }) selectedKey = barItems.first().first
    }
}

@Composable
private fun rememberLibraryTabs(chartsRequest: Int): LibraryTabsState {
    val settings by LocalAppContainer.current.store.settings.collectAsStateWithLifecycle()
    // Songs first, like the iOS app.
    val selectedKey = rememberSaveable { mutableStateOf(LibraryTab.Songs.name) }
    val moreTabName = rememberSaveable { mutableStateOf<String?>(null) }
    val tabs = remember(settings.tabBar, settings.hiddenTabs) {
        val (bar, more) = splitTabBar(LibraryTab.entries.map { it.name }, settings.tabBar, hiddenTabNames(settings.hiddenTabs))
        LibraryTabsState(bar.map(LibraryTab::valueOf), more.map(LibraryTab::valueOf), selectedKey, moreTabName)
    }
    tabs.selectFirstIfGone()
    LaunchedEffect(chartsRequest) {
        if (chartsRequest != 0) tabs.show(LibraryTab.Charts)
    }
    return tabs
}

@Composable
private fun LibraryTabHeader(
    tab: LibraryTab,
    onBack: (() -> Unit)?,
    songsState: SongsTabState,
    shownSongs: ShownSongs?,
    onOpenPage: (Page) -> Unit,
) {
    val scanning by LocalAppContainer.current.library.scanning.collectAsStateWithLifecycle()
    val selectingSongs = tab == LibraryTab.Songs && songsState.selecting
    TabHeader(
        title = if (selectingSongs) stringResource(R.string.selected_count, songsState.selection.size)
        else stringResource(tab.title),
        onBack = onBack,
        // A gear next to the title, so Settings is clearly Settings.
        icon = if (tab == LibraryTab.Settings) tab.icon else null,
    ) {
        if (scanning) {
            CircularProgressIndicator(
                modifier = Modifier
                    .padding(end = 12.dp)
                    .size(20.dp),
                strokeWidth = 2.dp,
            )
        }
        when (tab) {
            LibraryTab.Songs -> SongsHeaderActions(songsState, shownSongs?.songs.orEmpty(), onOpenPage)
            LibraryTab.Playlists -> PlaylistsHeaderActions(onOpenPage)
            LibraryTab.Albums -> AlbumsHeaderActions()
            LibraryTab.Charts -> ChartsHeaderActions()
            LibraryTab.Podcasts -> PodcastsHeaderActions(onOpenPage)
            LibraryTab.Audiobooks -> AudiobooksHeaderActions(onOpenPage)
            else -> Unit
        }
    }
}

@Composable
private fun LibraryTabContent(
    tab: LibraryTab,
    songsState: SongsTabState,
    shownSongs: ShownSongs?,
    onOpenPage: (Page) -> Unit,
    onRequestAudioPermission: () -> Unit,
) {
    val library = LocalAppContainer.current.library
    val tracks by library.tracks.collectAsStateWithLifecycle()
    val libraryGroups by library.groups.collectAsStateWithLifecycle()
    when (tab) {
        LibraryTab.Songs -> TracksTab(songsState, shownSongs, onRequestAudioPermission)
        LibraryTab.Albums -> AlbumsTab(
            onOpenAlbum = { onOpenPage(Page.AlbumDetail(it)) },
            onRequestAudioPermission = onRequestAudioPermission,
        )
        LibraryTab.Artists -> GroupsTab(
            groups = libraryGroups.artists,
            ready = libraryGroups.ready || tracks.isEmpty(),
            unknownName = R.string.unknown_artist,
            onOpenGroup = { onOpenPage(Page.ArtistDetail(it)) },
            tracksOf = { tracksByArtist(tracks, it.name) },
            onRequestAudioPermission = onRequestAudioPermission,
            roundArtwork = true,
            showAlbumCount = true,
        )
        LibraryTab.Genres -> GroupsTab(
            groups = libraryGroups.genres,
            ready = libraryGroups.ready || tracks.isEmpty(),
            unknownName = R.string.unknown_genre,
            onOpenGroup = { onOpenPage(Page.GenreDetail(it)) },
            tracksOf = { tracksInGenre(tracks, it.name) },
            onRequestAudioPermission = onRequestAudioPermission,
        )
        LibraryTab.Folders -> FoldersTab(onRequestAudioPermission)
        LibraryTab.Playlists -> PlaylistsTab(onOpenPage)
        LibraryTab.Equalizer -> EqualizerTab()
        LibraryTab.Effects -> EffectsTab(onOpenPage)
        LibraryTab.Settings -> SettingsTab(onOpenPage)
        LibraryTab.Wallpapers -> WallpapersTab(onOpenPage)
        LibraryTab.Podcasts -> PodcastsTab(onOpenPage)
        LibraryTab.Audiobooks -> AudiobooksTab(onOpenPage)
        LibraryTab.Radio -> RadioTab()
        LibraryTab.Charts -> ChartsTab()
    }
}

/**
 * The More tab: the tabs that don't fit in the bar. The rows scroll under the title, for small
 * phones and large text; each row has the card's rounded corners where it ends.
 */
@Composable
private fun MoreList(tabs: List<LibraryTab>, onOpen: (LibraryTab) -> Unit) {
    Column(Modifier.fillMaxSize()) {
        TabHeader(stringResource(R.string.tab_more))
        LazyColumn(
            modifier = Modifier.weight(1f),
            contentPadding = PaddingValues(start = 16.dp, end = 16.dp, top = 8.dp, bottom = 24.dp),
        ) {
            itemsIndexed(tabs, key = { _, tab -> tab.name }) { index, tab ->
                Column(
                    Modifier
                        .clip(groupedShape(index, tabs.size))
                        .background(MaterialTheme.colorScheme.surfaceContainer)
                ) {
                    Row(
                        modifier = Modifier
                            .fillMaxWidth()
                            .clickable { onOpen(tab) }
                            .heightIn(min = 52.dp)
                            .padding(horizontal = 16.dp, vertical = 14.dp),
                        verticalAlignment = Alignment.CenterVertically,
                    ) {
                        Icon(tab.icon, contentDescription = null, tint = MaterialTheme.colorScheme.primary)
                        Spacer(Modifier.width(16.dp))
                        Text(stringResource(tab.title), modifier = Modifier.weight(1f))
                        Icon(AppIcons.ChevronRight, contentDescription = null, tint = MaterialTheme.colorScheme.onSurfaceVariant)
                    }
                    if (index < tabs.lastIndex) {
                        HorizontalDivider(
                            modifier = Modifier.padding(start = 56.dp),
                            thickness = 0.5.dp,
                            color = MaterialTheme.colorScheme.outlineVariant,
                        )
                    }
                }
            }
        }
    }
}
