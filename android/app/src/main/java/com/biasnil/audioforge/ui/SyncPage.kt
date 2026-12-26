package com.biasnil.audioforge.ui

import android.Manifest
import android.content.ActivityNotFoundException
import android.content.Context
import android.content.Intent
import android.content.pm.PackageManager
import android.net.Uri
import android.os.Build
import android.provider.Settings
import androidx.activity.compose.BackHandler
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.annotation.StringRes
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.Button
import androidx.compose.material3.Card
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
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
import androidx.core.app.ActivityCompat
import androidx.core.content.ContextCompat
import androidx.lifecycle.compose.LifecycleStartEffect
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import com.biasnil.audioforge.R
import com.biasnil.audioforge.data.audioPermission
import com.biasnil.audioforge.sync.CopyState
import com.biasnil.audioforge.sync.FoundDevice
import com.biasnil.audioforge.sync.LinkProblem
import com.biasnil.audioforge.sync.PairState
import com.biasnil.audioforge.sync.SyncFeature

/**
 * Settings -> Sync: one step at a time ([syncStep]). First pairing with the
 * PC app, then "Sync now", what is missing, copying, and how it went.
 * Copying goes on when the page is left; a code, a plan or a message ends.
 */
@Composable
fun SyncPage(onOpenPage: (Page) -> Unit, modifier: Modifier = Modifier) {
    val container = LocalAppContainer.current
    val context = LocalContext.current
    val sync = container.sync
    val pairing = sync.pairing
    val copying = sync.copying
    val pair by pairing.state.collectAsStateWithLifecycle()
    val pairedName by sync.link.pairedName.collectAsStateWithLifecycle()
    val copy by copying.state.collectAsStateWithLifecycle()
    var method by rememberSaveable { mutableStateOf(PairMethod.None) }
    /** Pairing a different device although one is paired. */
    var another by rememberSaveable { mutableStateOf(false) }

    // A code is only good while it's on screen, and it comes back with the page.
    LifecycleStartEffect(Unit) {
        if (method == PairMethod.Show && pairing.state.value == PairState.Off) pairing.showCode()
        onStopOrDispose {
            // Also while it waits for Wi-Fi: it would go on in the background with nobody looking.
            if (!context.isTurning() && method == PairMethod.Show && pairing.state.value !is PairState.Paired) pairing.stop()
        }
    }
    DisposableEffect(Unit) {
        // Asking to connect is what opening this page means; otherwise the next try can be half a minute away.
        if (sync.link.pairedName.value != null && sync.link.peer.value == null) pairing.connectNow()
        onDispose {
            if (context.isTurning()) return@onDispose
            if (pairing.state.value != PairState.Off) pairing.stop()
            when (copying.state.value) {
                CopyState.Reading, is CopyState.Ready -> copying.stop()
                is CopyState.Done, is CopyState.Failed -> copying.dismiss()
                else -> Unit
            }
        }
    }
    LaunchedEffect(pair is PairState.Paired) {
        if (pair is PairState.Paired) {
            method = PairMethod.None
            another = false
        }
    }

    fun leavePairing() {
        method = PairMethod.None
        pairing.stop()
    }

    fun syncNow() {
        if (pairing.state.value != PairState.Off) pairing.stop() // "Paired with ..." was read
        container.syncPlanChoices.clear()
        copying.start()
    }
    val startSync = rememberAskNotificationsFirst(::syncNow)
    var noMusicAccess by rememberSaveable { mutableStateOf(false) }
    val askMusic = rememberLauncherForActivityResult(ActivityResultContracts.RequestPermission()) { allowed ->
        container.library.onAppResumed()
        if (allowed) startSync() else noMusicAccess = true
    }
    if (noMusicAccess) AlertDialog(
        onDismissRequest = { noMusicAccess = false },
        text = { Text(stringResource(R.string.library_needs_permission)) },
        confirmButton = {
            TextButton(onClick = {
                noMusicAccess = false
                openScreen(context, Intent(Settings.ACTION_APPLICATION_DETAILS_SETTINGS, Uri.fromParts("package", context.packageName, null))) // Android doesn't ask again after two refusals
            }) { Text(stringResource(R.string.sync_camera_settings)) }
        },
        dismissButton = { TextButton(onClick = { noMusicAccess = false }) { Text(stringResource(R.string.cancel)) } },
    )

    val name = plainText(pairedName.orEmpty()).ifEmpty { stringResource(R.string.sync_other_device) }
    val step = syncStep(pair, pairedName, copy, method, another)
    BackHandler(enabled = step == SyncStep.Start && another) { another = false }
    when (step) {
        SyncStep.Start -> StartStep(
            sync = sync,
            replaces = if (another) pairedName?.let(::plainText) else null,
            onShow = {
                method = PairMethod.Show
                pairing.showCode()
            },
            onScan = { method = PairMethod.Scan },
            onType = { method = PairMethod.Type },
            modifier = modifier,
        )
        is SyncStep.Code -> CodeStep(step.showing, sync.link::clock, onCancel = ::leavePairing, modifier)
        SyncStep.Scan -> ScanStep(
            onScanned = pairing::joinScanned,
            onType = { method = PairMethod.Type },
            onCancel = ::leavePairing,
            modifier = modifier,
        )
        SyncStep.Type -> TypeStep(onConnect = pairing::joinTyped, onCancel = ::leavePairing, modifier)
        SyncStep.Joining -> WaitingStep(stringResource(R.string.sync_connecting), stringResource(R.string.cancel), ::leavePairing, modifier)
        is SyncStep.Choose -> ChooseStep(step.devices, onChoose = pairing::choose, onCancel = ::leavePairing, modifier)
        is SyncStep.PairFailed -> PairFailedStep(
            problem = step.problem,
            onRetry = { if (method == PairMethod.Show) pairing.showCode() else pairing.stop() },
            onCancel = ::leavePairing,
            modifier = modifier,
        )
        is SyncStep.Home -> HomeStep(
            sync = sync,
            name = plainText(step.name).ifEmpty { name },
            justPaired = step.justPaired,
            onSync = {
                // Without it the phone would seem to have no songs at all.
                if (container.store.settings.value.includePhoneLibrary && !container.library.hasAudioPermission.value) askMusic.launch(audioPermission)
                else startSync()
            },
            onPairAnother = {
                pairing.stop()
                another = true
            },
            onOpenPage = onOpenPage,
            modifier = modifier,
        )
        SyncStep.Reading -> WaitingStep(stringResource(R.string.sync_reading), stringResource(R.string.cancel), copying::stop, modifier)
        is SyncStep.Plan -> PlanStep(step.plan, copying, name, modifier)
        is SyncStep.Copying -> CopyingStep(step.state, name, onStop = copying::stop, modifier)
        SyncStep.Lists -> WaitingStep(stringResource(R.string.sync_lists_running), stringResource(R.string.analysis_stop), copying::stop, modifier, back = false)
        is SyncStep.Result -> ResultStep(step.done, name, onDone = copying::dismiss, modifier)
        is SyncStep.CopyFailed -> CopyFailedStep(
            problem = step.problem,
            name = name,
            onRetry = {
                copying.dismiss()
                syncNow()
            },
            onClose = copying::dismiss,
            modifier = modifier,
        )
    }
}

