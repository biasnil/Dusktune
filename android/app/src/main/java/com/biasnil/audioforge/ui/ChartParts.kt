package com.biasnil.audioforge.ui

import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.LazyListScope
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.lazy.itemsIndexed
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.Button
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Icon
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.compose.LocalLifecycleOwner
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import androidx.lifecycle.repeatOnLifecycle
import com.biasnil.audioforge.R
import com.biasnil.audioforge.data.CHART_COUNTRIES
import com.biasnil.audioforge.data.CachedChart
import com.biasnil.audioforge.data.ChartEntry
import com.biasnil.audioforge.data.ChartKind
import com.biasnil.audioforge.data.ChartLoad
import com.biasnil.audioforge.data.RemoteImages
import com.biasnil.audioforge.data.defaultChartCountry
import java.time.Instant
import java.time.LocalDate
import java.time.ZoneId
import java.time.format.DateTimeFormatter
import java.time.format.FormatStyle
import java.util.Locale

/** A country's name in the app's language ("United Kingdom", "Royaume-Uni"). */
private fun countryName(code: String): String =
    Locale("", code.uppercase(Locale.ROOT)).getDisplayCountry(Locale.getDefault()).ifEmpty { code.uppercase(Locale.ROOT) }

internal class OpenChart(
    val chart: CachedChart?,
    val today: LocalDate,
    val loading: Boolean,
    status: ChartLoad?,
    val onRetry: () -> Unit,
) {
    val failed = status == ChartLoad.Failed
    val unsupported = status == ChartLoad.Unsupported
}

/**
 * Opens a chart, from the cache when it's from today (Apple is asked at most
 * once a day). [savedCountry] is the one in the settings, "" = the phone's.
 */
@Composable
internal fun rememberOpenChart(
    kind: ChartKind,
    country: String,
    savedCountry: () -> String,
    saveCountry: (String) -> Unit,
): OpenChart {
    val trackActions = LocalTrackActions.current
    val repo = LocalAppContainer.current.charts
    val charts by repo.charts.collectAsStateWithLifecycle()
    val loadingKeys by repo.loading.collectAsStateWithLifecycle()
    val key = repo.key(kind, country)
    /** The last country whose chart loaded: Change country goes back to it if the new one has none. */
    var lastGoodCountry by rememberSaveable { mutableStateOf(savedCountry()) }
    var status by remember(key) { mutableStateOf<ChartLoad?>(null) }
    var retry by remember { mutableIntStateOf(0) }
    var today by remember { mutableStateOf(LocalDate.now()) }
    val lifecycleOwner = LocalLifecycleOwner.current
    val unsupportedMessage = stringResource(R.string.chart_unsupported_country)

    // Each time the app comes back too: the page may have been left open since yesterday.
    LaunchedEffect(key, retry, lifecycleOwner) {
        lifecycleOwner.repeatOnLifecycle(Lifecycle.State.RESUMED) {
            today = LocalDate.now()
            val result = repo.open(kind, country)
            repo.markViewed(kind, country)
            status = result
            when (result) {
                ChartLoad.Unsupported -> if (repo.chart(kind, country) == null && savedCountry() != lastGoodCountry) {
                    trackActions.showMessage(unsupportedMessage)
                    saveCountry(lastGoodCountry)
                }
                ChartLoad.Fresh, ChartLoad.Updated -> lastGoodCountry = savedCountry()
                ChartLoad.Failed -> Unit
            }
        }
    }
    return OpenChart(
        chart = charts[key],
        today = today,
        loading = key in loadingKeys,
        status = status,
        onRetry = {
            RemoteImages.retryFailed()
            retry++
        },
    )
}

/** "Top songs — United Kingdom" and Change country. */
@Composable
internal fun ChartCountryRow(title: String, country: String, onChange: () -> Unit) {
    Row(Modifier.fillMaxWidth().padding(top = 8.dp), verticalAlignment = Alignment.CenterVertically) {
        Text(
            stringResource(R.string.chart_title_country, title, countryName(country)),
            style = MaterialTheme.typography.titleMedium,
            fontWeight = FontWeight.SemiBold,
            modifier = Modifier.weight(1f),
        )
        TextButton(onClick = onChange) { Text(stringResource(R.string.chart_change_country)) }
    }
}

