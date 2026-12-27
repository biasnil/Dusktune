package com.biasnil.audioforge.data

import android.content.Context
import android.content.Intent
import android.content.pm.ApplicationInfo

/**
 * The phone's own FM radio app, on phones that have one. Android lets only
 * system apps use the FM receiver, so AudioForge can open that app but not
 * play FM itself.
 */
object FmRadio {
    /** The part of the package name that says FM; it differs per brand (com.miui.fm, com.caf.fmradio, com.motorola.fmplayer). */
    private val FM_PART = Regex("""fm|mmifm|fmradio\w*|fmplayer|fmapp\w*|radiofm""")

    fun isFmApp(packageName: String): Boolean =
        packageName.lowercase().split('.').drop(1).any(FM_PART::matches)

    /** Opens the FM app; null on a phone without one. Only apps that came with the phone count. */
    fun find(context: Context): Intent? {
        val packages = context.packageManager
        val launcher = Intent(Intent.ACTION_MAIN).addCategory(Intent.CATEGORY_LAUNCHER)
        val app = packages.queryIntentActivities(launcher, 0).map { it.activityInfo }.firstOrNull {
            it.applicationInfo.flags and ApplicationInfo.FLAG_SYSTEM != 0 && isFmApp(it.packageName)
        } ?: return null
        return Intent(launcher).setClassName(app.packageName, app.name).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
    }
}
