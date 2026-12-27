package com.biasnil.audioforge.ui

import android.content.ActivityNotFoundException
import android.content.Context
import android.content.Intent
import android.provider.Settings
import androidx.annotation.StringRes
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.Button
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.LiveRegionMode
import androidx.compose.ui.semantics.clearAndSetSemantics
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.liveRegion
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.unit.dp
import com.biasnil.audioforge.R
import com.biasnil.audioforge.sync.LinkProblem

// What the steps of the Sync page are made of

/** A step's page: scrolls when the text is large or the phone lies on its side. */
@Composable
internal fun StepColumn(modifier: Modifier, center: Boolean = false, content: @Composable ColumnScope.() -> Unit) {
    Column(
        modifier
            .fillMaxSize()
            .verticalScroll(rememberScrollState())
            .padding(16.dp),
        horizontalAlignment = if (center) Alignment.CenterHorizontally else Alignment.Start,
        verticalArrangement = Arrangement.spacedBy(12.dp),
        content = content,
    )
}

/** What happened or what to do now. Read out when it changes. */
@Composable
internal fun StepTitle(text: String, modifier: Modifier = Modifier, error: Boolean = false) {
    Text(
        text,
        style = MaterialTheme.typography.titleLarge,
        color = if (error) MaterialTheme.colorScheme.error else MaterialTheme.colorScheme.onSurface,
        modifier = modifier.semantics {
            heading()
            liveRegion = LiveRegionMode.Polite
        },
    )
}

@Composable
internal fun StepText(text: String, modifier: Modifier = Modifier) {
    Text(text, style = MaterialTheme.typography.bodyLarge, color = MaterialTheme.colorScheme.onSurfaceVariant, modifier = modifier)
}

@Composable
internal fun MainButton(text: String, onClick: () -> Unit, modifier: Modifier = Modifier, enabled: Boolean = true) {
    Button(onClick = onClick, enabled = enabled, modifier = modifier.fillMaxWidth().heightIn(min = 48.dp)) { Text(text) }
}

@Composable
internal fun OtherButton(text: String, onClick: () -> Unit, modifier: Modifier = Modifier) {
    OutlinedButton(onClick = onClick, modifier = modifier.fillMaxWidth().heightIn(min = 48.dp)) { Text(text) }
}

@Composable
internal fun ConfirmDialog(title: String, text: String, action: String, onConfirm: () -> Unit, onClose: () -> Unit) {
    AlertDialog(
        onDismissRequest = onClose,
        title = { Text(title) },
        text = { Text(text, Modifier.verticalScroll(rememberScrollState())) },
        confirmButton = {
            TextButton(onClick = {
                onClose()
                onConfirm()
            }) { Text(action) }
        },
        dismissButton = { TextButton(onClick = onClose) { Text(stringResource(R.string.cancel)) } },
    )
}

internal fun openScreen(context: Context, intent: Intent) {
    try {
        context.startActivity(intent)
    } catch (e: ActivityNotFoundException) {
        // A phone without that settings page: the text on screen says what to do.
    }
}

@Composable
internal fun WifiSettingsButton() {
    val context = LocalContext.current
    OtherButton(stringResource(R.string.sync_wifi_settings), { openScreen(context, Intent(Settings.ACTION_WIFI_SETTINGS)) })
}

/** What went wrong, and what to do about it. */
internal class ProblemWords(@StringRes val title: Int, @StringRes val text: Int, val checks: List<Int> = emptyList())

/** [pairing]: no device is paired yet, so the PC has to show a code as well. */
internal fun problemWords(problem: LinkProblem, pairing: Boolean): ProblemWords = when (problem) {
    LinkProblem.NoWifi -> ProblemWords(R.string.sync_problem_wifi, R.string.sync_problem_wifi_text)
    LinkProblem.NotFound -> ProblemWords(
        R.string.sync_problem_not_found, R.string.sync_problem_not_found_text,
        listOfNotNull(
            R.string.sync_check_open,
            R.string.sync_check_code.takeIf { pairing },
            R.string.sync_check_wifi,
            R.string.sync_check_vpn,
            R.string.sync_check_firewall,
            R.string.sync_check_router,
        ),
    )
    LinkProblem.WrongCode -> ProblemWords(R.string.sync_problem_wrong_code, R.string.sync_problem_wrong_code_text)
    LinkProblem.Expired -> ProblemWords(R.string.sync_problem_expired, R.string.sync_problem_expired_text)
    LinkProblem.NotDusktune -> ProblemWords(R.string.sync_problem_other_code, R.string.sync_problem_other_code_text)
    LinkProblem.UpdateHere -> ProblemWords(R.string.sync_problem_update_here, R.string.sync_problem_update_here_text)
    LinkProblem.UpdateThere -> ProblemWords(R.string.sync_problem_update_there, R.string.sync_problem_update_there_text)
    LinkProblem.NotPairedAnyMore -> ProblemWords(R.string.sync_problem_not_paired, R.string.sync_problem_not_paired_text)
    LinkProblem.Lost -> ProblemWords(R.string.sync_problem_lost, R.string.sync_problem_lost_text)
}

@Composable
internal fun ProblemText(problem: LinkProblem, pairing: Boolean) {
    val words = problemWords(problem, pairing)
    StepTitle(stringResource(words.title), error = true)
    StepText(stringResource(words.text))
    words.checks.forEach { check ->
        Row {
            Text("•", style = MaterialTheme.typography.bodyLarge, modifier = Modifier.width(20.dp).clearAndSetSemantics {})
            Text(stringResource(check), style = MaterialTheme.typography.bodyLarge)
        }
    }
}