/** The ranked list, or loading / offline: cached entries always stay visible while a refresh runs. */
internal fun LazyListScope.chartBody(
    open: OpenChart,
    newIds: Set<String>,
    placeholder: ImageVector,
    onClick: (ChartEntry) -> Unit,
    trailing: (@Composable (ChartEntry) -> Unit)? = null,
) {
    val chart = open.chart
    if (chart == null) {
        item(key = "state") { NoChartYet(open) }
        return
    }
    item(key = "updated") {
        Column(Modifier.padding(horizontal = 16.dp)) {
            Text(
                updatedText(chart.fetchedMs, open.today) + if (open.failed) " · " + stringResource(R.string.chart_refresh_failed) else "",
                style = MaterialTheme.typography.bodySmall,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
            )
            if (open.loading) LinearProgressIndicator(Modifier.fillMaxWidth().padding(top = 4.dp))
            if (open.failed && !open.loading) TextButton(onClick = open.onRetry) { Text(stringResource(R.string.podcast_try_again)) }
        }
    }
    itemsIndexed(chart.entries, key = { _, entry -> "e:" + entry.id }) { index, entry ->
        ChartRow(index + 1, entry, isNew = entry.id in newIds, placeholder = placeholder, onClick = { onClick(entry) }, trailing = trailing)
    }
}

@Composable
private fun NoChartYet(open: OpenChart) {
    Column(Modifier.fillMaxWidth().padding(32.dp), horizontalAlignment = Alignment.CenterHorizontally) {
        if (open.unsupported && !open.loading) {
            CenteredText(stringResource(R.string.chart_unsupported_country))
        } else if (open.failed && !open.loading) {
            CenteredText(stringResource(R.string.chart_offline))
            Spacer(Modifier.size(16.dp))
            Button(onClick = open.onRetry) { Text(stringResource(R.string.podcast_try_again)) }
        } else {
            CircularProgressIndicator()
        }
    }
}

