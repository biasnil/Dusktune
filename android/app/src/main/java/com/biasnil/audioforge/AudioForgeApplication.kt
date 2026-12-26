package com.biasnil.audioforge

import android.app.Application
import android.content.Context
import androidx.work.Configuration

class AudioForgeApplication : Application(), Configuration.Provider {

    lateinit var container: AppContainer
        private set

    /** WorkManager's settings, read when it's first used (its set-up at startup is off, see the manifest). */
    override val workManagerConfiguration: Configuration get() = Configuration.Builder().build()

    /** The app language on Android 12 (13+ applies it itself). */
    override fun attachBaseContext(base: Context) {
        super.attachBaseContext(AppLanguage.localized(base))
    }

    override fun onCreate() {
        super.onCreate()
        container = AppContainer(this)
        container.library.refresh()
    }
}
