package com.biasnil.audioforge.ui

import androidx.annotation.StringRes
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.FilledTonalButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Scaffold
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.Stable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import com.biasnil.audioforge.R
import com.biasnil.audioforge.data.AppleChartRepository
import com.biasnil.audioforge.data.ChartEntry
import com.biasnil.audioforge.data.ChartKind
import com.biasnil.audioforge.data.defaultChartCountry
import com.biasnil.audioforge.data.isSubscribed
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.launch

/**
 * Podcasts -> Top podcasts: Apple's chart for a country. Subscribe straight
 * from the list, or tap a show to see its episodes.
 */
@Composable
fun PodcastChartPage(onBack: () -> Unit, onOpenPage: (Page) -> Unit) {
    val container = LocalAppContainer.current
    val trackActions = LocalTrackActions.current
    val context = LocalContext.current
    val scope = rememberCoroutineScope()
    val store = container.store
    val podcasts = container.podcasts
    val settings by store.settings.collectAsStateWithLifecycle()
    val subscriptions by podcasts.subscriptions.collectAsStateWithLifecycle()
    val country = settings.podcastChartCountry.ifEmpty { defaultChartCountry() }
    var picking by remember { mutableStateOf(false) }
    val feeds = remember { ChartFeeds(container.charts) }
    val open = rememberOpenChart(
        kind = ChartKind.Podcasts,
        country = country,
        savedCountry = { settings.podcastChartCountry },
        saveCountry = { saved -> store.update { it.copy(podcastChartCountry = saved) } },
    )

    fun showMessage(@StringRes text: Int) = trackActions.showMessage(context.getString(text))

    // Not stopped by leaving the page: the feed can take a while.
    fun subscribe(entry: ChartEntry) = feeds.withFeed(entry, container.appScope, ::showMessage) { feedUrl ->
        val fetched = podcasts.fetchFeed(feedUrl)
        podcasts.subscribe(feedUrl, fetched, entry.artworkUrl)
        trackActions.showMessage(context.getString(R.string.chart_subscribed_to, entry.title))
    }

    Scaffold(topBar = { DetailTopBar(stringResource(R.string.podcast_top), onBack) }) { innerPadding ->
        LazyColumn(Modifier.padding(innerPadding).fillMaxSize()) {
            item(key = "country") {
                Box(Modifier.padding(horizontal = 16.dp)) {
                    ChartCountryRow(stringResource(R.string.podcast_top), country, onChange = { picking = true })
                }
            }
            chartBody(
                open = open,
                newIds = emptySet(),
                placeholder = AppIcons.Podcast,
                onClick = { entry ->
                    feeds.withFeed(entry, scope, ::showMessage) { feed -> onOpenPage(Page.PodcastFeed(feed, entry.artworkUrl)) }
                },
                trailing = { entry ->
                    SubscribeControl(
                        title = entry.title,
                        busy = entry.id in feeds.busy,
                        subscribed = isSubscribed(entry, feeds.found[entry.id], subscriptions),
                        onSubscribe = { subscribe(entry) },
                    )
                },
            )
            item(key = "source") { ChartSourceNote() }
        }
    }

    if (picking) {
        CountryPickerDialog(
            current = settings.podcastChartCountry,
            onPick = { picked ->
                picking = false
                store.update { it.copy(podcastChartCountry = picked) }
            },
            onDismiss = { picking = false },
        )
    }
}

@Composable
private fun SubscribeControl(title: String, busy: Boolean, subscribed: Boolean, onSubscribe: () -> Unit) {
    when {
        busy -> CircularProgressIndicator(Modifier.padding(12.dp).size(24.dp), strokeWidth = 2.dp)
        subscribed -> Text(
            stringResource(R.string.chart_subscribed),
            style = MaterialTheme.typography.labelLarge,
            color = MaterialTheme.colorScheme.onSurfaceVariant,
            modifier = Modifier.padding(horizontal = 12.dp),
        )
        else -> {
            val description = stringResource(R.string.chart_subscribe_to, title)
            FilledTonalButton(
                onClick = onSubscribe,
                modifier = Modifier.semantics { contentDescription = description },
            ) { Text(stringResource(R.string.podcast_subscribe)) }
        }
    }
}

@Stable
private class ChartFeeds(private val charts: AppleChartRepository) {
    /** Apple ids being opened or subscribed to. */
    var busy by mutableStateOf(emptySet<String>())
        private set
    /** Apple id -> feed, for shows subscribed from here (so they say Subscribed). */
    var found by mutableStateOf(emptyMap<String, String>())
        private set

    fun withFeed(entry: ChartEntry, runIn: CoroutineScope, showMessage: (Int) -> Unit, then: suspend (String) -> Unit) {
        if (entry.id in busy) return
        busy = busy + entry.id
        runIn.launch {
            try {
                val feed = charts.podcastFeedUrl(entry.id)
                if (feed == null) {
                    showMessage(R.string.chart_podcast_no_feed)
                } else {
                    found = found + (entry.id to feed)
                    then(feed)
                }
            } catch (e: CancellationException) {
                throw e
            } catch (e: Exception) {
                showMessage(R.string.chart_podcast_failed)
            } finally {
                busy = busy - entry.id
            }
        }
    }
}
