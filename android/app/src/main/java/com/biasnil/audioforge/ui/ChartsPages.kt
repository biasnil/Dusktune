package com.biasnil.audioforge.ui

import android.Manifest
import android.content.Context
import android.content.Intent
import android.os.Build
import android.provider.Settings
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.layout.Arrangement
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
import androidx.compose.foundation.selection.toggleable
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.FilterChip
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.Switch
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import com.biasnil.audioforge.R
import com.biasnil.audioforge.charts.ChartCheckWorker
import com.biasnil.audioforge.charts.canNotify
import com.biasnil.audioforge.data.ChartEntry
import com.biasnil.audioforge.data.ChartKind
import com.biasnil.audioforge.data.defaultChartCountry
import kotlinx.coroutines.launch
import java.net.URLEncoder

/**
 * The Charts tab: Apple Music's Top songs or Top albums for a country. A
 * song's actions open another app; nothing is downloaded. The bell in the
 * title follows the chart, whose new entries then get a New label.
 */
@Composable
fun ChartsTab() {
    val container = LocalAppContainer.current
    val context = LocalContext.current
    val store = container.store
    val repo = container.charts
    val settings by store.settings.collectAsStateWithLifecycle()
    val follows by repo.follows.collectAsStateWithLifecycle()
    val kind = settings.chartKind
    val country = settings.chartCountry.ifEmpty { defaultChartCountry() }
    val follow = follows[repo.key(kind, country)]
    var picking by remember { mutableStateOf(false) }
    var actionsFor by remember { mutableStateOf<ChartEntry?>(null) }

    // Following and "Notify me" decide whether the daily check runs.
    LaunchedEffect(follows.keys, settings.chartNotifications) {
        if (follows.isNotEmpty() || settings.chartNotifications) ChartCheckWorker.sync(context.applicationContext, container)
    }
    val open = rememberOpenChart(
        kind = kind,
        country = country,
        savedCountry = { settings.chartCountry },
        saveCountry = { saved -> store.update { it.copy(chartCountry = saved) } },
    )

    LazyColumn(Modifier.fillMaxSize()) {
        item(key = "choose") {
            Column(Modifier.padding(horizontal = 16.dp)) {
                ChartKindChips(kind, onPick = { option -> store.update { it.copy(chartKind = option) } })
                ChartCountryRow(
                    title = stringResource(if (kind == ChartKind.Albums) R.string.chart_top_albums else R.string.chart_top_songs),
                    country = country,
                    onChange = { picking = true },
                )
                if (follow != null) {
                    if (!settings.chartNotifications) Text(
                        stringResource(R.string.chart_following_note),
                        style = MaterialTheme.typography.bodySmall,
                        color = MaterialTheme.colorScheme.onSurfaceVariant,
                    )
                    ChartNotifyRow(settings.chartNotifications) { on -> store.update { it.copy(chartNotifications = on) } }
                }
            }
        }
        chartBody(
            open = open,
            newIds = follow?.newIds.orEmpty(),
            placeholder = if (kind == ChartKind.Albums) AppIcons.Album else AppIcons.MusicNote,
            onClick = { actionsFor = it },
        )
        item(key = "source") { ChartSourceNote() }
    }

    if (picking) {
        CountryPickerDialog(
            current = settings.chartCountry,
            onPick = { picked ->
                picking = false
                store.update { it.copy(chartCountry = picked) }
            },
            onDismiss = { picking = false },
        )
    }
    actionsFor?.let { entry ->
        ChartEntryActions(
            entry = entry,
            onOpenApple = {
                actionsFor = null
                entry.url?.let { openLink(context, it) }
            },
            onFindOnYouTube = {
                actionsFor = null
                openYouTubeSearch(context, entry)
            },
            onDismiss = { actionsFor = null },
        )
    }
}

@Composable
private fun ChartKindChips(kind: ChartKind, onPick: (ChartKind) -> Unit) {
    Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
        listOf(ChartKind.Songs to R.string.chart_top_songs, ChartKind.Albums to R.string.chart_top_albums).forEach { (option, label) ->
            FilterChip(
                selected = kind == option,
                onClick = { onPick(option) },
                label = { Text(stringResource(label)) },
            )
        }
    }
}

/**
 * "Notify me about new songs", for all followed charts. Android is only
 * asked for permission when it's turned on; if that's refused it stays off,
 * with a way to the system settings, and the New labels work all the same.
 */
