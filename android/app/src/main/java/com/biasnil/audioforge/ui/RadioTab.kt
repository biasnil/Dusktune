package com.biasnil.audioforge.ui

import android.content.Intent
import androidx.annotation.StringRes
import androidx.compose.foundation.ExperimentalFoundationApi
import androidx.compose.foundation.clickable
import androidx.compose.foundation.combinedClickable
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.LazyListScope
import androidx.compose.foundation.lazy.LazyListState
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.lazy.rememberLazyListState
import androidx.compose.foundation.text.KeyboardActions
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.FilterChip
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.Stable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.runtime.snapshotFlow
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.LocalConfiguration
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalSoftwareKeyboardController
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import com.biasnil.audioforge.R
import com.biasnil.audioforge.data.FmRadio
import com.biasnil.audioforge.data.RADIO_FIRST_PAGE
import com.biasnil.audioforge.data.RADIO_NEXT_PAGE
import com.biasnil.audioforge.data.RadioCountry
import com.biasnil.audioforge.data.RadioRepository
import com.biasnil.audioforge.data.RadioStation
import com.biasnil.audioforge.data.countryName
import com.biasnil.audioforge.data.stationDetails
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.launch
import java.util.Locale

/**
 * The Radio tab: internet radio from Radio Browser (see RadioRepository), and on phones with FM a row
 * that opens the phone's own FM app. Playing a station replaces the queue.
 * Nothing is fetched until this tab is opened, nothing plays until a tap.
 */
@Composable
fun RadioTab() {
    val radio = LocalAppContainer.current.radio
    val locale = LocalConfiguration.current.locales[0]
    val scope = rememberCoroutineScope()
    val favorites by radio.favorites.collectAsStateWithLifecycle()
    val recent by radio.recent.collectAsStateWithLifecycle()

    var query by rememberSaveable { mutableStateOf("") }
    var byTag by rememberSaveable { mutableStateOf(false) }
    var country by rememberSaveable { mutableStateOf("") }
    var choosingCountry by remember { mutableStateOf(false) }
    // What's searched (set when the search is sent, so typing doesn't fetch).
    var searched by rememberSaveable { mutableStateOf("") }
    val browsing = searched.isNotBlank() || country.isNotEmpty()
    fun currentSearch() = RadioSearch(searched, byTag, country)

    val stations = remember { RadioStationsState(radio) }
    var attempt by remember { mutableIntStateOf(0) }
    LaunchedEffect(searched, byTag, country, attempt) {
        if (browsing) stations.search(currentSearch()) else stations.loadTop()
    }

    val context = LocalContext.current
    val fmApp = remember { FmRadio.find(context) }

    val listState = rememberLazyListState()
    LaunchedEffect(listState, browsing) {
        snapshotFlow { listState.nearEnd() }.collect { nearEnd ->
            if (nearEnd && browsing) stations.loadNextPage(currentSearch())
        }
    }

    Column(Modifier.fillMaxSize()) {
        RadioSearchField(
            query = query,
            byTag = byTag,
            onQueryChange = {
                query = it
                if (it.isBlank()) searched = ""
            },
            onSearch = { searched = query.trim() },
        )
        RadioFilters(country, byTag, locale, onChooseCountry = { choosingCountry = true }, onToggleTag = { byTag = !byTag })

        LazyColumn(state = listState, modifier = Modifier.fillMaxSize()) {
            if (browsing) {
                searchResults(stations, locale, onRetry = { attempt++ })
            } else {
                if (fmApp != null) item { FmRow(fmApp) }
                stationSection(R.string.radio_favorites, "f:", favorites, locale)
                stationSection(R.string.radio_recent, "h:", recent, locale)
                topStations(stations, locale, onRetry = { attempt++ })
            }
        }
    }

    if (choosingCountry) {
        CountryDialog(
            selected = country,
            locale = locale,
            onPick = {
                country = it
                choosingCountry = false
                if (it.isNotEmpty()) scope.launch { listState.scrollToItem(0) }
            },
            onDismiss = { choosingCountry = false },
        )
    }
}

