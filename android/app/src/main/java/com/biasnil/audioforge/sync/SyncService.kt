package com.biasnil.audioforge.sync

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.Service
import android.content.Context
import android.content.Intent
import android.content.pm.ServiceInfo
import android.os.IBinder
import android.os.PowerManager
import android.util.Log
import androidx.core.app.NotificationCompat
import androidx.core.content.ContextCompat
import com.biasnil.audioforge.MainActivity
import com.biasnil.audioforge.R
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.launch

/** Whether files are moving now, so that the processor has to stay awake. Not while the other side's user looks at the plan. */
internal fun filesMove(state: CopyState): Boolean = when (state) {
    // Also without a connection: only this device can bring it back, and it must not sleep between its tries.
    is CopyState.Copying -> listOf(state.here, state.there).any { it.done + it.failed < it.total }
    CopyState.Lists -> true
    else -> false
}

/** Runs [SyncService] while songs are copied. */
class SyncServiceStarter(private val context: Context, private val copying: () -> CopyControl) : SyncKeepAlive {
    override fun start(): Boolean {
        SyncService.copying = copying
        return try {
            ContextCompat.startForegroundService(context, Intent(context, SyncService::class.java))
            true
        } catch (e: IllegalStateException) {
            // ForegroundServiceStartNotAllowedException: the app is in the background.
            Log.w(TAG, "Not allowed to start now", e)
            false
        }
    }

    override fun stop() {
        // Through the service itself: stopped before it called startForeground(), Android closes the app.
        SyncService.finish()
    }

    private companion object {
        const val TAG = "SyncServiceStarter"
    }
}

/**
 * Keeps the app running during a Sync, also with the screen off: a
 * notification with the progress and Stop, and the processor kept awake
 * while files move. Of type connectedDevice, which has no time limit.
 */
class SyncService : Service() {
    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.Main)
    private var wakeLock: PowerManager.WakeLock? = null
    private var watching = false
    private var lastStart = 0

    override fun onBind(intent: Intent?): IBinder? = null

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        lastStart = startId
        if (intent?.action == ACTION_STOP) {
            copying?.invoke()?.stop()
            // The notification's button can start a service that is gone already.
            if (!watching || !wanted) stopSelf(startId)
            return START_NOT_STICKY
        }
        ensureChannel()
        // Android wants this promptly, so it comes first.
        try {
            startForeground(NOTIFICATION_ID, notification(state()?.value), ServiceInfo.FOREGROUND_SERVICE_TYPE_CONNECTED_DEVICE)
        } catch (e: RuntimeException) {
            // Refused after all. Copying goes on for as long as the app is left running.
            Log.w(TAG, "Couldn't stay in the foreground", e)
            stopSelf()
            return START_NOT_STICKY
        }
        running = this
        if (!wanted) {
            stopSelf(startId)
            return START_NOT_STICKY
        }
        if (!watching) {
            watching = true
            scope.launch {
                state()?.collect { state ->
                    keepAwake(filesMove(state))
                    getSystemService(NotificationManager::class.java).notify(NOTIFICATION_ID, notification(state))
                    delay(1_000) // often enough, and not a flood
                }
            }
        }
        return START_NOT_STICKY
    }

    private fun state(): StateFlow<CopyState>? = copying?.invoke()?.state

    private fun keepAwake(on: Boolean) {
        val lock = wakeLock ?: getSystemService(PowerManager::class.java)
            .newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "Dusktune:sync")
            .apply { setReferenceCounted(false) }
            .also { wakeLock = it }
        // The cap is only for a bug: it's renewed with every step.
        if (on) lock.acquire(WAKE_LOCK_CAP_MS) else if (lock.isHeld) lock.release()
    }

    override fun onDestroy() {
        if (running === this) running = null
        scope.cancel()
        // The last step may have been shown just after Android took the notification away.
        getSystemService(NotificationManager::class.java).cancel(NOTIFICATION_ID)
        wakeLock?.let { if (it.isHeld) it.release() }
        super.onDestroy()
    }

    private fun notification(state: CopyState?): Notification {
        val copying = state as? CopyState.Copying
        val done = copying?.let { it.here.done + it.here.failed + it.there.done + it.there.failed } ?: 0
        val total = copying?.let { it.here.total + it.there.total } ?: 0
        val bytes = copying?.let { it.here.bytes + it.there.bytes } ?: 0
        val totalBytes = copying?.let { it.here.totalBytes + it.there.totalBytes } ?: 0
        val text = when {
            copying?.waiting == true -> getString(R.string.sync_service_waiting)
            state == CopyState.Lists -> getString(R.string.sync_service_lists)
            total > 0 -> getString(R.string.sync_service_progress, minOf(done + 1, total), total, copying!!.here.title.ifEmpty { copying.there.title })
            else -> ""
        }
        val percent = if (totalBytes > 0) (bytes * 100 / totalBytes).toInt().coerceIn(0, 100) else 0
        return NotificationCompat.Builder(this, CHANNEL_ID)
            .setSmallIcon(android.R.drawable.stat_notify_sync)
            .setContentTitle(getString(R.string.sync_service_title))
            .setContentText(text)
            .setProgress(100, percent, totalBytes <= 0 || copying?.waiting == true)
            .setOngoing(true)
            .setOnlyAlertOnce(true)
            .setSilent(true)
            .setContentIntent(
                PendingIntent.getActivity(
                    this, NOTIFICATION_ID,
                    Intent(this, MainActivity::class.java).addFlags(Intent.FLAG_ACTIVITY_SINGLE_TOP),
                    PendingIntent.FLAG_IMMUTABLE,
                )
            )
            .addAction(
                0, getString(R.string.sync_service_stop),
                PendingIntent.getService(
                    this, NOTIFICATION_ID,
                    Intent(this, SyncService::class.java).setAction(ACTION_STOP),
                    PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT,
                ),
            )
            .build()
    }

    private fun ensureChannel() {
        val channel = NotificationChannel(CHANNEL_ID, getString(R.string.sync_service_channel), NotificationManager.IMPORTANCE_LOW)
        getSystemService(NotificationManager::class.java).createNotificationChannel(channel)
    }

    companion object {
        private const val TAG = "SyncService"
        private const val CHANNEL_ID = "sync"
        private const val NOTIFICATION_ID = 0x5359 // "SY"
        private const val ACTION_STOP = "com.biasnil.audioforge.SYNC_STOP"
        private const val WAKE_LOCK_CAP_MS = 10 * 60_000L

        /** Whose progress is shown. Android never starts this service by itself, so it's always set. */
        @Volatile internal var copying: (() -> CopyControl)? = null
            set(value) {
                field = value
                wanted = value != null
            }
        /** Whether a Sync is running; false when it ended before the service was up. */
        @Volatile private var wanted = false
        @Volatile private var running: SyncService? = null

        internal fun finish() {
            wanted = false
            // With its number: if another Sync has just started it, it stays.
            running?.let { it.stopSelf(it.lastStart) }
        }
    }
}
