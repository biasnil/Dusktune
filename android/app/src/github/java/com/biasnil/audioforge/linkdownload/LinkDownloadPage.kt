package com.biasnil.audioforge.linkdownload

import androidx.activity.compose.LocalActivity
import androidx.annotation.StringRes
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.LazyListScope
import androidx.compose.foundation.lazy.itemsIndexed
import androidx.compose.foundation.text.KeyboardActions
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.material3.Button
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.FilterChip
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Scaffold
import androidx.compose.material3.Switch
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.produceState
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.Saver
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalClipboardManager
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalSoftwareKeyboardController
import androidx.compose.ui.res.pluralStringResource
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import com.biasnil.audioforge.R
import com.biasnil.audioforge.data.ArtistNames
import com.biasnil.audioforge.data.LinkTarget
import com.biasnil.audioforge.data.TitleCleaner
import com.biasnil.audioforge.data.TitleRules
import com.biasnil.audioforge.data.TitleSuggestion
import com.biasnil.audioforge.ui.AppIcons
import com.biasnil.audioforge.ui.CenteredText
import com.biasnil.audioforge.ui.DetailTopBar
import com.biasnil.audioforge.ui.InfoButton
import com.biasnil.audioforge.ui.LocalAppContainer
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext

/**
 * Download from link: paste (or share from another app) a link, or type
 * words to search YouTube; see what's behind it; download it as songs or as
 * an audiobook. One download at a time.
 *
 * What's picked is kept by each entry's key, so scrolling a playlist of any
 * size, or a missing picture, never loses it. Songs show the artist and
 * title smart title detection suggests; what the user edits is saved instead.
 */
@Composable
fun LinkDownloadPage(startTarget: LinkTarget, sharedLink: String?, onBack: () -> Unit) {
    val container = LocalAppContainer.current
    val context = LocalContext.current
    val keyboard = LocalSoftwareKeyboardController.current
    val job by LinkDownloads.job.collectAsStateWithLifecycle()
    val settings by container.store.settings.collectAsStateWithLifecycle()

    var link by rememberSaveable { mutableStateOf(sharedLink.orEmpty()) }
    var target by rememberSaveable { mutableStateOf(startTarget) }
    val lookup = rememberSaveable(saver = LookupSaver) { LinkDownloads.newLookup(sharedLink) }
    val state by lookup.state.collectAsStateWithLifecycle()
    var reviewing by remember { mutableStateOf<LinkEntry?>(null) }
    var asOneBook by rememberSaveable { mutableStateOf(true) }

    fun look(url: String = link) {
        keyboard?.hide()
        lookup.look(container.appScope, url) { LinkDownloads.look(context.applicationContext, it) }
    }
    LookupEffects(lookup, onLook = { look(it) })
    val names = rememberLinkNames(settings.titleRules)
    val smart = target == LinkTarget.Songs && settings.titleRules.enabled

    fun download(found: LinkInfo) {
        val edits = state.edits
        LinkDownloads.start(
            context, container.appScope, container.library, found,
            entries = found.entries.filter { state.isPicked(it) },
            target = target,
            asOneBook = asOneBook,
            tags = { entry -> if (smart) names.tags(entry, edits[entry.key]) else null },
        )
    }

    Scaffold(topBar = { DetailTopBar(stringResource(R.string.link_title), onBack) }) { innerPadding ->
        LazyColumn(Modifier.padding(innerPadding).fillMaxSize()) {
            item(key = "link") {
                Column(Modifier.padding(horizontal = 16.dp)) {
                    LinkField(link, onChange = { link = it }, onLook = { look() }, onPaste = { link = it; look() })
                    LinkTargetRow(target, onPick = { target = it }) {
                        Button(onClick = { look() }, enabled = link.isNotBlank() && !state.looking) { Text(stringResource(if (isSearch(link)) R.string.link_search else R.string.link_look)) }
                    }
                }
            }
            job?.let { item(key = "job") { LinkJobStatus(it) } }

            val found = state.info
            if (found == null || found.entries.isEmpty()) {
                noEntriesItem(state)
            } else {
                val several = found.entries.size > 1 || found.search // nothing found is picked by itself
                item(key = "summary") {
                    Column(Modifier.padding(horizontal = 16.dp)) {
                        LinkListHeader(state, found, several)
                        if (target == LinkTarget.Audiobooks && found.playlistTitle != null) OneBookSwitch(asOneBook, onChange = { asOneBook = it })
                        LinkListButtons(
                            state = state,
                            found = found,
                            several = several,
                            canStart = !LinkDownloads.isRunning && job?.finished != false,
                            onDownload = { download(found) },
                            lookup = lookup,
                        )
                    }
                }
                itemsIndexed(found.entries, key = { _, entry -> entry.key }, contentType = { _, _ -> "entry" }) { index, entry ->
                    LinkEntryRow(
                        entry = entry,
                        number = entry.playlistIndex ?: (index + 1),
                        showCheckbox = several,
                        checked = state.isPicked(entry),
                        onCheckedChange = { on -> lookup.pick(entry, on) },
                        suggestion = if (smart) remember(entry, names) { names.suggestion(entry) } else null,
                        edited = state.edits[entry.key],
                        onReview = { reviewing = entry },
                    )
                }
            }
            item(key = "rights") { LinkRightsNote(state.info) }
        }
    }

    reviewing?.let { ReviewEntry(it, names, lookup, state, onClose = { reviewing = null }) }
}

