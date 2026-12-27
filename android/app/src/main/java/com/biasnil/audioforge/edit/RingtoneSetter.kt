package com.biasnil.audioforge.edit

import android.content.Context
import android.media.RingtoneManager
import android.os.Environment
import android.provider.Settings
import com.biasnil.audioforge.data.Track
import com.biasnil.audioforge.data.safeFileName
import com.biasnil.audioforge.data.saveToPhoneLibrary
import java.io.File

/** What a part of a song can be the sound of; [folder] is where Android looks for such sounds, and never for music. */
enum class RingtoneUse(val type: Int, val folder: String) {
    Ringtone(RingtoneManager.TYPE_RINGTONE, Environment.DIRECTORY_RINGTONES),
    Notification(RingtoneManager.TYPE_NOTIFICATION, Environment.DIRECTORY_NOTIFICATIONS),
    Alarm(RingtoneManager.TYPE_ALARM, Environment.DIRECTORY_ALARMS),
}

/** Makes a rendered part of a song the phone's ringtone, notification or alarm sound. */
object RingtoneSetter {
    /** Android's "Modify system settings", which the user gives on a screen of its own. */
    fun allowed(context: Context): Boolean = Settings.System.canWrite(context)

    /** Saves [rendered] in the phone's folder for such sounds and picks it. Throws when that fails. */
    fun set(context: Context, track: Track, rendered: File, use: RingtoneUse) {
        val format = EditSaver.formatFor(track)
        val name = safeFileName(track.title).ifEmpty { "Song" } + ".${format.extension}"
        val saved = checkNotNull(saveToPhoneLibrary(context, rendered, use.folder + "/", name, format.mimeType)) { "Couldn't save the sound" }
        try {
            RingtoneManager.setActualDefaultRingtoneUri(context, use.type, saved)
            check(RingtoneManager.getActualDefaultRingtoneUri(context, use.type) != null) { "The phone didn't take the sound" }
        } catch (e: Exception) {
            runCatching { context.contentResolver.delete(saved, null, null) }
            throw e
        }
    }
}
