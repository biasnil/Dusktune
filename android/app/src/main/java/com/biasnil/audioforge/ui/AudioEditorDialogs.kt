package com.biasnil.audioforge.ui

import android.content.ActivityNotFoundException
import android.content.Intent
import android.net.Uri
import android.provider.Settings
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.layout.Row
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.stringResource
import com.biasnil.audioforge.R
import com.biasnil.audioforge.edit.RingtoneSetter
import com.biasnil.audioforge.edit.RingtoneUse

@Composable
internal fun RingtoneDialogs(choosing: Boolean, onDismiss: () -> Unit, onUse: (RingtoneUse) -> Unit, onFailed: () -> Unit) {
    val context = LocalContext.current
    var askAllowed by remember { mutableStateOf(false) }
    var pendingUse by rememberSaveable { mutableStateOf<RingtoneUse?>(null) }
    val allowSettings = rememberLauncherForActivityResult(ActivityResultContracts.StartActivityForResult()) {
        val use = pendingUse
        pendingUse = null
        if (use != null && RingtoneSetter.allowed(context)) onUse(use)
    }

    if (choosing) {
        RingtoneUseDialog(onDismiss) { use ->
            if (RingtoneSetter.allowed(context)) onUse(use)
            else {
                pendingUse = use
                askAllowed = true
            }
        }
    }
    if (askAllowed) {
        AllowSettingsDialog(onDismiss = { askAllowed = false }) {
            askAllowed = false
            try {
                allowSettings.launch(Intent(Settings.ACTION_MANAGE_WRITE_SETTINGS, Uri.parse("package:${context.packageName}")))
            } catch (e: ActivityNotFoundException) {
                onFailed()
            }
        }
    }
}

@Composable
private fun RingtoneUseDialog(onDismiss: () -> Unit, onChoose: (RingtoneUse) -> Unit) {
    MenuDialog(title = stringResource(R.string.ringtone_use_title), onDismiss = onDismiss) { close ->
        RingtoneUse.entries.forEach { use ->
            MenuDialogButton(
                stringResource(
                    when (use) {
                        RingtoneUse.Ringtone -> R.string.ringtone_use_calls
                        RingtoneUse.Notification -> R.string.ringtone_use_notifications
                        RingtoneUse.Alarm -> R.string.ringtone_use_alarms
                    }
                )
            ) {
                close()
                onChoose(use)
            }
        }
    }
}

@Composable
private fun AllowSettingsDialog(onDismiss: () -> Unit, onOpenSettings: () -> Unit) {
    AlertDialog(
        onDismissRequest = onDismiss,
        title = { Text(stringResource(R.string.ringtone_allow_title)) },
        text = { Text(stringResource(R.string.ringtone_allow_text)) },
        confirmButton = { TextButton(onClick = onOpenSettings) { Text(stringResource(R.string.ringtone_allow_open)) } },
        dismissButton = { TextButton(onClick = onDismiss) { Text(stringResource(R.string.cancel)) } },
    )
}

/** Save as a copy or, when [canReplace], over the original. */
@Composable
internal fun SaveEditDialog(canReplace: Boolean, onDismiss: () -> Unit, onSave: (replace: Boolean) -> Unit) {
    AlertDialog(
        onDismissRequest = onDismiss,
        title = { Text(stringResource(R.string.editor_save_title)) },
        text = { Text(stringResource(if (canReplace) R.string.editor_save_text else R.string.editor_save_text_copy_only)) },
        confirmButton = { TextButton(onClick = { onSave(false) }) { Text(stringResource(R.string.editor_save_copy)) } },
        dismissButton = {
            Row {
                TextButton(onClick = onDismiss) { Text(stringResource(R.string.cancel)) }
                if (canReplace) {
                    TextButton(onClick = { onSave(true) }) {
                        Text(stringResource(R.string.editor_save_replace), color = MaterialTheme.colorScheme.error)
                    }
                }
            }
        },
    )
}

@Composable
internal fun EditorMessageDialog(text: String, onDismiss: () -> Unit) {
    AlertDialog(
        onDismissRequest = onDismiss,
        text = { Text(text) },
        confirmButton = { TextButton(onClick = onDismiss) { Text(stringResource(R.string.info_got_it)) } },
    )
}