/** Whether the screen is only being made again, as when the phone is turned. */
private fun Context.isTurning(): Boolean = findActivity()?.isChangingConfigurations == true

/**
 * Asks once for the notification that shows a running sync and its Stop
 * button, then does [action] whatever the answer was: Sync works without.
 */
@Composable
private fun rememberAskNotificationsFirst(action: () -> Unit): () -> Unit {
    val context = LocalContext.current
    val ask = rememberLauncherForActivityResult(ActivityResultContracts.RequestPermission()) { action() }
    return {
        val permission = Manifest.permission.POST_NOTIFICATIONS
        val shouldAsk = Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU &&
            ContextCompat.checkSelfPermission(context, permission) != PackageManager.PERMISSION_GRANTED &&
            // True after the first "Don't allow"; after a second one Android answers without asking.
            context.findActivity()?.let { ActivityCompat.shouldShowRequestPermissionRationale(it, permission) } == false
        if (shouldAsk) ask.launch(permission) else action()
    }
}

// --- What the steps are made of ---------------------------------------------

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

/** Something is going on that can only be waited for or stopped. */
@Composable
private fun WaitingStep(text: String, stopText: String, onStop: () -> Unit, modifier: Modifier, back: Boolean = true) {
    BackHandler(enabled = back, onBack = onStop)
    StepColumn(modifier, center = true) {
        Spacer(Modifier.size(24.dp))
        CircularProgressIndicator()
        StepTitle(text)
        TextButton(onClick = onStop) { Text(stopText) }
    }
}

internal fun openScreen(context: Context, intent: Intent) {
    try {
        context.startActivity(intent)
    } catch (e: ActivityNotFoundException) {
        // A phone without that settings page: the text on screen says what to do.
    }
}

// --- Not paired --------------------------------------------------------------

@Composable
private fun StartStep(
    sync: SyncFeature,
    /** The paired device this one would replace. */
    replaces: String?,
    onShow: () -> Unit,
    onScan: () -> Unit,
    onType: () -> Unit,
    modifier: Modifier,
) {
    val problem by sync.pairing.problem.collectAsStateWithLifecycle()
    val context = LocalContext.current
    val hasCamera = remember { context.packageManager.hasSystemFeature(PackageManager.FEATURE_CAMERA_ANY) }
    StepColumn(modifier) {
        if (problem == LinkProblem.NotPairedAnyMore) ProblemText(LinkProblem.NotPairedAnyMore, pairing = true)
        StepText(stringResource(R.string.sync_intro))
        StepTitle(stringResource(R.string.sync_intro_first))
        StepText(stringResource(R.string.sync_intro_steps))
        if (replaces != null) StepText(stringResource(R.string.sync_replaces, replaces))
        Spacer(Modifier.size(4.dp))
        MainButton(stringResource(R.string.sync_show_code), onShow)
        if (hasCamera) OtherButton(stringResource(R.string.sync_scan), onScan)
        OtherButton(stringResource(R.string.sync_type), onType)
    }
}

