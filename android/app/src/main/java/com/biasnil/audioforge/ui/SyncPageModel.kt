package com.biasnil.audioforge.ui

import com.biasnil.audioforge.sync.CopyProblem
import com.biasnil.audioforge.sync.CopyProgress
import com.biasnil.audioforge.sync.CopyState
import com.biasnil.audioforge.sync.FoundDevice
import com.biasnil.audioforge.sync.LinkProblem
import com.biasnil.audioforge.sync.PairState
import com.biasnil.audioforge.sync.PlanSong
import com.biasnil.audioforge.sync.PlayOn
import com.biasnil.audioforge.sync.RemotePlayer
import com.biasnil.audioforge.sync.SyncPlan
import kotlinx.coroutines.CoroutineDispatcher
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.withContext

// What the Sync page and Play on show, worked out without Android so it can be tested.

/** How the user chose to pair. */
enum class PairMethod { None, Show, Scan, Type }

/** The one thing the Sync page shows. */
sealed interface SyncStep {
    /** Not paired (or pairing another device): the three ways to do it. */
    data object Start : SyncStep
    /** Null for the moment until there is a code. */
    data class Code(val showing: PairState.Showing?) : SyncStep
    data object Scan : SyncStep
    data object Type : SyncStep
    data object Joining : SyncStep
    data class Choose(val devices: List<FoundDevice>) : SyncStep
    data class PairFailed(val problem: LinkProblem) : SyncStep
    data class Home(val name: String, val justPaired: Boolean) : SyncStep
    data object Reading : SyncStep
    data class Plan(val plan: SyncPlan) : SyncStep
    data class Copying(val state: CopyState.Copying) : SyncStep
    data object Lists : SyncStep
    data class Result(val done: CopyState.Done) : SyncStep
    data class CopyFailed(val problem: CopyProblem) : SyncStep
}

/**
 * Songs being copied come before everything: Stop has to be there. Then
 * pairing, then the plan or a result, and only then the paired device.
 * [another]: the user wants to pair a different device than [pairedName].
 */
fun syncStep(pair: PairState, pairedName: String?, copy: CopyState, method: PairMethod, another: Boolean): SyncStep {
    when (copy) {
        is CopyState.Copying -> return SyncStep.Copying(copy)
        CopyState.Lists -> return SyncStep.Lists
        else -> Unit
    }
    when (pair) {
        is PairState.Showing -> return SyncStep.Code(pair)
        PairState.Joining -> return SyncStep.Joining
        is PairState.Choose -> return SyncStep.Choose(pair.devices)
        is PairState.Failed -> return SyncStep.PairFailed(pair.problem)
        is PairState.Paired, PairState.Off -> Unit
    }
    when (copy) {
        CopyState.Reading -> return SyncStep.Reading
        is CopyState.Ready -> return SyncStep.Plan(copy.plan)
        is CopyState.Done -> return SyncStep.Result(copy)
        is CopyState.Failed -> return SyncStep.CopyFailed(copy.problem)
        else -> Unit
    }
    if (pair is PairState.Paired) return SyncStep.Home(pair.name, justPaired = true)
    if (pairedName != null && !another) return SyncStep.Home(pairedName, justPaired = false)
    return when (method) {
        PairMethod.None -> SyncStep.Start
        PairMethod.Show -> SyncStep.Code(null)
        PairMethod.Scan -> SyncStep.Scan
        PairMethod.Type -> SyncStep.Type
    }
}

/** Whole seconds left of a code, counting the one that has begun: 60 .. 1, then 0. */
fun secondsLeft(endsAt: Long, now: Long): Int =
    if (endsAt <= now) 0 else ((endsAt - now - 1) / 1000 + 1).coerceIn(0, 60).toInt()

/** Whether the camera may be used, after the user was asked. */
enum class CameraAccess { Granted, Refused, /** Android won't ask again: only its settings can change it. */ Blocked }

fun cameraAccess(granted: Boolean, canAskAgain: Boolean): CameraAccess = when {
    granted -> CameraAccess.Granted
    canAskAgain -> CameraAccess.Refused
    else -> CameraAccess.Blocked
}

/** Text from the other device as one plain line: nothing in it may turn the text around or break the row. */
fun plainText(text: String): String = buildString {
    for (c in text) {
        when {
            c in '\u202A'..'\u202E' || c in '\u2066'..'\u2069' -> Unit
            c.isISOControl() || c == '\u2028' || c == '\u2029' -> append(' ')
            else -> append(c)
        }
        if (length >= 300) break
    }
}.trim()

// --- The plan --------------------------------------------------------------