private data class RadioSearch(val text: String, val byTag: Boolean, val country: String)

/** The stations fetched for the tab: a search's results, page by page, and the Top stations. */
@Stable
private class RadioStationsState(private val radio: RadioRepository) {
    var results by mutableStateOf<List<RadioStation>>(emptyList())
        private set
    var top by mutableStateOf<List<RadioStation>?>(null)
        private set
    var loading by mutableStateOf(false)
        private set
    var failed by mutableStateOf(false)
        private set
    private var hasMore by mutableStateOf(false)

    suspend fun search(search: RadioSearch) {
        results = emptyList()
        loadPage(search, first = true)
    }

    suspend fun loadNextPage(search: RadioSearch) {
        if (hasMore && !loading && !failed) loadPage(search, first = false)
    }

    suspend fun loadTop() {
        if (top != null) return
        failed = false
        top = try {
            radio.topStations()
        } catch (e: CancellationException) {
            throw e
        } catch (e: Exception) {
            failed = true
            null
        }
    }

    /** 500 stations, then 1000 at a time, as the desktop. */
    private suspend fun loadPage(search: RadioSearch, first: Boolean) {
        loading = true
        failed = false
        try {
            val name = if (search.byTag) "" else search.text
            val tag = if (search.byTag) search.text else ""
            val size = if (first) RADIO_FIRST_PAGE else RADIO_NEXT_PAGE
            val page = radio.search(name, search.country, tag, offset = if (first) 0 else results.size, limit = size)
            results = if (first) page else (results + page).distinctBy { it.uuid }
            hasMore = page.size == size
        } catch (e: CancellationException) {
            throw e
        } catch (e: Exception) {
            failed = true
        }
        loading = false
    }
}

private fun LazyListState.nearEnd(): Boolean {
    val last = layoutInfo.visibleItemsInfo.lastOrNull()?.index ?: return false
    return last >= layoutInfo.totalItemsCount - 20
}

@Composable
private fun RadioSearchField(query: String, byTag: Boolean, onQueryChange: (String) -> Unit, onSearch: () -> Unit) {
    val keyboard = LocalSoftwareKeyboardController.current
    OutlinedTextField(
        value = query,
        onValueChange = onQueryChange,
        placeholder = { Text(stringResource(if (byTag) R.string.radio_search_tag_hint else R.string.radio_search_hint)) },
        leadingIcon = { Icon(AppIcons.Search, contentDescription = null) },
        singleLine = true,
        keyboardOptions = KeyboardOptions(imeAction = ImeAction.Search),
        keyboardActions = KeyboardActions(onSearch = {
            keyboard?.hide()
            onSearch()
        }),
        modifier = Modifier
            .fillMaxWidth()
            .padding(horizontal = 16.dp, vertical = 4.dp),
    )
}

@Composable
private fun RadioFilters(country: String, byTag: Boolean, locale: Locale, onChooseCountry: () -> Unit, onToggleTag: () -> Unit) {
    Row(Modifier.padding(horizontal = 16.dp), verticalAlignment = Alignment.CenterVertically) {
        FilterChip(
            selected = country.isNotEmpty(),
            onClick = onChooseCountry,
            label = { Text(if (country.isEmpty()) stringResource(R.string.radio_all_countries) else countryName(country, locale)) },
        )
        Spacer(Modifier.width(8.dp))
        FilterChip(
            selected = byTag,
            onClick = onToggleTag,
            label = { Text(stringResource(R.string.radio_search_tags)) },
        )
    }
}

private fun LazyListScope.searchResults(stations: RadioStationsState, locale: Locale, onRetry: () -> Unit) {
    items(stations.results, key = { "r:" + it.uuid }) { station -> StationRow(station, locale) }
    when {
        stations.loading -> item { Loading() }
        stations.failed -> item { Failed(onRetry) }
        stations.results.isEmpty() -> item { CenteredText(stringResource(R.string.radio_none), Modifier.fillMaxWidth().padding(32.dp)) }
    }
}

