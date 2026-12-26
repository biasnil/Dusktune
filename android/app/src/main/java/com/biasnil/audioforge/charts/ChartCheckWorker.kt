package com.biasnil.audioforge.charts

import android.Manifest
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.content.Context
import android.content.Intent
import android.content.pm.PackageManager
import android.os.Build
import androidx.core.app.NotificationCompat
import androidx.core.app.NotificationManagerCompat
import androidx.core.content.ContextCompat
import androidx.work.BackoffPolicy
import androidx.work.Constraints
import androidx.work.CoroutineWorker
import androidx.work.ExistingPeriodicWorkPolicy
import androidx.work.NetworkType
import androidx.work.PeriodicWorkRequestBuilder
import androidx.work.WorkManager
import androidx.work.WorkerParameters
import com.biasnil.audioforge.AppContainer
import com.biasnil.audioforge.AudioForgeApplication
import com.biasnil.audioforge.MainActivity
import com.biasnil.audioforge.R
import java.util.concurrent.TimeUnit

/** Whether AudioForge may show notifications (Android 13+ asks; the user can also turn them off in system settings). */
fun canNotify(context: Context): Boolean =
    (Build.VERSION.SDK_INT < Build.VERSION_CODES.TIRAMISU ||
        ContextCompat.checkSelfPermission(context, Manifest.permission.POST_NOTIFICATIONS) == PackageManager.PERMISSION_GRANTED) &&
        NotificationManagerCompat.from(context).areNotificationsEnabled()

/**
 * Charts -> Notify me about new songs: once a day, with a connection, the
 * followed charts are loaded and one notification says how many songs are
 * new in all of them. Nothing is scheduled unless it's on and a chart is
 * followed. Without a connection the last charts stay, and nothing is shown.
 */
class ChartCheckWorker(context: Context, params: WorkerParameters) : CoroutineWorker(context, params) {

    override suspend fun doWork(): Result {
        val container = (applicationContext as AudioForgeApplication).container
        if (!container.store.settings.value.chartNotifications || container.charts.followedKeys().isEmpty()) {
            WorkManager.getInstance(applicationContext).cancelUniqueWork(WORK_NAME)
            return Result.success()
        }
        val check = container.charts.checkFollowed()
        // Turned off while it was loading: the New labels are there, but no notification.
        if (check.newByChart.isNotEmpty() && container.store.settings.value.chartNotifications) notifyNew(check.newByChart)
        // What was found is already told; trying again only loads the charts that failed.
        return if (check.failed && runAttemptCount < MAX_RETRIES) Result.retry() else Result.success()
    }

    private fun notifyNew(newByChart: Map<String, Int>) {
        val context = applicationContext
        if (!canNotify(context)) return
        val manager = context.getSystemService(NotificationManager::class.java)
        manager.createNotificationChannel(
            NotificationChannel(CHANNEL_ID, context.getString(R.string.chart_channel), NotificationManager.IMPORTANCE_LOW)
        )
        val total = newByChart.values.sum()
        val open = Intent(context, MainActivity::class.java)
            .addFlags(Intent.FLAG_ACTIVITY_SINGLE_TOP)
            .putExtra(MainActivity.EXTRA_CHART, newByChart.keys.first())
        manager.notify(
            NOTIFICATION_ID,
            NotificationCompat.Builder(context, CHANNEL_ID)
                .setSmallIcon(R.drawable.widget_ic_music_note)
                .setContentTitle(context.resources.getQuantityString(R.plurals.chart_notification, total, total))
                .setContentText(context.getString(R.string.chart_notification_text))
                .setAutoCancel(true)
                .setContentIntent(
                    PendingIntent.getActivity(context, NOTIFICATION_ID, open, PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT)
                )
                .build(),
        )
    }

    companion object {
        private const val WORK_NAME = "chart-check"
        private const val CHANNEL_ID = "chart_news"
        private const val NOTIFICATION_ID = 0x4348 // "CH"
        private const val MAX_RETRIES = 3

        /** Schedules or cancels the daily check to match the setting and the follows. */
        suspend fun sync(context: Context, container: AppContainer) {
            val work = WorkManager.getInstance(context)
            if (!container.store.settings.value.chartNotifications || container.charts.followedKeys().isEmpty()) {
                work.cancelUniqueWork(WORK_NAME)
                return
            }
            val request = PeriodicWorkRequestBuilder<ChartCheckWorker>(24, TimeUnit.HOURS)
                .setConstraints(Constraints.Builder().setRequiredNetworkType(NetworkType.CONNECTED).build())
                // The chart was just looked at; the first check is tomorrow.
                .setInitialDelay(24, TimeUnit.HOURS)
                .setBackoffCriteria(BackoffPolicy.EXPONENTIAL, 30, TimeUnit.MINUTES)
                .build()
            work.enqueueUniquePeriodicWork(WORK_NAME, ExistingPeriodicWorkPolicy.KEEP, request)
        }
    }
}
