package com.biasnil.audioforge.sync

import org.json.JSONArray
import org.json.JSONObject
import java.util.Locale

/** Loved songs and playlists on their way to the other device, as the sender's entry ids. */
class SentLists(val loved: List<String>, val playlists: List<Pair<String, List<String>>>)

/** Playlists and Loved (docs/sync/SYNC_PROTOCOL.md, 7.4): both sides only ever add. */
class SyncLists(private val library: LocalLibrary, private val songs: SyncSongs) {

    /** This device's lists, in as many messages as they need. `from` and `next` count their entries. */
    suspend fun pages(): List<JSONObject> {
        val mine = songs.readMine()
        val playlists = library.playlists().map { list ->
            // Radio, podcasts and files that are gone aren't in the list the other device knows.
            list.name to list.uris.mapNotNull { uri -> mine.byUri[uri]?.song?.takeIf { !it.hidden }?.e }
        }
        return pages(SentLists(mine.songs.filter { it.song.loved && !it.song.hidden }.map { it.song.e }, playlists))
    }

    /**
     * Adds what the other device sent. Returns, by playlist, how many of its
     * songs aren't here.
     */
    suspend fun merge(sent: SentLists): Map<String, Int> {
        val mine = songs.mineNow()
        fun here(theirs: String): LocalSong? = songs.mine(theirs)?.let(mine.byEntry::get)
        // Read just now, not from the song list: it may have been loved since.
        val love = sent.loved.mapNotNull(::here).filter { !it.song.loved }.map { it.uri }.distinct()
        if (love.isNotEmpty()) library.love(love)

        val missing = LinkedHashMap<String, Int>()
        val own = library.playlists().groupByTo(HashMap()) { key(it.name) }.mapValuesTo(HashMap()) { it.value.first() }
        for ((sentName, entries) in sent.playlists) {
            val name = shownText(sentName)
            if (name.isEmpty()) continue
            val uris = entries.mapNotNull { here(it)?.uri }.distinct()
            val lacking = entries.count { here(it) == null }
            if (lacking > 0) missing[name] = (missing[name] ?: 0) + lacking
            val list = own[key(name)]
            if (list == null) {
                own[key(name)] = LocalPlaylist(library.createPlaylist(name, uris), name, uris)
            } else {
                val have = list.uris.toHashSet()
                // Of two copies here the other device knows one: the list may hold the second.
                val haveThere = list.uris.mapNotNullTo(HashSet()) { uri -> mine.byUri[uri]?.let { songs.theirs(it.song.e) } }
                val new = entries.filter { it !in haveThere }.mapNotNull { here(it)?.uri }.distinct().filter { it !in have }
                if (new.isNotEmpty()) {
                    library.addToPlaylist(list.id, new)
                    own[key(name)] = list.copy(uris = list.uris + new)
                }
            }
        }
        return missing
    }

    private fun key(name: String) = shownText(name).lowercase(Locale.ROOT)

    companion object {
        /** Songs in one message, and its size: a message may have 1 MiB. */
        private const val MAX_IDS = 20_000
        private const val MAX_BYTES = 900 * 1024
        private const val ID_BYTES = 35

        fun pages(lists: SentLists): List<JSONObject> {
            val pages = ArrayList<JSONObject>()
            var count = 0
            var total = 0
            var bytes = 0
            var loved = JSONArray()
            var playlists = JSONArray()
            fun finish() {
                pages += JSONObject().put("loved", loved).put("playlists", playlists)
                loved = JSONArray()
                playlists = JSONArray()
                count = 0
                bytes = 0
            }
            fun room(needed: Int): Boolean = count < MAX_IDS && bytes + needed <= MAX_BYTES
            fun next() {
                total += count
                finish()
                pages.last().put("next", total)
            }
            for (e in lists.loved) {
                if (!room(ID_BYTES)) next()
                loved.put(e)
                count++
                bytes += ID_BYTES
            }
            for ((name, entries) in lists.playlists) {
                val shortName = name.cut(300)
                val head = JSONObject.quote(shortName).toByteArray().size + 30
                var songs: JSONArray? = null
                fun start() {
                    if (!room(head + ID_BYTES)) next()
                    songs = JSONArray().also { playlists.put(JSONObject().put("name", shortName).put("songs", it)) }
                    bytes += head
                    // An empty playlist counts too, or a page could hold any number of them.
                    if (entries.isEmpty()) count++
                }
                start()
                for (e in entries) {
                    if (!room(ID_BYTES)) start()
                    songs!!.put(e)
                    count++
                    bytes += ID_BYTES
                }
            }
            finish()
            return pages
        }

        fun read(json: JSONObject): SentLists {
            fun ids(array: JSONArray?): List<String> = if (array == null) emptyList() else (0 until array.length()).map { array.optString(it) }
            val playlists = json.optJSONArray("playlists")
            return SentLists(
                loved = ids(json.optJSONArray("loved")),
                playlists = if (playlists == null) emptyList() else (0 until playlists.length()).mapNotNull { i ->
                    playlists.optJSONObject(i)?.let { it.text("name") to ids(it.optJSONArray("songs")) }
                },
            )
        }
    }
}
