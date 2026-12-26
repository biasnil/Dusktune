package com.biasnil.audioforge.sync

import android.content.Context
import android.util.Log
import com.biasnil.audioforge.AppContainer
import com.biasnil.audioforge.BuildConfig
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.SharingStarted
import kotlinx.coroutines.flow.combine
import kotlinx.coroutines.flow.distinctUntilChanged
import kotlinx.coroutines.flow.map
import kotlinx.coroutines.flow.stateIn
import kotlinx.coroutines.flow.transformLatest
import kotlinx.coroutines.launch
import java.io.File

/** Paused this long with the app closed, the phone lets the connection go. */
private const val KEEP_AFTER_PAUSE_MS = 10 * 60_000L

private const val KEEP_AFTER_LEAVING_MS = 5_000L

/** Puts the parts of Sync together. On the main thread; reads no files itself. */
@OptIn(ExperimentalCoroutinesApi::class)
fun createSync(context: Context, app: AppContainer): SyncFeature {
    if (BuildConfig.DEBUG) SyncLog.out = { text, cause -> Log.d("Sync", if (cause == null) text else "$text: $cause") }
    val scope = app.appScope
    val copyingNow = MutableStateFlow(false)
    val playedLately = app.playback.state.map { it.isPlaying }.distinctUntilChanged().transformLatest { playing ->
        if (!playing) delay(KEEP_AFTER_PAUSE_MS)
        emit(playing)
    }.stateIn(scope, SharingStarted.Eagerly, false)
    // Turning the phone, or a look at another app, is no reason to hang up.
    val visible = app.appVisible.transformLatest { on ->
        if (!on) delay(KEEP_AFTER_LEAVING_MS)
        emit(on)
    }
    val persistent = combine(visible, copyingNow) { visible, copying -> visible || copying }.stateIn(scope, SharingStarted.Eagerly, app.appVisible.value)
    val wanted = combine(persistent, playedLately) { a, b -> a || b }.stateIn(scope, SharingStarted.Eagerly, app.appVisible.value)

    val link = SyncConnection.create(context, scope.coroutineContext[Job], wanted, persistent)
    val library = AndroidLibrary(context, app.library, app.songData, app.store, link::entryId)
    lateinit var copying: SyncCopying
    copying = SyncCopying(
        link, library, SyncServiceStarter(context) { copying.engine },
        folder = File(SyncConnection.folder(context), "songs"),
        device = link::deviceId,
        withLists = { app.store.settings.value.syncLists },
        scope = scope,
    )
    val remote = RemotePlayerControl(
        scope = scope, link = link, pairs = copying.songs, local = PhonePlayer(context, app.playback),
        entryOf = link::entryId,
        trackOf = { entry -> copying.songs.shownUri(entry)?.let(app.library::trackFor) },
        allowControl = { app.store.settings.value.syncAllowControl },
        copyThere = copying.engine::copyThere,
        coverOf = { app.coverArt.forOtherDevice(it) },
    )
    scope.launch {
        copying.engine.state.collect { copyingNow.value = it is CopyState.Reading || it is CopyState.Ready || it is CopyState.Copying || it is CopyState.Lists }
    }
    return SyncFeature(link, link, copying.engine, remote)
}