@Composable
private fun ChooseStep(devices: List<FoundDevice>, onChoose: (FoundDevice) -> Unit, onCancel: () -> Unit, modifier: Modifier) {
    BackHandler(onBack = onCancel)
    StepColumn(modifier) {
        StepTitle(stringResource(R.string.sync_choose))
        StepText(stringResource(R.string.sync_choose_note))
        devices.forEach { device ->
            Card(Modifier.fillMaxWidth()) {
                Row(
                    Modifier
                        .fillMaxWidth()
                        .clickable { onChoose(device) }
                        .heightIn(min = 56.dp)
                        .padding(horizontal = 16.dp, vertical = 10.dp),
                    verticalAlignment = Alignment.CenterVertically,
                ) {
                    Column(Modifier.weight(1f)) {
                        Text(plainText(device.name), style = MaterialTheme.typography.titleMedium)
                        // Tells two devices with the same name apart.
                        Text(
                            plainText(device.address.host),
                            style = MaterialTheme.typography.bodySmall,
                            color = MaterialTheme.colorScheme.onSurfaceVariant,
                        )
                    }
                    Icon(AppIcons.ChevronRight, contentDescription = null, tint = MaterialTheme.colorScheme.onSurfaceVariant)
                }
            }
        }
        TextButton(onClick = onCancel) { Text(stringResource(R.string.cancel)) }
    }
}

@Composable
private fun PairFailedStep(problem: LinkProblem, onRetry: () -> Unit, onCancel: () -> Unit, modifier: Modifier) {
    BackHandler(onBack = onCancel)
    StepColumn(modifier) {
        ProblemText(problem, pairing = true)
        MainButton(stringResource(R.string.sync_try_again), onRetry)
        if (problem == LinkProblem.NoWifi) WifiSettingsButton()
        TextButton(onClick = onCancel) { Text(stringResource(R.string.cancel)) }
    }
}

@Composable
private fun WifiSettingsButton() {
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
    LinkProblem.NotAudioForge -> ProblemWords(R.string.sync_problem_other_code, R.string.sync_problem_other_code_text)
    LinkProblem.UpdateHere -> ProblemWords(R.string.sync_problem_update_here, R.string.sync_problem_update_here_text)
    LinkProblem.UpdateThere -> ProblemWords(R.string.sync_problem_update_there, R.string.sync_problem_update_there_text)
    LinkProblem.NotPairedAnyMore -> ProblemWords(R.string.sync_problem_not_paired, R.string.sync_problem_not_paired_text)
    LinkProblem.Lost -> ProblemWords(R.string.sync_problem_lost, R.string.sync_problem_lost_text)
}

@Composable
private fun ProblemText(problem: LinkProblem, pairing: Boolean) {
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

// --- Paired --------------------------------------------------------------------

@Composable
private fun HomeStep(
    sync: SyncFeature,
    name: String,
    justPaired: Boolean,
    onSync: () -> Unit,
    onPairAnother: () -> Unit,
    onOpenPage: (Page) -> Unit,
    modifier: Modifier,
) {
    val container = LocalAppContainer.current
    val store = container.store
    val settings by store.settings.collectAsStateWithLifecycle()
    val peer by sync.link.peer.collectAsStateWithLifecycle()
    val problem by sync.pairing.problem.collectAsStateWithLifecycle()
    val player by sync.remote.player.collectAsStateWithLifecycle()
    var confirmForget by rememberSaveable { mutableStateOf(false) }
    var confirmAnother by rememberSaveable { mutableStateOf(false) }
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
                Row(
                    verticalAlignment = Alignment.CenterVertically,
                    modifier = Modifier.semantics(mergeDescendants = true) { liveRegion = LiveRegionMode.Polite },
                ) {
                    val connecting = !connected && problem == null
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
        SettingsNote(stringResource(R.string.sync_tidy_first), Modifier.padding(top = 8.dp))
        SettingsLinkRow(stringResource(R.string.cleanup_title)) { onOpenPage(Page.CleanUpNames) }
        FlowRow(Modifier.padding(horizontal = 8.dp)) {
            TextButton(onClick = { confirmAnother = true }) { Text(stringResource(R.string.sync_pair_other)) }
            TextButton(onClick = { confirmForget = true }) {
                Text(stringResource(R.string.sync_forget, name), color = MaterialTheme.colorScheme.error)
            }
        }
    }

    if (confirmForget) {
        ConfirmDialog(
            title = stringResource(R.string.sync_forget_title, name),
            text = stringResource(R.string.sync_forget_text),
            action = stringResource(R.string.sync_forget_action),
            onConfirm = {
                if (sync.pairing.state.value != PairState.Off) sync.pairing.stop()
                sync.pairing.forget()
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
