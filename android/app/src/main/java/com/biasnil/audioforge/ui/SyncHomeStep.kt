package com.biasnil.audioforge.ui

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.LiveRegionMode
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.liveRegion
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import com.biasnil.audioforge.R
import com.biasnil.audioforge.sync.LinkProblem
import com.biasnil.audioforge.sync.PairState
import com.biasnil.audioforge.sync.PairingControl
import com.biasnil.audioforge.sync.SyncFeature

/** The paired device: whether it's connected, Sync now, and what Sync may do. */
@Composable
internal fun HomeStep(
    sync: SyncFeature,
    name: String,
    justPaired: Boolean,
    onSync: () -> Unit,
    onPairAnother: () -> Unit,
    onOpenPage: (Page) -> Unit,
    modifier: Modifier,
) {
    val peer by sync.link.peer.collectAsStateWithLifecycle()
    val problem by sync.pairing.problem.collectAsStateWithLifecycle()
    val player by sync.remote.player.collectAsStateWithLifecycle()
    val connected = peer != null

    Column(
        modifier
            .fillMaxSize()
            .verticalScroll(rememberScrollState())
            .padding(vertical = 16.dp),
    ) {
        Column(Modifier.padding(horizontal = 16.dp), verticalArrangement = Arrangement.spacedBy(12.dp)) {
            Column {
                Text(name, style = MaterialTheme.typography.headlineSmall, modifier = Modifier.semantics { heading() })
                ConnectionLine(connected, connecting = !connected && problem == null, justPaired)
            }
            val shown = problem
            when {
                connected -> {
                    MainButton(stringResource(R.string.sync_now), onSync)
                    StepText(stringResource(R.string.sync_now_note))
                }
                shown != null -> {
                    ProblemText(shown, pairing = false)
                    if (shown == LinkProblem.NotPairedAnyMore) MainButton(stringResource(R.string.sync_pair_again), onPairAnother)
                    else MainButton(stringResource(R.string.sync_try_again), sync.pairing::connectNow)
                    if (shown == LinkProblem.NoWifi) WifiSettingsButton()
                }
            }
        }

        // What it plays, also for a phone that plays nothing itself and so has no Now Playing.
        if (player?.title?.isNotBlank() == true) {
            GroupedHeader(stringResource(R.string.sync_playing_on, name))
            RemotePlayerPanel(sync, name, Modifier.padding(horizontal = 16.dp))
        }

        Spacer(Modifier.size(16.dp))
        SyncSwitches(name)
        SettingsNote(stringResource(R.string.sync_tidy_first), Modifier.padding(top = 8.dp))
        SettingsLinkRow(stringResource(R.string.cleanup_title)) { onOpenPage(Page.CleanUpNames) }
        PairedDeviceButtons(sync.pairing, name, onPairAnother)
    }
}

@Composable
private fun ConnectionLine(connected: Boolean, connecting: Boolean, justPaired: Boolean) {
    Row(
        verticalAlignment = Alignment.CenterVertically,
        modifier = Modifier.semantics(mergeDescendants = true) { liveRegion = LiveRegionMode.Polite },
    ) {
        if (connecting) CircularProgressIndicator(Modifier.size(16.dp), strokeWidth = 2.dp)
        else Icon(
            if (connected) AppIcons.CheckCircle else AppIcons.Info,
            contentDescription = null,
            tint = if (connected) MaterialTheme.colorScheme.primary else MaterialTheme.colorScheme.error,
            modifier = Modifier.size(18.dp),
        )
        Spacer(Modifier.width(8.dp))
        Text(
            stringResource(
                when {
                    connected && justPaired -> R.string.sync_paired_now
                    connected -> R.string.sync_connected
                    connecting -> R.string.sync_connecting
                    else -> R.string.sync_not_connected
                }
            ),
            style = MaterialTheme.typography.bodyLarge,
        )
    }
}

@Composable
private fun SyncSwitches(name: String) {
    val store = LocalAppContainer.current.store
    val settings by store.settings.collectAsStateWithLifecycle()
    SettingAnchor("sync.lists") {
        SettingsSwitchRow(
            label = stringResource(R.string.sync_lists),
            info = stringResource(R.string.sync_lists_info),
            checked = settings.syncLists,
            onCheckedChange = { on -> store.update { it.copy(syncLists = on) } },
        )
    }
    SettingAnchor("sync.control") {
        SettingsSwitchRow(
            label = stringResource(R.string.sync_allow_control),
            info = stringResource(R.string.sync_allow_control_info, name),
            checked = settings.syncAllowControl,
            onCheckedChange = { on -> store.update { it.copy(syncAllowControl = on) } },
        )
    }
}

@Composable
private fun PairedDeviceButtons(pairing: PairingControl, name: String, onPairAnother: () -> Unit) {
    var confirmForget by rememberSaveable { mutableStateOf(false) }
    var confirmAnother by rememberSaveable { mutableStateOf(false) }
    FlowRow(Modifier.padding(horizontal = 8.dp)) {
        TextButton(onClick = { confirmAnother = true }) { Text(stringResource(R.string.sync_pair_other)) }
        TextButton(onClick = { confirmForget = true }) {
            Text(stringResource(R.string.sync_forget, name), color = MaterialTheme.colorScheme.error)
        }
    }
    if (confirmForget) {
        ConfirmDialog(
            title = stringResource(R.string.sync_forget_title, name),
            text = stringResource(R.string.sync_forget_text),
            action = stringResource(R.string.sync_forget_action),
            onConfirm = {
                if (pairing.state.value != PairState.Off) pairing.stop()
                pairing.forget()
            },
            onClose = { confirmForget = false },
        )
    }
    if (confirmAnother) {
        ConfirmDialog(
            title = stringResource(R.string.sync_pair_other),
            text = stringResource(R.string.sync_replaces, name),
            action = stringResource(R.string.sync_continue),
            onConfirm = onPairAnother,
            onClose = { confirmAnother = false },
        )
    }
}
