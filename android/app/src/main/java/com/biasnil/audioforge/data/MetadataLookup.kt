package com.biasnil.audioforge.data

import org.json.JSONObject
import java.net.URLEncoder
import java.text.Normalizer
import java.util.Locale

// Missing tags and covers from two free services that need no account or key:
// Apple's iTunes Search API first, Deezer's public API if Apple has nothing.
// What's sent: the song's title and artist, or the album's name and artist.
// Plain Kotlin, tested on the JVM; MetadataRepository does the requests.

/** What a service knows about a song or album; empty / 0 = it didn't say. */
data class FoundInfo(
    val title: String = "",
    val artist: String = "",
    val album: String = "",
    val albumArtist: String = "",
    val year: Int = 0,
    val genre: String = "",
    val trackNumber: Int = 0,
    /** A large version of the cover (600 px or more), if there is one. */
    val coverUrl: String? = null,
    /** "Apple" or "Deezer", shown next to what was found. */
    val source: String = "",
)

fun itunesSongSearchUrl(title: String, artist: String): String =
    "https://itunes.apple.com/search?media=music&entity=song&limit=15&term=" + encode("$artist $title")

fun itunesAlbumSearchUrl(album: String, artist: String): String =
    "https://itunes.apple.com/search?media=music&entity=album&limit=15&term=" + encode("$artist $album")

fun deezerSongSearchUrl(title: String, artist: String): String =
    "https://api.deezer.com/search?limit=15&q=" + encode(if (artist.isBlank()) title else "artist:\"$artist\" track:\"$title\"")

fun deezerAlbumSearchUrl(album: String, artist: String): String =
    "https://api.deezer.com/search/album?limit=15&q=" + encode(if (artist.isBlank()) album else "artist:\"$artist\" album:\"$album\"")

private fun encode(text: String) = URLEncoder.encode(text.trim(), "UTF-8")

/** iTunes song (or album) results. Covers come at 100 px; the same URL serves 600 px. */
fun parseItunesResults(json: String): List<FoundInfo> {
    val results = JSONObject(json).optJSONArray("results") ?: return emptyList()
    return (0 until results.length()).mapNotNull { i ->
        val obj = results.optJSONObject(i) ?: return@mapNotNull null
        FoundInfo(
            title = obj.optString("trackName"),
            artist = obj.optString("artistName"),
            album = obj.optString("collectionName"),
            albumArtist = obj.optString("collectionArtistName").ifEmpty {
                if (obj.optString("wrapperType") == "collection") obj.optString("artistName") else ""
            },
            year = obj.optString("releaseDate").take(4).toIntOrNull() ?: 0,
            genre = obj.optString("primaryGenreName"),
            trackNumber = obj.optInt("trackNumber", 0),
            coverUrl = obj.optString("artworkUrl100").ifEmpty { null }?.replace("100x100bb", "600x600bb"),
            source = "Apple",
        )
    }
}

/** Deezer track results (no year, genre or track number in a search) or album results. */
fun parseDeezerResults(json: String): List<FoundInfo> {
    val data = JSONObject(json).optJSONArray("data") ?: return emptyList()
    return (0 until data.length()).mapNotNull { i ->
        val obj = data.optJSONObject(i) ?: return@mapNotNull null
        val artist = obj.optJSONObject("artist")?.optString("name").orEmpty()
        val albumObj = obj.optJSONObject("album")
        if (albumObj != null) {
            FoundInfo(
                title = obj.optString("title"),
                artist = artist,
                album = albumObj.optString("title"),
                coverUrl = albumObj.optString("cover_xl").ifEmpty { albumObj.optString("cover_big") }.ifEmpty { null },
                source = "Deezer",
            )
        } else {
            FoundInfo(
                album = obj.optString("title"),
                artist = artist,
                albumArtist = artist,
                coverUrl = obj.optString("cover_xl").ifEmpty { obj.optString("cover_big") }.ifEmpty { null },
                source = "Deezer",
            )
        }
    }
}

/**
 * For comparing names: lower case, no accents, no "(feat. ...)" /
 * "[Remastered]" / " - Remastered 2011" extras, punctuation as spaces.
 */
