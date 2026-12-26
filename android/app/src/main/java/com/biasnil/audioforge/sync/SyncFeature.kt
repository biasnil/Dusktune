package com.biasnil.audioforge.sync

import com.biasnil.audioforge.data.Track
import kotlinx.coroutines.flow.StateFlow

/**
 * Sync with the PC app (docs/sync/SYNC_PROTOCOL.md), as the screens see it.
 * Made the first time it's needed: without a paired device and with the Sync
 * page never opened, nothing of it runs.
 */
class SyncFeature(
    val link: SyncLink,
    val pairing: PairingControl,
    val copying: CopyControl,
    val remote: RemoteControl,
)

// --- Pairing ---------------------------------------------------------------

/** Why pairing or connecting didn't work; each has its own plain text and next step. */
enum class LinkProblem {
    NoWifi,
    /** Nothing answered. */
    NotFound,
    WrongCode,
    Expired,
    /** The QR code is something else. */
    NotAudioForge,
    /** This app, or the other one, is too old. */
    UpdateHere, UpdateThere,
    /** The other device forgot this one. */
    NotPairedAnyMore,
    /** Found, but the connection broke off. */
    Lost,
}

/** A device that shows a code now, to choose from when there are several. */
data class FoundDevice(val name: String, val kind: String, val address: SyncAddress, val key: String)

sealed interface PairState {
    data object Off : PairState
    /** This phone shows a code. [qr] is the QR code's text, [code] "K7QF-2M9X"; a new one replaces it at [endsAt] ([SyncLink.clock]). */
    data class Showing(val qr: String, val code: String, val endsAt: Long) : PairState
    /** Looking for the other device, or proving the code to it. */
    data object Joining : PairState
    data class Choose(val devices: List<FoundDevice>) : PairState
    data class Paired(val name: String) : PairState
    data class Failed(val problem: LinkProblem) : PairState
}

interface PairingControl {
    val state: StateFlow<PairState>
    /** Why there's no connection to the paired device, once trying has gone on for a moment; null while connected or not paired. */
    val problem: StateFlow<LinkProblem?>
    /** Shows a code until [stop]. Pairing a new device replaces the old one. */
    fun showCode()
    /** The text of a scanned QR code. */
    fun joinScanned(text: String)
    /** A typed code; false if it can't be one (then nothing starts). */
    fun joinTyped(typed: String): Boolean
    fun choose(device: FoundDevice)
    /** Back to [PairState.Off]: the page closed, or the message was read. */
    fun stop()
    fun forget()
    /** Tries to connect at once. */
    fun connectNow()
}

// --- Sync ------------------------------------------------------------------

/** One song in the plan. */
data class PlanSong(val e: String, val title: String, val artist: String, val sizeBytes: Long)

/** What a Sync would do, shown before anything is copied. */
data class SyncPlan(
    /** Missing here / missing there. */
    val toHere: List<PlanSong>,
    val toThere: List<PlanSong>,
    /** Maybe there already: not copied unless ticked. */
    val checkHere: List<PlanSong>,
    val checkThere: List<PlanSong>,
    val freeHere: Long,
    val freeThere: Long,
    /** Songs whose format one side can't play. */
    val unsupportedHere: Int = 0,
    val unsupportedThere: Int = 0,
)

/** One direction of a running Sync. */
data class CopyProgress(val done: Int = 0, val failed: Int = 0, val total: Int = 0, val bytes: Long = 0, val totalBytes: Long = 0, val title: String = "")

enum class CopyProblem { NotConnected, Busy, OpenAppOnPhone, FolderHere, NoSpaceHere, NoSpaceThere, Failed }

sealed interface CopyState {
    data object Idle : CopyState
    /** Reading and comparing the two lists. */
    data object Reading : CopyState
    data class Ready(val plan: SyncPlan) : CopyState
    /** Songs are coming here ([here]) and going there ([there]). [waiting]: the connection is gone for the moment. [byOther]: started on the other device. */
    data class Copying(val here: CopyProgress, val there: CopyProgress, val waiting: Boolean, val byOther: Boolean) : CopyState
    /** Playlists and Loved. */
    data object Lists : CopyState
    data class Done(val here: Int, val there: Int, val failed: Int, val stopped: Boolean, val missingFromPlaylists: Map<String, Int> = emptyMap()) : CopyState
    data class Failed(val problem: CopyProblem) : CopyState
}

interface CopyControl {
    val state: StateFlow<CopyState>
    /** "Sync now": reads both lists and makes the plan ([CopyState.Ready]). */
    fun start()
    /** Copies the ticked songs, by [PlanSong.e]: [here] = to this device, [there] = to the other. */
    fun copy(here: Set<String>, there: Set<String>)
    /** Stops, or leaves the plan. What has arrived stays. */
    fun stop()
    /** The result or the error was read: back to [CopyState.Idle]. */
    fun dismiss()
    /** "Don't ask again" for these songs of the plan. */
    fun neverCopy(entries: Set<String>)
    /** Copies one song of this phone to the other device, for "Copy it and play": its entry there, or null if it didn't work. */
    suspend fun copyThere(track: Track): String?
}

// --- Playing ---------------------------------------------------------------

/** Where music plays. */
enum class PlayOn { Here, There, Both }

/** What the other device plays, for showing and controlling it. */
data class RemotePlayer(
    val playing: Boolean = false,
    /** Its entry id; null for something that isn't in its list. */
    val e: String? = null,
    val title: String = "",
    val artist: String = "",
    val durMs: Long = 0,
    /** Where it was at [at] ([SyncLink.clock] of this phone), moving on at [rate] while playing. */
    val posMs: Long = 0,
    val at: Long = 0,
    val rate: Float = 1f,
    val volume: Int = 100,
    val shuffle: String = "off",
    val repeat: String = "off",
    val hasNext: Boolean = false,
    val hasPrevious: Boolean = false,
    val live: Boolean = false,
)

interface RemoteControl {
    /** The other device's player; null while it's not connected. */
    val player: StateFlow<RemotePlayer?>
    val playOn: StateFlow<PlayOn>
    /** Its current cover (JPEG), or null. */
    val cover: StateFlow<ByteArray?>
    /** Plain things to tell the user once ("DESK-1 doesn't have this song"). */
    val notices: StateFlow<RemoteNotice?>
    fun noticeShown()

    /** Moves the music, or plays it on both. A song the other device lacks gives [RemoteNotice.SongMissing]. */
    fun setPlayOn(target: PlayOn)
    /** After [RemoteNotice.SongMissing]: copies the current song there, then does what was asked. */
    fun copyAndPlay()

    fun play()
    fun pause()
    fun next()
    fun previous()
    fun seekTo(positionMs: Long)
    /** 0 to 100: the other device never goes above 100 from here. */
    fun setVolume(percent: Int)
    fun setShuffle(mode: String)
    fun setRepeat(mode: String)
}

sealed interface RemoteNotice {
    /** The other device doesn't have the song that plays here; [target] was asked for. */
    data class SongMissing(val title: String, val target: PlayOn) : RemoteNotice
    /** On both, and only the leader plays this one. [here] is false when this device is the one without the song. */
    data class OnlyHere(val title: String, val here: Boolean = true) : RemoteNotice
    /** Control is turned off over there. */
    data object NotAllowed : RemoteNotice
    data object DidNotWork : RemoteNotice
}