/** A song of the plan and where it would go; [check]: it may be there already. */
data class PlanRow(val song: PlanSong, val toHere: Boolean, val check: Boolean) {
    /** Ids of the two devices are kept apart: one must never tick the other. */
    val key: String = (if (toHere) "h" else "t") + song.e
}

/** The plan as it's shown: each song once, sizes that can be added up, texts made plain. */
class PlanView(val toHere: List<PlanRow>, val toThere: List<PlanRow>, val check: List<PlanRow>) {
    val rows: Sequence<PlanRow> get() = toHere.asSequence() + toThere + check
    val isEmpty: Boolean get() = toHere.isEmpty() && toThere.isEmpty() && check.isEmpty()
}

fun planView(plan: SyncPlan, never: Set<String> = emptySet()): PlanView {
    val seen = HashSet<String>()
    fun rows(songs: List<PlanSong>, toHere: Boolean, check: Boolean) = songs.mapNotNull { song ->
        val row = PlanRow(
            song.copy(title = plainText(song.title), artist = plainText(song.artist), sizeBytes = song.sizeBytes.coerceAtLeast(0)),
            toHere, check,
        )
        // The same id twice would also be the same key twice in the list, which Compose doesn't survive.
        row.takeIf { it.key !in never && seen.add(it.key) }
    }
    return PlanView(
        toHere = rows(plan.toHere, toHere = true, check = false),
        toThere = rows(plan.toThere, toHere = false, check = false),
        check = rows(plan.checkHere, toHere = true, check = true) + rows(plan.checkThere, toHere = false, check = true),
    )
}

/** Missing songs are ticked until the user unticks them, "To check" the other way round. */
fun isTicked(row: PlanRow, choices: Map<String, Boolean>): Boolean = choices[row.key] ?: !row.check

data class CountAndSize(val songs: Int = 0, val bytes: Long = 0) {
    /** Sizes come from the other device: a sum that doesn't fit stays at the most there is. */
    operator fun plus(song: PlanSong) = CountAndSize(songs + 1, if (bytes > Long.MAX_VALUE - song.sizeBytes) Long.MAX_VALUE else bytes + song.sizeBytes)
}

fun countAndSize(rows: List<PlanRow>): CountAndSize = rows.fold(CountAndSize()) { sum, row -> sum + row.song }

enum class CopyButton { CopyAllMissing, CopySome, /** Nothing is ticked: playlists and Loved are still to come. */ Continue, /** Nothing to do at all. */ Close }

data class PlanTotals(
    val here: CountAndSize,
    val there: CountAndSize,
    /** Missing songs the user unticked, for "Don't ask again". */
    val unticked: Int,
    /** How many bytes there are too few here / there; 0 = enough. */
    val shortHere: Long,
    val shortThere: Long,
    val button: CopyButton,
) {
    val canCopy: Boolean get() = shortHere == 0L && shortThere == 0L
}

/** What always stays free on a device; the one that receives a song refuses it otherwise. */
const val KEEP_FREE_BYTES = com.biasnil.audioforge.sync.FileReceiver.KEEP_FREE

private fun shortBy(need: Long, free: Long): Long {
    if (need <= 0) return 0 // nothing goes there, however full it is
    val room = free.coerceAtLeast(0) - KEEP_FREE_BYTES
    return if (need <= room) 0 else (need.toDouble() - room).coerceAtMost(Long.MAX_VALUE.toDouble()).toLong().coerceAtLeast(1)
}

fun planTotals(view: PlanView, choices: Map<String, Boolean>, freeHere: Long, freeThere: Long, lists: Boolean): PlanTotals {
    var here = CountAndSize()
    var there = CountAndSize()
    var unticked = 0
    var checksTicked = 0
    for (row in view.rows) {
        if (isTicked(row, choices)) {
            if (row.toHere) here += row.song else there += row.song
            if (row.check) checksTicked++
        } else if (!row.check) {
            unticked++
        }
    }
    return PlanTotals(
        here, there, unticked,
        shortHere = shortBy(here.bytes, freeHere),
        shortThere = shortBy(there.bytes, freeThere),
        button = when {
            here.songs + there.songs == 0 -> if (view.isEmpty && !lists) CopyButton.Close else CopyButton.Continue
            unticked == 0 && checksTicked == 0 -> CopyButton.CopyAllMissing
            else -> CopyButton.CopySome
        },
    )
}

/** The ticked songs' ids: to this device, to the other. */
fun tickedIds(view: PlanView, choices: Map<String, Boolean>): Pair<Set<String>, Set<String>> {
    val here = LinkedHashSet<String>()
    val there = LinkedHashSet<String>()
    for (row in view.rows) if (isTicked(row, choices)) (if (row.toHere) here else there) += row.song.e
    return here to there
}

