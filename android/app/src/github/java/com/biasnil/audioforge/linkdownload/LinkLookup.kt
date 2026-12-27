package com.biasnil.audioforge.linkdownload

import com.biasnil.audioforge.data.ArtistNames
import com.biasnil.audioforge.data.TitleCleaner
import com.biasnil.audioforge.data.TitleRules
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Job
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch
import org.json.JSONArray
import org.json.JSONException
import org.json.JSONObject
import java.util.UUID

/**
 * Whether [text] is words to search YouTube for, and not a link. Links
 * without https:// count too ("youtu.be/..."); "Mr. Brightside" and "AC/DC" don't.
 */
fun isSearch(text: String): Boolean = !LINK_LIKE.containsMatchIn(text.trim())

private val LINK_LIKE = Regex("""://|^www\.\S+$|^[\w-]+(\.[\w-]+)*\.[a-z]{2,}(:\d+)?/\S*$""", RegexOption.IGNORE_CASE)

/** What Download from link shows for a link or a search: its list, and what the user picked and edited in it. */
data class LinkLookupState(
    val info: LinkInfo? = null,
    /** The link last asked for, looked up again if its list is lost before it's shown. */
    val asked: String? = null,
    /** Picked entries, by [LinkEntry.key]; null = everything that can be downloaded. */
    val picked: Set<String>? = null,
    /** Artist and title the user edited, by entry key; these win over any suggestion. */
    val edits: Map<String, SongTags> = emptyMap(),
    val looking: Boolean = false,
    /** The last look-up failed; [info] is still the list from before it, if there was one. */
    val failed: Boolean = false,
    /** It failed because the site wants a person to confirm; the link and the connection are fine. */
    val botCheck: Boolean = false,
) {
    fun isPicked(entry: LinkEntry): Boolean = !entry.unavailable && (picked == null || entry.key in picked)

    fun withPicked(entry: LinkEntry, on: Boolean): LinkLookupState {
        val downloadable = info?.entries.orEmpty().filterNot { it.unavailable }.map { it.key }
        val now = picked ?: downloadable.toSet()
        val next = if (on) now + entry.key else now - entry.key
        return copy(picked = if (next.containsAll(downloadable)) null else next)
    }

    /** A look-up of [link] starts; the list on screen stays until there's a new one. */
    fun asking(link: String): LinkLookupState {
        val next = copy(asked = link, looking = true, failed = false, botCheck = false)
        // Picks restored for a list that was never shown again don't belong to another link.
        return if (info == null && link != asked) next.copy(picked = null, edits = emptyMap()) else next
    }

    /** The same link again keeps its picks and edits; a new one starts with everything picked, a search with nothing. */
    fun found(found: LinkInfo): LinkLookupState {
        val same = (info?.url ?: asked) == found.url
        return LinkLookupState(
            info = found,
            asked = found.url,
            picked = when {
                same && (info != null || picked != null) -> picked
                found.search -> emptySet()
                else -> null
            },
            edits = if (same) edits else emptyMap(),
        )
    }
}

/** YouTube's "Sign in to confirm you're not a bot": it comes and goes by network, so later or another Wi-Fi often works. */
fun isBotCheck(e: Throwable): Boolean = Regex("confirm you.{1,3}re not a bot", RegexOption.IGNORE_CASE).containsMatchIn(e.message.orEmpty())

/**
 * One Download from link page's look-up. [LinkDownloads.lookup] holds it, so
 * it outlives the activity: turning the phone needs no second look-up and
 * loses nothing. [id] tells the page which look-up is its own; [encode] is
 * what's kept if Android closes the whole app.
 */
class LinkLookup(val id: String = UUID.randomUUID().toString(), start: LinkLookupState = LinkLookupState()) {
    private val _state = MutableStateFlow(start)
    val state: StateFlow<LinkLookupState> = _state.asStateFlow()
    private var running: Job? = null

    /** Looks up [url] with [list], instead of any look-up still running. */
    fun look(scope: CoroutineScope, url: String, list: suspend (String) -> LinkInfo) {
        val link = url.trim()
        if (link.isEmpty() || _state.value.looking && _state.value.asked == link) return
        running?.cancel()
        _state.update { it.asking(link) }
        running = scope.launch {
            try {
                val found = list(link)
                ensureActive()
                _state.update { it.found(found) }
            } catch (e: CancellationException) {
                throw e
            } catch (e: Exception) {
                ensureActive() // stopped or replaced: its error isn't this link's
                _state.update { it.copy(looking = false, failed = true, botCheck = isBotCheck(e)) }
            }
        }
    }

    fun stop() {
        running?.cancel()
        _state.update { it.copy(looking = false) }
    }

    fun pick(entry: LinkEntry, on: Boolean) = _state.update { it.withPicked(entry, on) }

    fun pickAll() = _state.update { it.copy(picked = null) }

    fun pickNone() = _state.update { it.copy(picked = emptySet()) }

    /** [tags] null = back to the suggestion. */
    fun edit(entry: LinkEntry, tags: SongTags?) =
        _state.update { it.copy(edits = if (tags != null) it.edits + (entry.key to tags) else it.edits - entry.key) }

    /** The link, picks and edits (not the list: it's looked up again). A huge playlist's picks are too big and come back as "all". */
    fun encode(): String {
        val state = _state.value
        val root = JSONObject().put("id", id)
        (state.info?.url ?: state.asked)?.let { root.put("link", it) }
        state.picked?.takeIf { it.size <= MAX_SAVED_PICKS }?.let { root.put("picked", JSONArray(it.toList())) }
        root.put("edits", JSONArray(state.edits.map { (key, tags) ->
            JSONObject().put("key", key).put("title", tags.title).apply { tags.artist?.let { put("artist", it) } }
        }))
        return root.toString()
    }

    companion object {
        private const val MAX_SAVED_PICKS = 1500

        fun decode(value: String): LinkLookup? = try {
            val root = JSONObject(value)
            val picked = root.optJSONArray("picked")
            val edits = root.getJSONArray("edits")
            LinkLookup(
                root.getString("id"),
                LinkLookupState(
                    asked = if (root.has("link")) root.getString("link") else null,
                    picked = picked?.let { keys -> (0 until keys.length()).mapTo(HashSet()) { keys.getString(it) } },
                    edits = (0 until edits.length()).map { edits.getJSONObject(it) }.associate {
                        it.getString("key") to SongTags(if (it.has("artist")) it.getString("artist") else null, it.getString("title"))
                    },
                ),
            )
        } catch (e: JSONException) {
            null
        }
    }
}

/**
 * What [entry] is saved with: the user's [edit], or smart title detection's
 * suggestion. Null when the listing didn't give its name (some sites list
 * only links), so the downloaded file's own tags are used.
 */
fun songTags(entry: LinkEntry, edit: SongTags?, rules: TitleRules, knownArtists: Set<String> = emptySet(), names: ArtistNames? = null): SongTags? {
    if (edit != null) return edit
    if (entry.title == UNKNOWN_TITLE) return null
    val suggestion = TitleCleaner.suggest(entry.title, entry.uploader, rules, knownArtists, names)
    return SongTags(suggestion.artist.ifEmpty { null }, suggestion.title)
}

/** [current] tags of a downloaded file with [tags] in them; what the listing didn't say stays as it was. */
fun withSongTags(current: Map<String, String>, tags: SongTags): Map<String, String> {
    val edited = LinkedHashMap(current)
    if (tags.title.isNotBlank() && tags.title != UNKNOWN_TITLE) edited["TITLE"] = tags.title
    if (tags.artist != null) edited["ARTIST"] = tags.artist
    return edited
}
