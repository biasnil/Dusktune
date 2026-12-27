package com.biasnil.audioforge.ui

import android.Manifest
import android.content.Context
import android.content.Intent
import android.content.pm.PackageManager
import android.net.Uri
import android.os.Build
import android.provider.Settings
import androidx.activity.compose.BackHandler
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.Card
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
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
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import androidx.core.app.ActivityCompat
import androidx.core.content.ContextCompat
import androidx.lifecycle.compose.LifecycleStartEffect
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import com.biasnil.audioforge.R
import com.biasnil.audioforge.data.audioPermission
import com.biasnil.audioforge.sync.CopyControl
import com.biasnil.audioforge.sync.CopyState
import com.biasnil.audioforge.sync.FoundDevice
import com.biasnil.audioforge.sync.LinkProblem
import com.biasnil.audioforge.sync.PairState
import com.biasnil.audioforge.sync.PairingControl
import com.biasnil.audioforge.sync.SyncFeature

/**
 * Settings -> Sync: one step at a time ([syncStep]). First pairing with the
 * PC app, then "Sync now", what is missing, copying, and how it went.
 * Copying goes on when the page is left; a code, a plan or a message ends.
 */
@Composable
fun SyncPage(onOpenPage: (Page) -> Unit, modifier: Modifier = Modifier) {
    val container = LocalAppContainer.current
    val sync = container.sync
    val pairing = sync.pairing
    val copying = sync.copying
    val pair by pairing.state.collectAsStateWithLifecycle()
    val pairedName by sync.link.pairedName.collectAsStateWithLifecycle()
    val copy by copying.state.collectAsStateWithLifecycle()
    val choices = rememberPairingChoices(pairing)
    SyncPageEffects(sync, choices, isPaired = pair is PairState.Paired)

    fun syncNow() {
        if (pairing.state.value != PairState.Off) pairing.stop() // "Paired with ..." was read
        container.syncPlanChoices.clear()
        copying.start()
    }
    val startSync = rememberAskMusicFirst(rememberAskNotificationsFirst(::syncNow))

    val name = plainText(pairedName.orEmpty()).ifEmpty { stringResource(R.string.sync_other_device) }
    val step = syncStep(pair, pairedName, copy, choices.method, choices.another)
    BackHandler(enabled = step == SyncStep.Start && choices.another) { choices.another = false }
    when (step) {
        SyncStep.Start, is SyncStep.Code, SyncStep.Scan, SyncStep.Type, SyncStep.Joining, is SyncStep.Choose, is SyncStep.PairFailed ->
            PairingStep(step, sync, choices, replaces = if (choices.another) pairedName?.let(::plainText) else null, modifier)
        is SyncStep.Home -> HomeStep(
            sync = sync,
            name = plainText(step.name).ifEmpty { name },
            justPaired = step.justPaired,
            onSync = startSync,
            onPairAnother = choices::pairAnother,
            onOpenPage = onOpenPage,
            modifier = modifier,
        )
        SyncStep.Reading, is SyncStep.Plan, is SyncStep.Copying, SyncStep.Lists, is SyncStep.Result, is SyncStep.CopyFailed ->
            CopyStep(
                step = step,
                copying = copying,
                name = name,
                onRetry = {
                    copying.dismiss()
                    syncNow()
                },
                modifier = modifier,
            )
    }
}

@Composable
private fun PairingStep(step: SyncStep, sync: SyncFeature, choices: PairingChoices, replaces: String?, modifier: Modifier) {
    val pairing = sync.pairing
    when (step) {
        SyncStep.Start -> StartStep(
            sync = sync,
            replaces = replaces,
            onShow = choices::showCode,
            onScan = { choices.method = PairMethod.Scan },
            onType = { choices.method = PairMethod.Type },
            modifier = modifier,
        )
        is SyncStep.Code -> CodeStep(step.showing, sync.link::clock, onCancel = choices::leave, modifier)
        SyncStep.Scan -> ScanStep(
            onScanned = pairing::joinScanned,
            onType = { choices.method = PairMethod.Type },
            onCancel = choices::leave,
            modifier = modifier,
        )
        SyncStep.Type -> TypeStep(onConnect = pairing::joinTyped, onCancel = choices::leave, modifier)
        SyncStep.Joining -> WaitingStep(stringResource(R.string.sync_connecting), stringResource(R.string.cancel), choices::leave, modifier)
        is SyncStep.Choose -> ChooseStep(step.devices, onChoose = pairing::choose, onCancel = choices::leave, modifier)
        is SyncStep.PairFailed -> PairFailedStep(
            problem = step.problem,
            onRetry = choices::retry,
            onCancel = choices::leave,
            modifier = modifier,
        )
        else -> Unit
    }
}