@Composable
private fun ChartRow(
    rank: Int,
    entry: ChartEntry,
    isNew: Boolean,
    placeholder: ImageVector,
    onClick: () -> Unit,
    trailing: (@Composable (ChartEntry) -> Unit)?,
) {
    val rankLabel = stringResource(R.string.chart_rank, rank)
    Row(
        Modifier
            .fillMaxWidth()
            .clickable(onClick = onClick)
            .heightIn(min = 64.dp)
            .padding(start = 8.dp, end = 8.dp, top = 6.dp, bottom = 6.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        Text(
            rank.toString(),
            style = MaterialTheme.typography.titleSmall,
            color = MaterialTheme.colorScheme.onSurfaceVariant,
            modifier = Modifier
                .widthIn(min = 32.dp)
                .semantics { contentDescription = rankLabel },
        )
        RemoteArtwork(entry.artworkUrl, 56.dp, placeholder = placeholder)
        Spacer(Modifier.width(12.dp))
        ChartEntryText(entry, isNew, Modifier.weight(1f))
        trailing?.invoke(entry)
    }
    HorizontalDivider(Modifier.padding(start = 108.dp), thickness = 0.5.dp, color = MaterialTheme.colorScheme.outlineVariant)
}

@Composable
private fun ChartEntryText(entry: ChartEntry, isNew: Boolean, modifier: Modifier) {
    val explicitLabel = stringResource(R.string.chart_explicit)
    Column(modifier) {
        Text(entry.title, style = MaterialTheme.typography.bodyLarge, maxLines = 2, overflow = TextOverflow.Ellipsis)
        Row(verticalAlignment = Alignment.CenterVertically) {
            if (entry.explicit) {
                Text(
                    "E",
                    style = MaterialTheme.typography.labelSmall,
                    color = MaterialTheme.colorScheme.surface,
                    modifier = Modifier
                        .padding(end = 4.dp)
                        .clip(RoundedCornerShape(2.dp))
                        .background(MaterialTheme.colorScheme.onSurfaceVariant)
                        .padding(horizontal = 3.dp)
                        .semantics { contentDescription = explicitLabel },
                )
            }
            Text(
                entry.artist,
                style = MaterialTheme.typography.bodySmall,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
                maxLines = 1,
                overflow = TextOverflow.Ellipsis,
            )
        }
        if (isNew) {
            Text(stringResource(R.string.chart_new), style = MaterialTheme.typography.labelSmall, color = MaterialTheme.colorScheme.primary, fontWeight = FontWeight.Bold)
        }
    }
}

/** Updated today / Updated yesterday / Updated 26 Oct 2026. */
@Composable
private fun updatedText(fetchedMs: Long, today: LocalDate): String {
    val day = Instant.ofEpochMilli(fetchedMs).atZone(ZoneId.systemDefault()).toLocalDate()
    return when (day) {
        today -> stringResource(R.string.chart_updated_today)
        today.minusDays(1) -> stringResource(R.string.chart_updated_yesterday)
        else -> stringResource(R.string.chart_updated_on, day.format(DateTimeFormatter.ofLocalizedDate(FormatStyle.MEDIUM)))
    }
}

@Composable
internal fun ChartSourceNote() {
    Text(
        stringResource(R.string.chart_source_note),
        style = MaterialTheme.typography.bodySmall,
        color = MaterialTheme.colorScheme.onSurfaceVariant,
        modifier = Modifier.padding(16.dp),
    )
}

/** Change country: a searchable list in the app's language, with the phone's own country first. */
@Composable
internal fun CountryPickerDialog(current: String, onPick: (String) -> Unit, onDismiss: () -> Unit) {
    var query by remember { mutableStateOf("") }
    val countries = remember { CHART_COUNTRIES.map { it to countryName(it) }.sortedBy { it.second } }
    val shown = remember(query) {
        val q = normalizeForSearch(query)
        if (q.isEmpty()) countries else countries.filter { (code, name) -> normalizeForSearch(name).contains(q) || code == q }
    }
    AlertDialog(
        onDismissRequest = onDismiss,
        title = { Text(stringResource(R.string.chart_change_country)) },
        text = {
            Column {
                OutlinedTextField(
                    value = query,
                    onValueChange = { query = it },
                    placeholder = { Text(stringResource(R.string.chart_country_search)) },
                    leadingIcon = { Icon(AppIcons.Search, contentDescription = null) },
                    singleLine = true,
                    modifier = Modifier.fillMaxWidth(),
                )
                LazyColumn(Modifier.heightIn(max = 360.dp).padding(top = 8.dp)) {
                    if (query.isBlank()) {
                        item(key = "phone") {
                            CountryOption(
                                stringResource(R.string.chart_country_phone, countryName(defaultChartCountry())),
                                selected = current.isEmpty(),
                            ) { onPick("") }
                        }
                    }
                    items(shown, key = { it.first }) { (code, name) ->
                        CountryOption(name, selected = current == code) { onPick(code) }
                    }
                }
            }
        },
        confirmButton = {},
        dismissButton = { TextButton(onClick = onDismiss) { Text(stringResource(R.string.cancel)) } },
    )
}

@Composable
private fun CountryOption(name: String, selected: Boolean, onClick: () -> Unit) {
    Row(
        Modifier
            .fillMaxWidth()
            .clickable(onClick = onClick)
            .heightIn(min = 48.dp)
            .padding(horizontal = 8.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        Text(name, modifier = Modifier.weight(1f), color = if (selected) MaterialTheme.colorScheme.primary else MaterialTheme.colorScheme.onSurface)
        if (selected) Icon(AppIcons.Check, contentDescription = null, tint = MaterialTheme.colorScheme.primary)
    }
}