fun normalizeName(text: String): String {
    var s = Normalizer.normalize(text, Normalizer.Form.NFD).replace(Regex("\\p{Mn}+"), "")
    s = s.lowercase(Locale.ROOT)
    s = s.replace(Regex("[(\\[][^)\\]]*[)\\]]"), " ")
    s = s.replace(Regex("\\s[-–]\\s.*(remaster|version|edit|mix|live|mono|stereo).*$"), " ")
    s = s.replace("&", " and ")
    s = s.replace(Regex("['’`]"), "") // "Don't" = "Dont"
    s = s.replace(Regex("[^\\p{L}\\p{N}]+"), " ").trim()
    return s
}

private fun nameScore(found: String, wanted: String): Int {
    val a = normalizeName(found)
    val b = normalizeName(wanted)
    if (a.isEmpty() || b.isEmpty()) return 0
    return when {
        a == b -> 3
        a.startsWith(b) || b.startsWith(a) -> 2
        a.contains(b) || b.contains(a) -> 1
        else -> 0
    }
}

/**
 * The result that is really this song: the title must match, and the
 * artist too when we know it. The closest match wins; ties keep the
 * service's own order. Null = none is a safe match.
 */
fun bestSongMatch(results: List<FoundInfo>, title: String, artist: String): FoundInfo? =
    results.mapNotNull { found ->
        val titleScore = nameScore(found.title, title)
        val artistScore = if (artist.isBlank()) 1 else nameScore(found.artist, artist)
        if (titleScore == 0 || artistScore == 0) null else found to titleScore * 2 + artistScore
    }.maxByOrNull { it.second }?.first

/**
 * What Find missing info searches with. [title] / [artist] are the tags
 * cleaned up -- "NSYNC - Bye Bye Bye (Lyrics)" by the channel "7clouds"
 * becomes Bye Bye Bye by NSYNC -- or the tags as they were when cleaning
 * isn't clearly right ([cleaned] false). [needsReview]: the names are
 * partly a guess, so someone should look before they go into a file.
 * [searches] are (title, artist) pairs to try in order: the best guess,
 * the same without any bracketed extras, and the other readings.
 */
data class LookupNames(
    val title: String,
    val artist: String,
    val cleaned: Boolean,
    val searches: List<Pair<String, String>>,
    val needsReview: Boolean = false,
)

private val BRACKETED = Regex("""\s*[(\[{（【「『][^)\]}）】」』]*[)\]}）】」』]""")
/** " - Remastered 2011" is version information, not a title after an artist. */
private val VERSION_WORDS = Regex("""(?i)\b(remaster\w*|version|edit|mix|live|mono|stereo|demo|acoustic|instrumental|bonus)\b""")
/** "01 - ", "1. " or "07) " in front of a title: its place on the album, not part of its name. */
private val TRACK_NUMBER = Regex("""^(\d{1,3})(?:\s+[-–—]\s+|\s*[.)]\s+)(?=\S)""")
/** What stands between the names in an artist tag ("Queen & David Bowie", "Eminem feat. Dido"). */
private val BETWEEN_ARTISTS = Regex("""(?i)\s*[&,;/+、]\s*|[\s(\[]+(?:feat\.?|ft\.?|featuring|and|with|x|vs\.?)\s+""")