/** From reading what is missing to how the copying went. */
@Composable
private fun CopyStep(step: SyncStep, copying: CopyControl, name: String, onRetry: () -> Unit, modifier: Modifier) {
    when (step) {
        SyncStep.Reading -> WaitingStep(stringResource(R.string.sync_reading), stringResource(R.string.cancel), copying::stop, modifier)
        is SyncStep.Plan -> PlanStep(step.plan, copying, name, modifier)
        is SyncStep.Copying -> CopyingStep(step.state, name, onStop = copying::stop, modifier)
        SyncStep.Lists -> WaitingStep(stringResource(R.string.sync_lists_running), stringResource(R.string.analysis_stop), copying::stop, modifier, back = false)
        is SyncStep.Result -> ResultStep(step.done, name, onDone = copying::dismiss, modifier)
        is SyncStep.CopyFailed -> CopyFailedStep(
            problem = step.problem,
            name = name,
            onRetry = onRetry,
            onClose = copying::dismiss,
            modifier = modifier,
        )
        else -> Unit
    }
}

@Stable
private class PairingChoices(
    private val pairing: PairingControl,
    methodState: MutableState<PairMethod>,
    anotherState: MutableState<Boolean>,
) {
    var method by methodState
    /** Pairing a different device although one is paired. */
    var another by anotherState

    fun showCode() {
        method = PairMethod.Show
        pairing.showCode()
    }

    fun retry() {
        if (method == PairMethod.Show) pairing.showCode() else pairing.stop()
    }

    fun leave() {
        method = PairMethod.None
        pairing.stop()
    }

    fun pairAnother() {
        pairing.stop()
        another = true
    }

    fun paired() {
        method = PairMethod.None
        another = false
    }
}

@Composable
private fun rememberPairingChoices(pairing: PairingControl): PairingChoices {
    val method = rememberSaveable { mutableStateOf(PairMethod.None) }
    val another = rememberSaveable { mutableStateOf(false) }
    return remember(pairing, method, another) { PairingChoices(pairing, method, another) }
}

@Composable
private fun SyncPageEffects(sync: SyncFeature, choices: PairingChoices, isPaired: Boolean) {
    val context = LocalContext.current
    val pairing = sync.pairing
    val copying = sync.copying
    // A code is only good while it's on screen, and it comes back with the page.
    LifecycleStartEffect(Unit) {
        if (choices.method == PairMethod.Show && pairing.state.value == PairState.Off) pairing.showCode()
        onStopOrDispose {
            // Also while it waits for Wi-Fi: it would go on in the background with nobody looking.
            if (!context.isTurning() && choices.method == PairMethod.Show && pairing.state.value !is PairState.Paired) pairing.stop()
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
    LaunchedEffect(isPaired) {
        if (isPaired) choices.paired()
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

@Composable
private fun rememberAskMusicFirst(action: () -> Unit): () -> Unit {
    val container = LocalAppContainer.current
    var noMusicAccess by rememberSaveable { mutableStateOf(false) }
    val ask = rememberLauncherForActivityResult(ActivityResultContracts.RequestPermission()) { allowed ->
        container.library.onAppResumed()
        if (allowed) action() else noMusicAccess = true
    }
    if (noMusicAccess) NoMusicAccessDialog(onClose = { noMusicAccess = false })
    return {
        if (container.store.settings.value.includePhoneLibrary && !container.library.hasAudioPermission.value) ask.launch(audioPermission)
        else action()
    }
}

@Composable
private fun NoMusicAccessDialog(onClose: () -> Unit) {
    val context = LocalContext.current
    AlertDialog(
        onDismissRequest = onClose,
        text = { Text(stringResource(R.string.library_needs_permission)) },
        confirmButton = {
            TextButton(onClick = {
                onClose()
                openScreen(context, Intent(Settings.ACTION_APPLICATION_DETAILS_SETTINGS, Uri.fromParts("package", context.packageName, null))) // Android doesn't ask again after two refusals
            }) { Text(stringResource(R.string.sync_camera_settings)) }
        },
        dismissButton = { TextButton(onClick = onClose) { Text(stringResource(R.string.cancel)) } },
    )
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