/**
 * The plan and its ticks, kept by the app rather than the page: turning the
 * phone keeps both, and thousands of ticks don't have to fit into Android's
 * small saved state. Used on the main thread.
 */
class SyncPlanChoices(private val background: CoroutineDispatcher = Dispatchers.Default) {
    private val _view = MutableStateFlow<PlanView?>(null)
    val view: StateFlow<PlanView?> = _view.asStateFlow()
    private val _ticks = MutableStateFlow<Map<String, Boolean>>(emptyMap())
    /** What the user changed, by [PlanRow.key]; see [isTicked] for the rest. */
    val ticks: StateFlow<Map<String, Boolean>> = _ticks.asStateFlow()
    private var plan: SyncPlan? = null
    private var never: Set<String> = emptySet()

    /** Makes the list of [plan] ready. The same plan again (the page came back) changes nothing. */
    suspend fun show(plan: SyncPlan) {
        if (this.plan === plan && _view.value != null) return
        this.plan = plan
        val without = never
        val made = withContext(background) { planView(plan, without) }
        if (this.plan === plan) _view.value = if (never === without) made else withoutNever(made)
    }

    fun setTicked(rows: Collection<PlanRow>, ticked: Boolean) {
        val changed = HashMap(_ticks.value)
        for (row in rows) changed[row.key] = ticked
        _ticks.value = changed
    }

    /** Takes [rows] out of the list at once; the new plan, if there comes one, has to leave them out as well. */
    fun dropped(rows: Collection<PlanRow>) {
        never = never + rows.map { it.key }
        _view.value = _view.value?.let(::withoutNever)
    }

    private fun withoutNever(view: PlanView): PlanView {
        fun List<PlanRow>.kept() = filter { it.key !in never }
        return PlanView(view.toHere.kept(), view.toThere.kept(), view.check.kept())
    }

    /** For a new Sync: its plan starts with everything missing ticked. */
    fun clear() {
        plan = null
        _view.value = null
        _ticks.value = emptyMap()
        never = emptySet()
    }
}

/** How far one direction is, 0 to 1: by size where that's known, else by songs. */
fun copyFraction(progress: CopyProgress): Float = when {
    progress.totalBytes > 0 -> (progress.bytes.toDouble() / progress.totalBytes).toFloat()
    progress.total > 0 -> (progress.done + progress.failed).toFloat() / progress.total
    else -> 0f
}.coerceIn(0f, 1f)

// --- Play on ---------------------------------------------------------------

/** Where the other device's player is at [now], counted on from its last message. */
fun remotePositionMs(player: RemotePlayer, now: Long): Long {
    val start = player.posMs.coerceAtLeast(0)
    val rate = if (player.rate.isNaN()) 1f else player.rate.coerceIn(0.1f, 4f)
    val passed = if (player.playing) (now - player.at).coerceIn(0, 24 * 3_600_000L) else 0
    val position = start + (passed * rate.toDouble()).toLong()
    return if (player.durMs > 0) position.coerceIn(0, player.durMs) else position.coerceAtLeast(0)
}

/** Whether a "Play on" choice can be tapped, and if not, why. */
enum class PlayOnChoice { Ok, NotConnected, MusicOnly, NeedsUpdate }

/** [can]: what the connected device can do, null without a connection. [music]: a song is playing here, no podcast, audiobook or radio. */
fun playOnChoice(target: PlayOn, now: PlayOn, can: Set<String>?, music: Boolean): PlayOnChoice = when {
    target == PlayOn.Here || target == now -> PlayOnChoice.Ok
    can == null -> PlayOnChoice.NotConnected
    // Music that plays there already is a song, whatever this phone was paused at.
    !music && now == PlayOn.Here -> PlayOnChoice.MusicOnly
    (if (target == PlayOn.Both) "both" else "player") !in can -> PlayOnChoice.NeedsUpdate
    else -> PlayOnChoice.Ok
}

fun nextShuffle(mode: String): String = when (mode) {
    "off" -> "random"
    "random" -> "smart"
    else -> "off"
}

fun nextRepeat(mode: String): String = when (mode) {
    "off" -> "all"
    "all" -> "one"
    else -> "off"
}

/** Lets a dragged slider send at most one value in [intervalMs]; the last one is sent when it's let go. */
class SendLimit(private val intervalMs: Long = 200) {
    private var last: Long? = null

    fun allow(now: Long): Boolean {
        if (last?.let { now - it < intervalMs } == true) return false
        last = now
        return true
    }
}