private fun LazyListScope.stationSection(@StringRes title: Int, keyPrefix: String, stations: List<RadioStation>, locale: Locale) {
    if (stations.isEmpty()) return
    item { GroupedHeader(stringResource(title)) }
    items(stations, key = { keyPrefix + it.uuid }) { station -> StationRow(station, locale) }
}

private fun LazyListScope.topStations(stations: RadioStationsState, locale: Locale, onRetry: () -> Unit) {
    item { GroupedHeader(stringResource(R.string.radio_top)) }
    val top = stations.top
    when {
        top != null -> items(top, key = { "t:" + it.uuid }) { station -> StationRow(station, locale) }
        stations.failed -> item { Failed(onRetry) }
        else -> item { Loading() }
    }
    item {
        Text(
            text = stringResource(R.string.radio_directory_note),
            style = MaterialTheme.typography.bodySmall,
            color = MaterialTheme.colorScheme.onSurfaceVariant,
            modifier = Modifier.padding(16.dp),
        )
    }
}

/** Opens the phone's own FM app: Android doesn't let other apps use the FM receiver. */
@Composable
private fun FmRow(app: Intent) {
    val context = LocalContext.current
    val trackActions = LocalTrackActions.current
    val failed = stringResource(R.string.radio_fm_failed)
    Row(
        modifier = Modifier
            .fillMaxWidth()
            .clickable {
                try {
                    context.startActivity(app)
                } catch (e: Exception) { // removed or turned off since
                    trackActions.showMessage(failed)
                }
            }
            .heightIn(min = 64.dp)
            .padding(horizontal = 16.dp, vertical = 6.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        Box(Modifier.size(48.dp), contentAlignment = Alignment.Center) {
            Icon(AppIcons.Radio, contentDescription = null, tint = MaterialTheme.colorScheme.primary)
        }
        Spacer(Modifier.width(12.dp))
        Column(Modifier.weight(1f)) {
            Text(stringResource(R.string.radio_fm))
            Text(
                stringResource(R.string.radio_fm_note),
                style = MaterialTheme.typography.bodySmall,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
            )
        }
    }
    HorizontalDivider(Modifier.padding(start = 76.dp), thickness = 0.5.dp, color = MaterialTheme.colorScheme.outlineVariant)
}

/** One station: logo, name, details, the heart; tap plays, long-press for more. */
@OptIn(ExperimentalFoundationApi::class)
@Composable
private fun StationRow(station: RadioStation, locale: Locale) {
    val container = LocalAppContainer.current
    val scope = rememberCoroutineScope()
    val favoriteIds by container.radio.favoriteIds.collectAsStateWithLifecycle()
    val playback by container.playback.state.collectAsStateWithLifecycle()
    val playing = playback.current?.station?.uuid == station.uuid
    val favorite = station.uuid in favoriteIds
    var menu by remember { mutableStateOf(false) }
    val details = remember(station, locale) {
        stationDetails(station, station.countryCode.takeIf { it.isNotEmpty() }?.let { countryName(it, locale) })
    }

    Row(
        modifier = Modifier
            .fillMaxWidth()
            .combinedClickable(onClick = { container.playStation(station) }, onLongClick = { menu = true })
            .heightIn(min = 64.dp)
            .padding(start = 16.dp, end = 4.dp, top = 6.dp, bottom = 6.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        RemoteArtwork(station.favicon, 48.dp)
        Spacer(Modifier.width(12.dp))
        Column(Modifier.weight(1f)) {
            Text(
                station.name,
                color = if (playing) MaterialTheme.colorScheme.primary else MaterialTheme.colorScheme.onSurface,
                maxLines = 1,
                overflow = TextOverflow.Ellipsis,
            )
            if (details.isNotEmpty()) {
                Text(
                    details,
                    style = MaterialTheme.typography.bodySmall,
                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                    maxLines = 1,
                    overflow = TextOverflow.Ellipsis,
                )
            }
        }
        IconButton(onClick = { container.radio.toggleFavorite(station) }) {
            Icon(
                if (favorite) AppIcons.Heart else AppIcons.HeartOutline,
                contentDescription = stringResource(if (favorite) R.string.radio_unfavorite else R.string.radio_favorite),
                tint = if (favorite) Color(0xFFFF2D55) else MaterialTheme.colorScheme.onSurfaceVariant,
            )
        }
    }
    HorizontalDivider(Modifier.padding(start = 76.dp), thickness = 0.5.dp, color = MaterialTheme.colorScheme.outlineVariant)

    if (menu) StationMenu(station, favorite, scope, onDismiss = { menu = false })
}

@Composable
private fun StationMenu(station: RadioStation, favorite: Boolean, scope: CoroutineScope, onDismiss: () -> Unit) {
    val radio = LocalAppContainer.current.radio
    val context = LocalContext.current
    val trackActions = LocalTrackActions.current
    val voted = stringResource(R.string.radio_voted)
    val voteFailed = stringResource(R.string.radio_vote_failed)
    MenuDialog(title = station.name, onDismiss = onDismiss) { close ->
        MenuDialogButton(stringResource(if (favorite) R.string.radio_unfavorite else R.string.radio_favorite)) {
            close()
            radio.toggleFavorite(station)
        }
        MenuDialogButton(stringResource(R.string.radio_vote)) {
            close()
            scope.launch { trackActions.showMessage(if (radio.vote(station)) voted else voteFailed) }
        }
        if (station.homepage.startsWith("http")) {
            MenuDialogButton(stringResource(R.string.radio_homepage)) {
                close()
                openLink(context, station.homepage)
            }
        }
    }
}

/** Countries with stations, by name in the app's language; "All countries" first. */
@Composable
private fun CountryDialog(selected: String, locale: Locale, onPick: (String) -> Unit, onDismiss: () -> Unit) {
    val radio = LocalAppContainer.current.radio
    var countries by remember { mutableStateOf<List<Pair<RadioCountry, String>>?>(null) }
    var failed by remember { mutableStateOf(false) }
    LaunchedEffect(Unit) {
        try {
            countries = radio.countries().map { it to countryName(it.code, locale) }.sortedBy { it.second.lowercase(locale) }
        } catch (e: CancellationException) {
            throw e
        } catch (e: Exception) {
            failed = true
        }
    }
    AlertDialog(
        onDismissRequest = onDismiss,
        title = { Text(stringResource(R.string.radio_country)) },
        text = {
            val list = countries
            when {
                list != null -> LazyColumn(Modifier.heightIn(max = 420.dp)) {
                    item { CountryRow(stringResource(R.string.radio_all_countries), null, selected.isEmpty()) { onPick("") } }
                    items(list, key = { it.first.code }) { (country, name) ->
                        CountryRow(name, country.stations, country.code == selected) { onPick(country.code) }
                    }
                }
                failed -> Text(stringResource(R.string.radio_failed))
                else -> Loading()
            }
        },
        confirmButton = {},
        dismissButton = { TextButton(onClick = onDismiss) { Text(stringResource(R.string.cancel)) } },
    )
}

@Composable
private fun CountryRow(name: String, stations: Int?, selected: Boolean, onClick: () -> Unit) {
    Row(
        Modifier
            .fillMaxWidth()
            .clickable(onClick = onClick)
            .heightIn(min = 44.dp)
            .padding(vertical = 8.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        Text(
            name,
            color = if (selected) MaterialTheme.colorScheme.primary else MaterialTheme.colorScheme.onSurface,
            modifier = Modifier.weight(1f),
        )
        if (stations != null) {
            Text("$stations", style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant)
        }
    }
}

@Composable
private fun Loading() {
    Box(Modifier.fillMaxWidth().padding(24.dp), contentAlignment = Alignment.Center) {
        CircularProgressIndicator(Modifier.size(32.dp))
    }
}

@Composable
private fun Failed(onRetry: () -> Unit) {
    Column(Modifier.fillMaxWidth().padding(24.dp), horizontalAlignment = Alignment.CenterHorizontally) {
        CenteredText(stringResource(R.string.radio_failed))
        TextButton(onClick = onRetry) { Text(stringResource(R.string.podcast_try_again)) }
    }
}
