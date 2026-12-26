package com.biasnil.audioforge.tags

import com.biasnil.audioforge.data.TitleRules
import com.biasnil.audioforge.data.Track
import com.biasnil.audioforge.data.lookupNames
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Job
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch

/** A song whose name looks like a video's, and what it would become. [check]: partly a guess, so not ticked by itself. */
data class NameFix(val track: Track, val title: String, val artist: String, val check: Boolean = false)

/** Songs that smart title detection would tidy ("NSYNC - Bye Bye Bye (Lyrics)" by "7clouds" -> Bye Bye Bye by NSYNC). */
fun nameFixes(tracks: List<Track>, rules: TitleRules): List<NameFix> =
    tracks.mapNotNull { track ->
        val names = lookupNames(track.title, track.artist, rules)
        if (!names.cleaned || names.title.isBlank()) return@mapNotNull null
        if (names.title == track.title.trim() && names.artist == track.artist.trim()) return@mapNotNull null
        NameFix(track, names.title, names.artist, names.needsReview)
    }

/** How a run of fixes went. */
data class CleanUpResult(
    val fixed: Int,
    val failed: Int,
    val readOnly: Int,
    val cancelled: Boolean = false,
    /** Android's permission question couldn't be shown for some of the songs. */
    val askFailed: Boolean = false,
)

/**
 * Clean up song names, kept by the app rather than its page: a run goes on
 * when the page is left, and the ticks, edited names and songs waiting for
 * Android's permission are still there after the phone is turned.
 *
 * [write] puts one fix into its file and returns the song as it is now;
 * [publish] shows changed songs in the library, many at a time. Everything
 * here runs on [scope]'s (main) thread.
 */
class NameCleanUp(
    private val scope: CoroutineScope,
    private val write: suspend (NameFix) -> Track,
    private val publish: (List<Track>) -> Unit,
) {
    private val _ticks = MutableStateFlow<Map<String, Boolean>>(emptyMap())
    /** What the user ticked or unticked, by URI; see [isTicked] for the rest. */
    val ticks: StateFlow<Map<String, Boolean>> = _ticks.asStateFlow()

    private val _edits = MutableStateFlow<Map<String, Pair<String, String>>>(emptyMap())
    /** Names (title, artist) the user changed, by URI. */
    val edits: StateFlow<Map<String, Pair<String, String>>> = _edits.asStateFlow()

    private val _progress = MutableStateFlow<Pair<Int, Int>?>(null)
    /** The song being fixed and how many there are; null = not running. */
    val progress: StateFlow<Pair<Int, Int>?> = _progress.asStateFlow()

    private val _result = MutableStateFlow<CleanUpResult?>(null)
    val result: StateFlow<CleanUpResult?> = _result.asStateFlow()

    private val _stopping = MutableStateFlow(false)
    /** Stop was tapped; the song being written is finished first. */
    val stopping: StateFlow<Boolean> = _stopping.asStateFlow()

    private var job: Job? = null

    // A run being prepared: Android is asked for one group of songs after the other.
    private var preparing = false
    private var toAsk: List<List<NameFix>> = emptyList()
    private var ready: List<NameFix> = emptyList()
    private var readOnly = 0
    private var declined = false
    private var askFailed = false

    fun setTicked(uris: Collection<String>, ticked: Boolean) = _ticks.update { ticks -> ticks + uris.associateWith { ticked } }

    /** Keeps the user's own names for a song. Having looked at it, it's ticked unless they unticked it. */
    fun edit(uri: String, title: String, artist: String) {
        _edits.update { it + (uri to (title to artist)) }
        if (uri !in _ticks.value) setTicked(listOf(uri), true)
    }

    /** Starts preparing a run: then ask Android for each [nextToAsk], and [run]. */
    fun prepare(chosen: List<NameFix>, canWriteFolder: (String) -> Boolean) {
        val (phone, folders) = chosen.partition { it.track.sourceFolder == null }
        toAsk = phone.chunked(ASK_AT_MOST)
        ready = folders.filter { canWriteFolder(it.track.sourceFolder!!) }
        readOnly = folders.size - ready.size
        declined = false
        askFailed = false
        preparing = true
        _result.value = null
    }

    /** Phone-library songs Android has to allow next; null = all asked. */
    val nextToAsk: List<NameFix>? get() = toAsk.firstOrNull()

    fun allowed() {
        ready = ready + toAsk.firstOrNull().orEmpty()
        toAsk = toAsk.drop(1)
    }

    /** The user said no: the other groups aren't asked for either. */
    fun declined() {
        declined = true
        toAsk = emptyList()
    }

    fun couldNotAsk() {
        askFailed = true
        toAsk = emptyList()
    }

    /** Fixes the songs that may be written. Nothing happens if no run was prepared (the app was closed meanwhile). */
    fun run() {
        if (!preparing || job?.isActive == true) return
        preparing = false
        val fixes = ready
        ready = emptyList()
        if (fixes.isEmpty() && (declined || askFailed)) {
            _result.value = CleanUpResult(0, 0, readOnly, cancelled = declined, askFailed = askFailed)
            return
        }
        _stopping.value = false
        job = scope.launch {
            var fixed = 0
            var failed = 0
            val done = ArrayList<Track>()
            try {
                for ((index, fix) in fixes.withIndex()) {
                    if (_stopping.value) break
                    _progress.value = index + 1 to fixes.size
                    try {
                        done += write(fix)
                        fixed++
                    } catch (e: CancellationException) {
                        throw e
                    } catch (e: Throwable) { // out of memory on a huge cover, too
                        failed++
                    }
                    if (done.size >= PUBLISH_EVERY) finish(done)
                }
            } finally {
                finish(done)
                _progress.value = null
                _stopping.value = false
            }
            _result.value = CleanUpResult(fixed, failed, readOnly, askFailed = askFailed)
        }
    }

    fun stop() {
        if (_progress.value != null) _stopping.value = true
    }

    /** Shows [done] in the library; only what the user chose for those songs is forgotten. */
    private fun finish(done: MutableList<Track>) {
        if (done.isEmpty()) return
        val uris = done.mapTo(HashSet()) { it.uri }
        // Names the user typed may still look like a video's: listed, but not ticked again.
        val typed = _edits.value.keys.filter { it in uris }
        _ticks.update { it - uris + typed.associateWith { false } }
        _edits.update { it - uris }
        publish(done.toList())
        done.clear()
    }

    companion object {
        /** Songs in one permission question: Android 16 refuses over 2000, and a long list may not fit in one message. */
        const val ASK_AT_MOST = 500
        /** The library is sorted out again after this many songs, not after each. */
        private const val PUBLISH_EVERY = 100

        fun isTicked(fix: NameFix, ticks: Map<String, Boolean>): Boolean = ticks[fix.track.uri] ?: !fix.check

        fun withEdits(fix: NameFix, edits: Map<String, Pair<String, String>>): NameFix =
            edits[fix.track.uri]?.let { (title, artist) -> fix.copy(title = title, artist = artist) } ?: fix
    }
}
