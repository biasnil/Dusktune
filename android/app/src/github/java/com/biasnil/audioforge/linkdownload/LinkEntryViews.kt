package com.biasnil.audioforge.linkdownload

import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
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
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.selection.toggleable
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.Checkbox
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.produceState
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import com.biasnil.audioforge.R
import com.biasnil.audioforge.data.RemoteImages
import com.biasnil.audioforge.data.TitleSuggestion
import com.biasnil.audioforge.data.formatTime
import com.biasnil.audioforge.ui.AppIcons

/** Checkbox, number, picture, title and uploader (or the suggested artist and title). */
@Composable
internal fun LinkEntryRow(
    entry: LinkEntry,
    number: Int,
    showCheckbox: Boolean,
    checked: Boolean,
    onCheckedChange: (Boolean) -> Unit,
    suggestion: TitleSuggestion?,
    edited: SongTags?,
    onReview: () -> Unit,
) {
    Row(
        Modifier
            .fillMaxWidth()
            .heightIn(min = 64.dp)
            .then(
                if (showCheckbox) Modifier.toggleable(
                    value = checked,
                    enabled = !entry.unavailable,
                    role = Role.Checkbox,
                    onValueChange = onCheckedChange,
                ) else Modifier
            )
            .padding(start = 4.dp, end = 8.dp, top = 4.dp, bottom = 4.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        if (showCheckbox) {
            // The row toggles it (one announcement for TalkBack, one big target).
            Checkbox(checked = checked, onCheckedChange = null, enabled = !entry.unavailable, modifier = Modifier.padding(12.dp))
        } else {
            Spacer(Modifier.width(12.dp))
        }
        Text(
            number.toString(),
            style = MaterialTheme.typography.bodySmall,
            color = MaterialTheme.colorScheme.onSurfaceVariant,
            modifier = Modifier.widthIn(min = 28.dp).padding(end = 6.dp),
        )
        LinkThumbnail(entry.thumbnailUrl)
        Spacer(Modifier.width(12.dp))
        LinkEntryText(entry, suggestion, edited, Modifier.weight(1f))
        if (suggestion != null && !entry.unavailable) {
            TextButton(onClick = onReview) { Text(stringResource(R.string.link_review)) }
        }
    }
    HorizontalDivider(Modifier.padding(start = 56.dp), thickness = 0.5.dp, color = MaterialTheme.colorScheme.outlineVariant)
}

@Composable
private fun LinkEntryText(entry: LinkEntry, suggestion: TitleSuggestion?, edited: SongTags?, modifier: Modifier) {
    val title = edited?.title ?: suggestion?.title ?: entry.title
    val subtitle = edited?.artist ?: suggestion?.artist ?: entry.uploader
    Column(modifier) {
        Text(
            title,
            style = MaterialTheme.typography.bodyLarge,
            maxLines = 2,
            overflow = TextOverflow.Ellipsis,
            color = if (entry.unavailable) MaterialTheme.colorScheme.onSurfaceVariant else MaterialTheme.colorScheme.onSurface,
        )
        val details = listOfNotNull(
            subtitle.ifEmpty { null },
            entry.durationSeconds?.let { formatTime(it * 1000L) },
            if (entry.unavailable) stringResource(R.string.link_unavailable) else null,
        ).joinToString(" · ")
        if (details.isNotEmpty()) {
            Text(details, style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant, maxLines = 1, overflow = TextOverflow.Ellipsis)
        }
        val note = when {
            edited != null -> stringResource(R.string.link_title_edited)
            suggestion?.needsReview == true -> stringResource(R.string.link_title_check)
            suggestion?.changed == true -> stringResource(R.string.link_title_suggested)
            else -> null
        }
        if (note != null && !entry.unavailable) {
            Text(
                note,
                style = MaterialTheme.typography.labelSmall,
                color = if (suggestion?.needsReview == true && edited == null) MaterialTheme.colorScheme.error else MaterialTheme.colorScheme.primary,
            )
        }
    }
}

/** A 16:9 picture from the playlist listing: a music note until it loads, or if there's none. */
@Composable
private fun LinkThumbnail(url: String?) {
    val widthPx = with(LocalDensity.current) { 64.dp.roundToPx() }
    // Loads when the row comes on screen; leaving the screen cancels it (produceState's coroutine).
    val retries by RemoteImages.retries.collectAsStateWithLifecycle()
    val bitmap by produceState(url?.let { RemoteImages.cached(it, widthPx) }, url, retries) {
        if (value == null && url != null) value = RemoteImages.load(url, widthPx)
    }
    Box(
        Modifier
            .size(width = 64.dp, height = 36.dp)
            .clip(RoundedCornerShape(4.dp))
            .background(MaterialTheme.colorScheme.surfaceVariant),
        contentAlignment = Alignment.Center,
    ) {
        val image = bitmap?.let { remember(it) { it.asImageBitmap() } }
        if (image != null) {
            Image(image, contentDescription = null, contentScale = ContentScale.Crop, modifier = Modifier.fillMaxSize())
        } else {
            Icon(AppIcons.MusicNote, contentDescription = null, tint = MaterialTheme.colorScheme.onSurfaceVariant.copy(alpha = 0.6f), modifier = Modifier.size(18.dp))
        }
    }
}

/** Review details: the original name, the artist and title to save (editable), Swap, and what was removed. */
@Composable
internal fun TitleReviewDialog(
    entry: LinkEntry,
    suggestion: TitleSuggestion,
    current: SongTags,
    edited: Boolean,
    onSave: (SongTags) -> Unit,
    onResetToSuggestion: () -> Unit,
    onDismiss: () -> Unit,
) {
    var artist by remember(entry.key) { mutableStateOf(current.artist.orEmpty()) }
    var title by remember(entry.key) { mutableStateOf(current.title) }
    AlertDialog(
        onDismissRequest = onDismiss,
        title = { Text(stringResource(R.string.link_review_title)) },
        text = {
            Column(Modifier.verticalScroll(rememberScrollState())) {
                Text(stringResource(R.string.link_review_original), style = MaterialTheme.typography.labelMedium, color = MaterialTheme.colorScheme.onSurfaceVariant)
                Text(entry.title, style = MaterialTheme.typography.bodyMedium)
                if (suggestion.removed.isNotEmpty()) {
                    Text(
                        stringResource(R.string.link_review_removed, suggestion.removed.joinToString(", ")),
                        style = MaterialTheme.typography.bodySmall,
                        color = MaterialTheme.colorScheme.onSurfaceVariant,
                        modifier = Modifier.padding(top = 4.dp),
                    )
                }
                if (suggestion.needsReview) {
                    Text(
                        stringResource(R.string.link_review_check_note),
                        style = MaterialTheme.typography.bodySmall,
                        color = MaterialTheme.colorScheme.error,
                        modifier = Modifier.padding(top = 4.dp),
                    )
                }
                OutlinedTextField(
                    value = artist,
                    onValueChange = { artist = it },
                    label = { Text(stringResource(R.string.link_review_artist)) },
                    singleLine = true,
                    modifier = Modifier.fillMaxWidth().padding(top = 12.dp),
                )
                Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.Center) {
                    TextButton(onClick = { val a = artist; artist = title; title = a }) {
                        Icon(AppIcons.Swap, contentDescription = null, modifier = Modifier.size(18.dp))
                        Spacer(Modifier.width(6.dp))
                        Text(stringResource(R.string.link_review_swap))
                    }
                }
                OutlinedTextField(
                    value = title,
                    onValueChange = { title = it },
                    label = { Text(stringResource(R.string.link_review_song_title)) },
                    singleLine = true,
                    modifier = Modifier.fillMaxWidth(),
                )
                if (edited) {
                    TextButton(onClick = onResetToSuggestion, modifier = Modifier.padding(top = 4.dp)) {
                        Text(stringResource(R.string.link_review_reset))
                    }
                }
            }
        },
        confirmButton = {
            TextButton(
                // Left blank when it wasn't known: still not known, rather than cleared.
                onClick = { onSave(SongTags(artist.trim().ifEmpty { if (current.artist == null) null else "" }, title.trim())) },
                enabled = title.isNotBlank(),
            ) { Text(stringResource(R.string.save)) }
        },
        dismissButton = { TextButton(onClick = onDismiss) { Text(stringResource(R.string.cancel)) } },
    )
}