fun lookupNames(title: String, artist: String, rules: TitleRules): LookupNames {
    val typedTitle = title.trim()
    val typedArtist = artist.trim()
    // "311 - Amber" by 311 and "99 - Toto" by Toto: there the number is a name, not a track number.
    val numberIsName = titleBesideArtist(TitleCleaner.sides(typedTitle, rules), typedArtist)?.sure == true
    val number = if (numberIsName) null else TRACK_NUMBER.find(typedTitle)?.groupValues?.get(1)
    val named = if (number == null) typedTitle else TRACK_NUMBER.replace(typedTitle, "")
    val suggestion = TitleCleaner.suggest(named, typedArtist, rules.copy(enabled = true))
    // The artist tag is one side of the title: the tag stays as it is ("Queen & David Bowie"
    // isn't cut down to "Queen"), only the title gets shorter.
    val beside = titleBesideArtist(TitleCleaner.sides(named, rules), typedArtist)
    val newTitle = beside?.title ?: suggestion.title
    val newArtist = if (beside != null) beside.artist else suggestion.artist
    // Split into a different artist (not just extras taken out of the title).
    val split = beside == null && normalizeName(suggestion.artist) != normalizeName(typedArtist)
    val guessed = split || beside?.sure == false
    // A number alone isn't taken off a tagged song: "3. Adagio" can be its real name.
    val changed = beside != null || suggestion.changed || (number != null && typedArtist.isEmpty())
    // A tagged song's title isn't taken apart on a guess: only when the artist field is
    // empty, or the name was clearly a video's ("(Lyrics)" came out), and the part
    // left as the title isn't version information. A number is never the artist on a guess.
    val trusted = changed && newTitle.isNotBlank() && !VERSION_WORDS.containsMatchIn(newTitle.replace(BRACKETED, "")) &&
        (!guessed || typedArtist.isEmpty() || suggestion.removed.isNotEmpty()) &&
        !(split && suggestion.artist.all { it.isDigit() })
    val best = if (trusted) newTitle to newArtist else typedTitle to typedArtist
    val searches = listOf(
        best,
        best.first.replace(BRACKETED, "").trim() to best.second,
        suggestion.title to suggestion.artist,
        typedTitle to typedArtist,
    )
        .filter { it.first.isNotBlank() }
        .distinctBy { (it.first + "|" + it.second).lowercase(Locale.ROOT) }
    // "01" is surely a track number; "22 - Taylor Swift" might be a song's name.
    val needsReview = trusted && (guessed || suggestion.needsReview || (number != null && !number.startsWith("0")))
    return LookupNames(best.first, best.second, trusted, searches, needsReview)
}

/** The other side of a title whose one side is the artist; not [sure] when the names only look alike. */
private class TitleBesideArtist(val title: String, val artist: String, val sure: Boolean)

/** What a channel adds to an artist's name: "AdeleVEVO", "Adele - Topic", "Ed Sheeran Official". */
private val CHANNEL_WORDS = Regex("""(?i)(\s+-\s+topic|\s*vevo|\s+official(\s+(channel|music))?)$""")
/** Brackets and dashes, whose text [normalizeName] would drop. */
private val BRACKETS_AND_DASHES = Regex("""[()\[\]{}（）【】「」『』]|\s[-–—]\s""")

/** Looks for the [artist] tag, or one of the names in it, among the title's [sides]. */
private fun titleBesideArtist(sides: List<Pair<String, String>>, artist: String): TitleBesideArtist? {
    // Everything in the name counts here: "Queen (Live at Wembley)" is more than "Queen".
    fun key(name: String) = normalizeName(name.replace(BRACKETS_AND_DASHES, " ")).replace(" ", "")
    fun names(text: String) = text.split(BETWEEN_ARTISTS).map(::key).filter { it.isNotEmpty() }.toSet()
    val whole = key(artist)
    if (whole.isEmpty()) return null
    val tagged = names(artist)
    val words = " " + normalizeName(artist) + " "
    // The whole tag, or whole names in it.
    fun isArtist(side: String) = key(side) == whole || names(side).let { it.isNotEmpty() && tagged.containsAll(it) }
    // Part of a name: "Queen" in "Queen Official", "Juice WRLD" in "JuiceWRLD999".
    fun looksLikeArtist(side: String) = key(side).let {
        it.isNotEmpty() && (" ${normalizeName(side)} " in words || it.length >= 4 && whole.startsWith(it))
    }
    // The side that matches and the title next to it. What stands in brackets after the
    // artist belongs to the song: "Smooth - Santana (feat. Rob Thomas)".
    fun beside(sure: Boolean, asTag: Boolean = true, matches: (String) -> Boolean): TitleBesideArtist? {
        fun found(side: String, title: String): TitleBesideArtist? {
            if (matches(side)) return TitleBesideArtist(title, if (asTag) artist else side, sure)
            val name = side.replace(BRACKETED, "").trim()
            if (name.isEmpty() || name == side || !matches(name)) return null
            val extras = BRACKETED.findAll(side).joinToString("") { " " + it.value.trim() }
            return TitleBesideArtist(title + extras, if (asTag) artist else name, sure)
        }
        return sides.firstNotNullOfOrNull { found(it.first, it.second) }
            ?: sides.asReversed().firstNotNullOfOrNull { found(it.second, it.first) }
    }
    // A channel's name for the same artist: the title has the real one.
    val channelOf = key(artist.replace(CHANNEL_WORDS, "")).takeIf { it.isNotEmpty() && it != whole }
    return beside(true, matches = ::isArtist)
        ?: channelOf?.let { name -> beside(true, asTag = false) { key(it) == name } }
        ?: beside(false, matches = ::looksLikeArtist)
}