@Composable
private fun ReviewEntry(entry: LinkEntry, names: LinkNames, lookup: LinkLookup, state: LinkLookupState, onClose: () -> Unit) {
    fun save(tags: SongTags?) {
        lookup.edit(entry, tags)
        onClose()
    }
    TitleReviewDialog(
        entry = entry,
        suggestion = names.suggestion(entry),
        current = names.tags(entry, state.edits[entry.key]) ?: SongTags(null, entry.title),
        edited = entry.key in state.edits,
        onSave = { save(it) },
        onResetToSuggestion = { save(null) },
        onDismiss = onClose,
    )
}

@Composable
private fun LinkRightsNote(info: LinkInfo?) {
    val context = LocalContext.current
    Text(
        stringResource(R.string.link_rights, remember(info) { YtDlp.version(context) }.orEmpty()),
        style = MaterialTheme.typography.bodySmall,
        color = MaterialTheme.colorScheme.onSurfaceVariant,
        modifier = Modifier.padding(16.dp),
    )
}

@Composable
private fun LookupEffects(lookup: LinkLookup, onLook: (String) -> Unit) {
    // Shared from another app, or back after the app was closed: look it up straight away.
    LaunchedEffect(lookup) {
        val start = lookup.state.value
        if (start.info == null && !start.looking && !start.failed) start.asked?.let { onLook(it) }
    }
    // Leaving the page stops its look-up; turning the phone doesn't.
    val activity = LocalActivity.current
    DisposableEffect(lookup) {
        onDispose { if (activity?.isChangingConfigurations != true) lookup.stop() }
    }
}

/** Works out the artist and title of an entry with smart title detection. */
private class LinkNames(private val rules: TitleRules, private val knownArtists: Set<String>, private val names: ArtistNames?) {
    fun suggestion(entry: LinkEntry): TitleSuggestion = TitleCleaner.suggest(entry.title, entry.uploader, rules, knownArtists, names)

    fun tags(entry: LinkEntry, edit: SongTags?): SongTags? = songTags(entry, edit, rules, knownArtists, names)
}