@Composable
private fun ChartNotifyRow(on: Boolean, onChange: (Boolean) -> Unit) {
    val context = LocalContext.current
    var refused by remember { mutableStateOf(false) }
    val ask = rememberLauncherForActivityResult(ActivityResultContracts.RequestPermission()) {
        if (canNotify(context)) onChange(true) else refused = true
    }
    fun change(wanted: Boolean) = when {
        !wanted -> onChange(false)
        canNotify(context) -> onChange(true)
        Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU -> ask.launch(Manifest.permission.POST_NOTIFICATIONS)
        else -> refused = true
    }
    Row(
        Modifier
            .fillMaxWidth()
            .heightIn(min = 56.dp)
            .toggleable(value = on, role = Role.Switch, onValueChange = ::change),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        Column(Modifier.weight(1f).padding(end = 12.dp)) {
            Text(stringResource(R.string.chart_notify))
            Text(
                stringResource(R.string.chart_notify_note),
                style = MaterialTheme.typography.bodySmall,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
            )
        }
        Switch(checked = on, onCheckedChange = null)
    }
    if (refused) {
        AlertDialog(
            onDismissRequest = { refused = false },
            text = { Text(stringResource(R.string.chart_notify_refused)) },
            confirmButton = {
                TextButton(onClick = {
                    refused = false
                    context.startActivity(
                        Intent(Settings.ACTION_APP_NOTIFICATION_SETTINGS).putExtra(Settings.EXTRA_APP_PACKAGE, context.packageName)
                    )
                }) { Text(stringResource(R.string.chart_notify_open_settings)) }
            },
            dismissButton = { TextButton(onClick = { refused = false }) { Text(stringResource(R.string.cancel)) } },
        )
    }
}

/** The Charts title-bar bell: Follow this chart / Stop following. */
@Composable
fun ChartsHeaderActions() {
    val container = LocalAppContainer.current
    val trackActions = LocalTrackActions.current
    val context = LocalContext.current
    val settings by container.store.settings.collectAsStateWithLifecycle()
    val follows by container.charts.follows.collectAsStateWithLifecycle()
    val kind = settings.chartKind
    val country = settings.chartCountry.ifEmpty { defaultChartCountry() }
    val followed = container.charts.key(kind, country) in follows
    IconButton(onClick = {
        if (followed) {
            container.charts.unfollow(kind, country)
            trackActions.showMessage(context.getString(R.string.chart_unfollowed))
        } else {
            container.charts.follow(kind, country)
            trackActions.showMessage(context.getString(R.string.chart_followed))
        }
    }) {
        Icon(
            if (followed) AppIcons.Bell else AppIcons.BellOutline,
            contentDescription = stringResource(if (followed) R.string.chart_unfollow else R.string.chart_follow),
            tint = if (followed) MaterialTheme.colorScheme.primary else MaterialTheme.colorScheme.onSurfaceVariant,
        )
    }
}

/** A chart song's two choices; both open another app, and the chart stays where it was. */
@Composable
private fun ChartEntryActions(entry: ChartEntry, onOpenApple: () -> Unit, onFindOnYouTube: () -> Unit, onDismiss: () -> Unit) {
    AlertDialog(
        onDismissRequest = onDismiss,
        title = { Text(entry.title, maxLines = 2, overflow = TextOverflow.Ellipsis) },
        text = {
            Column {
                Text(entry.artist, color = MaterialTheme.colorScheme.onSurfaceVariant)
                Spacer(Modifier.size(16.dp))
                if (entry.url != null) {
                    OutlinedButton(onClick = onOpenApple, modifier = Modifier.fillMaxWidth()) {
                        Icon(AppIcons.OpenInNew, contentDescription = null, modifier = Modifier.size(18.dp))
                        Spacer(Modifier.width(8.dp))
                        Text(stringResource(R.string.chart_open_apple))
                    }
                }
                OutlinedButton(onClick = onFindOnYouTube, modifier = Modifier.fillMaxWidth()) {
                    Icon(AppIcons.Search, contentDescription = null, modifier = Modifier.size(18.dp))
                    Spacer(Modifier.width(8.dp))
                    Text(stringResource(R.string.chart_find_youtube))
                }
                Text(
                    stringResource(R.string.chart_find_youtube_note),
                    style = MaterialTheme.typography.bodySmall,
                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                    modifier = Modifier.padding(top = 8.dp),
                )
            }
        },
        confirmButton = {},
        dismissButton = { TextButton(onClick = onDismiss) { Text(stringResource(R.string.cancel)) } },
    )
}

/**
 * Opens YouTube's own search for the song (the YouTube app if it's
 * installed, else the browser), so the user picks the right video there.
 * Only artist and title are sent; nothing is downloaded or played here.
 */
private fun openYouTubeSearch(context: Context, entry: ChartEntry) {
    val query = URLEncoder.encode("${entry.artist} ${entry.title}".trim(), "UTF-8")
    openLink(context, "https://www.youtube.com/results?search_query=$query")
}