/** Like [bestSongMatch], for an album by name (and artist when known), with a cover. */
fun bestAlbumMatch(results: List<FoundInfo>, album: String, artist: String): FoundInfo? =
    results.filter { it.coverUrl != null }.mapNotNull { found ->
        val albumScore = nameScore(found.album, album)
        val artistScore = if (artist.isBlank()) 1 else maxOf(nameScore(found.artist, artist), nameScore(found.albumArtist, artist))
        if (albumScore == 0 || artistScore == 0) null else found to albumScore * 2 + artistScore
    }.maxByOrNull { it.second }?.first

/**
 * Tag-editor fields (jaudiotagger key -> value) with the empty ones among
 * ALBUM, ALBUM_ARTIST, YEAR, GENRE and TRACK filled from [found]; fields
 * that already have a value are never changed. Returns which keys it filled.
 */
fun fillEmptyFields(fields: List<Pair<String, String>>, found: FoundInfo): Pair<List<Pair<String, String>>, Set<String>> {
    val offered = mapOf(
        "ALBUM" to found.album,
        "ALBUM_ARTIST" to found.albumArtist,
        "YEAR" to if (found.year > 0) found.year.toString() else "",
        "GENRE" to found.genre,
        "TRACK" to if (found.trackNumber > 0) found.trackNumber.toString() else "",
    ).filterValues { it.isNotBlank() }
    val filled = HashSet<String>()
    val updated = fields.map { (key, value) ->
        val new = offered[key]
        if (value.isBlank() && new != null) {
            filled += key
            key to new
        } else key to value
    }
    return updated to filled
}

/** "album|artist", normalized: the key a found cover is saved under (see MetadataRepository). */
fun albumCoverKey(album: String, artist: String): String = normalizeName(album) + "|" + normalizeName(artist)

/**
 * Whether [track]'s album name is a real tag. Android names an untagged
 * song's album after its folder ("Music"), which isn't an album to look up.
 */
fun hasRealAlbum(track: Track): Boolean {
    val album = normalizeName(track.album)
    if (album.isEmpty() || album == "unknown") return false
    val folder = track.folderKey.substringAfter('|').trimEnd('/').substringAfterLast('/')
    return album != normalizeName(folder)
}

/**
 * The key a found cover for [track] is saved under: its album's
 * ([albumCoverKey]), or the song's own when it has no real album.
 */
fun foundCoverKey(track: Track): String =
    if (hasRealAlbum(track)) albumCoverKey(track.album, track.artist)
    else "song|" + normalizeName(track.title) + "|" + normalizeName(track.artist)

/**
 * A downloaded song's title as a search term: no "[Official Music Video]"-
 * style extras, and no "Artist - " in front when that's the song's artist.
 */
fun songSearchTitle(title: String, artist: String): String {
    var s = title.replace(Regex("[(\\[【][^)\\]】]*[)\\]】]"), " ").replace(Regex("\\s+"), " ").trim()
    val dash = s.indexOf(" - ")
    if (dash > 0 && artist.isNotBlank() && normalizeName(s.substring(0, dash)) == normalizeName(artist)) {
        s = s.substring(dash + 3).trim()
    }
    return s.ifEmpty { title }
}