@Composable
private fun rememberLinkNames(rules: TitleRules): LinkNames {
    val container = LocalAppContainer.current
    val context = LocalContext.current
    // Artists the user already has tell "Title - Artist" from "Artist - Title".
    val songs by container.library.tracks.collectAsStateWithLifecycle()
    val knownArtists by produceState(emptySet<String>(), songs) {
        value = withContext(Dispatchers.Default) { songs.mapTo(HashSet()) { TitleCleaner.artistKey(it.artist) }.apply { removeIf { it.length < 2 } } }
    }
    val names = remember { ArtistTable.open(context) }
    return remember(rules, knownArtists, names) { LinkNames(rules, knownArtists, names) }
}

@Composable
private fun LinkField(link: String, onChange: (String) -> Unit, onLook: () -> Unit, onPaste: (String) -> Unit) {
    val clipboard = LocalClipboardManager.current
    OutlinedTextField(
        value = link,
        onValueChange = onChange,
        placeholder = { Text(stringResource(R.string.link_hint)) },
        singleLine = true,
        keyboardOptions = KeyboardOptions(autoCorrectEnabled = false, keyboardType = KeyboardType.Text, imeAction = ImeAction.Search),
        keyboardActions = KeyboardActions(onSearch = { onLook() }),
        trailingIcon = {
            IconButton(onClick = { clipboard.getText()?.text?.trim()?.takeIf { it.isNotEmpty() }?.let(onPaste) }) {
                Icon(AppIcons.Description, contentDescription = stringResource(R.string.link_paste))
            }
        },
        modifier = Modifier.fillMaxWidth().padding(vertical = 8.dp),
    )
}

@Composable
private fun LinkTargetRow(target: LinkTarget, onPick: (LinkTarget) -> Unit, action: @Composable () -> Unit) {
    Row(verticalAlignment = Alignment.CenterVertically) {
        FilterChip(
            selected = target == LinkTarget.Songs,
            onClick = { onPick(LinkTarget.Songs) },
            label = { Text(stringResource(R.string.link_as_songs)) },
        )
        Spacer(Modifier.width(8.dp))
        FilterChip(
            selected = target == LinkTarget.Audiobooks,
            onClick = { onPick(LinkTarget.Audiobooks) },
            label = { Text(stringResource(R.string.link_as_audiobook)) },
        )
        InfoButton(stringResource(if (target == LinkTarget.Songs) R.string.link_note_songs else R.string.link_note_audiobook))
        Spacer(Modifier.weight(1f))
        action()
    }
}

/** The download running, or the last one's result. */
@Composable
private fun LinkJobStatus(job: LinkJob) {
    Column(Modifier.fillMaxWidth().padding(16.dp)) {
        if (job.finished) FinishedLinkJob(job) else RunningLinkJob(job)
    }
}

@Composable
private fun RunningLinkJob(job: LinkJob) {
    Text(
        stringResource(R.string.link_progress, job.done + job.failed + 1, job.total, job.current.orEmpty()),
        style = MaterialTheme.typography.bodyMedium,
        maxLines = 2,
        overflow = TextOverflow.Ellipsis,
    )
    LinearProgressIndicator(
        progress = { job.progress },
        modifier = Modifier.fillMaxWidth().padding(vertical = 8.dp),
    )
    OutlinedButton(onClick = { LinkDownloads.cancel() }) { Text(stringResource(R.string.link_stop)) }
}

@Composable
private fun FinishedLinkJob(job: LinkJob) {
    val where = stringResource(if (job.target == LinkTarget.Songs) R.string.link_where_songs else R.string.link_where_audiobooks)
    Text(
        when {
            job.cancelled -> stringResource(R.string.link_stopped, job.done)
            job.failed == 0 -> stringResource(R.string.link_done, job.done, where)
            else -> stringResource(R.string.link_done_some_failed, job.done, job.failed, where)
        },
        style = MaterialTheme.typography.bodyMedium,
        color = if (job.failed > 0) MaterialTheme.colorScheme.error else MaterialTheme.colorScheme.onSurface,
    )
    if (job.botCheck) {
        Text(
            stringResource(R.string.link_bot_check),
            style = MaterialTheme.typography.bodyMedium,
            modifier = Modifier.padding(top = 4.dp),
        )
    }
    TextButton(onClick = { LinkDownloads.dismiss() }) { Text(stringResource(R.string.link_ok)) }
}

@StringRes
private fun lookFailedText(state: LinkLookupState): Int = when {
    state.botCheck -> R.string.link_bot_check
    state.asked?.let(::isSearch) == true -> R.string.link_search_failed
    else -> R.string.link_look_failed
}

private fun LazyListScope.noEntriesItem(state: LinkLookupState) {
    val found = state.info
    when {
        // Only while the list is first fetched; a list already shown stays during a new look-up.
        state.looking && found == null -> item(key = "looking") {
            Column(Modifier.fillMaxWidth().padding(32.dp), horizontalAlignment = Alignment.CenterHorizontally) {
                CircularProgressIndicator()
                Spacer(Modifier.size(12.dp))
                CenteredText(stringResource(R.string.link_getting_details))
            }
        }
        state.failed -> item(key = "failed") { CenteredText(stringResource(lookFailedText(state)), Modifier.fillMaxWidth().padding(32.dp)) }
        found != null -> item(key = "nothing") {
            CenteredText(stringResource(if (found.search) R.string.link_search_nothing else R.string.link_nothing), Modifier.fillMaxWidth().padding(32.dp))
        }
    }
}

@Composable
private fun LinkListHeader(state: LinkLookupState, found: LinkInfo, several: Boolean) {
    if (state.looking) LinearProgressIndicator(Modifier.fillMaxWidth().padding(bottom = 8.dp))
    // The list from before stays, with its picks.
    if (state.failed) {
        Text(
            stringResource(lookFailedText(state)),
            style = MaterialTheme.typography.bodyMedium,
            color = MaterialTheme.colorScheme.error,
            modifier = Modifier.padding(bottom = 8.dp),
        )
    }
    found.playlistTitle?.let { Text(it, style = MaterialTheme.typography.titleMedium) }
    if (several) {
        Text(
            pluralStringResource(R.plurals.link_item_count, found.entries.size, found.entries.size),
            style = MaterialTheme.typography.bodyMedium,
            color = MaterialTheme.colorScheme.onSurfaceVariant,
        )
    }
}

@Composable
private fun OneBookSwitch(on: Boolean, onChange: (Boolean) -> Unit) {
    Row(
        Modifier.fillMaxWidth().clickable { onChange(!on) }.padding(vertical = 4.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        Text(stringResource(R.string.link_one_book), style = MaterialTheme.typography.bodyLarge, modifier = Modifier.weight(1f))
        Switch(checked = on, onCheckedChange = onChange)
    }
}

@Composable
private fun LinkListButtons(
    state: LinkLookupState,
    found: LinkInfo,
    several: Boolean,
    canStart: Boolean,
    onDownload: () -> Unit,
    lookup: LinkLookup,
) {
    val downloadable = found.entries.count { !it.unavailable }
    val pickedCount = found.entries.count { state.isPicked(it) }
    Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
        Button(onClick = onDownload, enabled = pickedCount > 0 && canStart) {
            Icon(AppIcons.Download, contentDescription = null, modifier = Modifier.size(18.dp))
            Spacer(Modifier.width(8.dp))
            Text(stringResource(R.string.link_download, pickedCount))
        }
        if (several) {
            val selectAllDescription = pluralStringResource(R.plurals.link_select_all_description, downloadable, downloadable)
            TextButton(
                onClick = { lookup.pickAll() },
                enabled = pickedCount < downloadable,
                modifier = Modifier.semantics { contentDescription = selectAllDescription },
            ) { Text(stringResource(R.string.select_all)) }
            TextButton(onClick = { lookup.pickNone() }, enabled = pickedCount > 0) {
                Text(stringResource(R.string.link_clear))
            }
        }
    }
}

private val LookupSaver = Saver<LinkLookup, String>(
    save = { it.encode() },
    restore = { LinkDownloads.restoreLookup(it) },
)
