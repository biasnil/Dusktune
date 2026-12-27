package com.biasnil.audioforge.data

import android.content.Context
import android.util.Log
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.Job
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.updateAndGet
import kotlinx.coroutines.launch
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import org.json.JSONObject
import java.io.File

data class Playlist(
    val id: String,
    val name: String,
    val trackUris: List<String>,
    /** Your own cover (file name in files/PlaylistCovers); null = a grid of its album covers. */
    val coverFile: String? = null,
)

/** One video assigned to a set of songs (the desktop's WallpaperEntry). */
data class WallpaperEntry(val id: String, val videoUri: String, val trackUris: List<String>)

/** Light/dark: following the phone (System), or fixed. */
enum class Appearance { System, Light, Dark }

/** Settings -> Appearance -> Colours: the app's blue, the wallpaper's (Material You), or a chosen accent. */
enum class ColourStyle { AudioForge, MaterialYou, Custom }

/** Albums tab: big covers (two across), small covers (three or more across), or a list. */
enum class AlbumLayout { Grid, SmallGrid, List }

/** Effects page -> 3D Surround: headphone virtualization, sized like the space it imitates. */
enum class SurroundPreset { Off, Room, Hall, Stadium }

/** Effects page -> Reverb, separate from (and stacking with) the surround. */
enum class ReverbPreset { Off, SmallRoom, LargeRoom, Hall, Plate }

/** Everything the app remembers between launches (the desktop's AudioForge.ini). */
data class AppSettings(
    val appearance: Appearance = Appearance.System,
    /** Dark mode on true black (OLED); off = a soft dark grey. On by default: the look until now. */
    val pureBlack: Boolean = true,
    val colourStyle: ColourStyle = ColourStyle.AudioForge,
    /** ColourStyle.Custom's accent (ARGB), one of ui.theme.ACCENT_SWATCHES. */
    val accentColor: Int = DEFAULT_ACCENT,
    val includePhoneLibrary: Boolean = true,
    /** Tree URIs of added folders (read permission is persisted for each). */
    val folders: List<String> = emptyList(),
    val playlists: List<Playlist> = emptyList(),
    /** Your rule-based playlists (the built-in smart lists are SmartPlaylist.BUILT_IN). */
    val smartPlaylists: List<SmartPlaylist> = emptyList(),
    /** Names of hidden LibraryTab entries. */
    val hiddenTabs: Set<String> = emptySet(),
    /** The tabs in the tab bar, in order (see TabBar.kt); null = not chosen yet, the first visible ones. */
    val tabBar: List<String>? = null,
    /** 0-200: above 100 is the desktop's volume boost. */
    val volumePercent: Int = 100,
    val replayGainEnabled: Boolean = true,
    val crossfadeEnabled: Boolean = false,
    val crossfadeSeconds: Int = 5,
    val eqEnabled: Boolean = false,
    /** One per band, see EqualizerSettings.FREQUENCIES_HZ. */
    val eqBandGainsDb: List<Float> = List(EQ_BAND_COUNT) { 0f },
    val eqPostGainDb: Float = 0f,
    /** Equalizer -> "A separate EQ for each device": [deviceSounds] is swapped in when the output changes. */
    val deviceSoundEnabled: Boolean = false,
    /** By OutputDevice.key, in the order first seen. */
    val deviceSounds: Map<String, DeviceSound> = emptyMap(),
    // Effects page.
    /** 0 = off, up to ToneParams.MAX_BASS_BOOST_DB. */
    val bassBoostDb: Float = 0f,
    /** More bass and treble the lower the phone's volume (the equal-loudness contours). */
    val loudnessEnabled: Boolean = false,
    /** Turns peaks down smoothly instead of clipping them (matters above 100% volume). */
    val limiterEnabled: Boolean = true,
    /** Karaoke: 0-100, how much of the voice in the middle is taken out; 0 = off. */
    val karaokeVocalRemovalPercent: Int = 0,
    /** Karaoke: the key change in semitones, without changing the speed. */
    val karaokeKeySemitones: Int = 0,
    val monoAudio: Boolean = false,
    /** -100 (left only) .. 0 .. 100 (right only). */
    val balancePercent: Int = 0,
    /** Podcasts: every pause is skipped. */
    val skipSilencePodcasts: Boolean = false,
    /** Songs: only the silence before the first sound and in the last seconds (never mid-song). */
    val skipSilenceSongs: Boolean = false,
    /** Android 14+: send music to a USB DAC untouched (see BitPerfectOutput). */
    val bitPerfectUsb: Boolean = false,
    /** AutoEq headphone correction; null = off. A copy, so it keeps working if the bundled list changes. */
    val headphoneCorrection: HeadphoneProfile? = null,
    val surroundPreset: SurroundPreset = SurroundPreset.Off,
    /** 0-100: how much of the virtual room is mixed in. */
    val surroundAmountPercent: Int = 50,
    /** 0-200: 0 = mono, 100 = unchanged. */
    val stereoWidthPercent: Int = 100,
    val reverbPreset: ReverbPreset = ReverbPreset.Off,
    /** 0-100: dry/wet balance. */
    val reverbMixPercent: Int = 30,
    /** Lets Android's own spatial audio process the music (only shown where supported); off while 3D Surround is on. */
    val androidSpatialAudio: Boolean = true,
    /** Encrypted with a key in the Android Keystore -- see SecretBox. */
    val musixmatchKeyEncrypted: String = "",
    val videoWallpaperEnabled: Boolean = true,
    /** 0-100; 100 = fully visible. */
    val videoWallpaperOpacityPercent: Int = 100,
    /** Used when the playing song has no wallpaper of its own; "" = none. */
    val globalWallpaperUri: String = "",
    val wallpapers: List<WallpaperEntry> = emptyList(),
    /** Phone-library folders whose songs are hidden (Track.folderKey values; subfolders included). */
    val hiddenFolders: Set<String> = emptySet(),
    /** Sleep timer: fade out over the last 30 s (10 s for "end of song"). */
    val sleepFadeOut: Boolean = true,
    /** Tracks of 10+ minutes continue where you stopped. */
    val rememberLongTrackPosition: Boolean = true,
    /** A song tapped in a search plays at once and the queue goes on after it; off: the results become the queue. */
    val searchKeepsQueue: Boolean = true,
    // Smart Options (need "Analyze Your Songs' Key and BPM" to have run once).
    val analysisCompleted: Boolean = false,
    /** Same-album songs play gapless, crossfades start at the real fade-out, silence is skipped. */
    val smartTransitions: Boolean = false,
    /** The next song's tempo is matched and its beats lined up during a crossfade. */
    val beatMatchedCrossfade: Boolean = false,
    /** Smart shuffle puts songs in compatible keys and similar tempos next to each other. */
    val harmonicShuffle: Boolean = false,
    /** The synced lyric line being sung, in place of the artist on the lock screen and Android Auto. */
    val lyricsOnNowPlaying: Boolean = false,
    /** Settings -> About: look for a newer Android release on GitHub at most once a day. */
    val autoUpdateCheck: Boolean = true,
    val lastUpdateCheckMs: Long = 0,
    /** The newest Android version the last check found ("" = this one is the newest). */
    val latestKnownVersion: String = "",
    /** Now Playing's visualizer look (Settings -> Visualizer). */
    val visualizerStyle: VisualizerStyle = VisualizerStyle.ClassicBars,
    /** GIFs / looping videos the visualizer shows instead of its style (see CustomMediaRepository). */
    val customMedia: List<CustomMediaEntry> = emptyList(),
    /**
     * Folders whose songs are podcasts: added folders (tree URIs) and
     * phone-library folders (Track.folderKey values, subfolders included).
     * Their songs only show in the Podcasts tab and are never analyzed.
     */
    val podcastFolders: Set<String> = emptySet(),
    /** Folders whose songs are audiobooks (added folders by tree URI, phone folders by folder key); see Audiobooks.kt. */
    val audiobookFolders: Set<String> = emptySet(),
    val albumLayout: AlbumLayout = AlbumLayout.Grid,
    /** Download from link: smart title detection and its rules (see TitleCleaner). */
    val titleRules: TitleRules = TitleRules(),
    /** Charts tab and Top Podcasts: the country ("" = the phone's), and which chart. */
    val chartCountry: String = "",
    val podcastChartCountry: String = "",
    val chartKind: ChartKind = ChartKind.Songs,
    /** Followed charts are checked once a day, with one notification when songs are new (ChartCheckWorker). */
    val chartNotifications: Boolean = false,
    /** Library: music under 5 seconds or over 15 minutes is left out (see isOutsideLengthLimits) ... */
    val skipShortAndLong: Boolean = true,
    /** ... unless the user added it by hand (track URIs; imported songs are added too). */
    val addedByHand: Set<String> = emptySet(),
    /** Songs that Sync brought: shown also while the rest of the phone's music is turned off. */
    val savedBySync: Set<String> = emptySet(),
    /** Sync: playlists and Loved too. */
    val syncLists: Boolean = true,
    /** Sync: the paired device may control this phone's player. */
    val syncAllowControl: Boolean = true,
    /** Whether the user was told, once, that songs were left out for their length. */
    val lengthNoticeShown: Boolean = false,
) {
    val smartEnabled: Boolean get() = analysisCompleted && smartTransitions
    val beatMatchEnabled: Boolean get() = analysisCompleted && beatMatchedCrossfade && crossfadeEnabled
    val harmonicEnabled: Boolean get() = analysisCompleted && harmonicShuffle

    companion object {
        const val EQ_BAND_COUNT = 10
        /** The app's blue (iOS system blue). */
        const val DEFAULT_ACCENT = 0xFF0A84FF.toInt()
        const val MAX_VOLUME_PERCENT = 200
        const val MAX_STEREO_WIDTH_PERCENT = 200
        const val MAX_KEY_SEMITONES = 12
        val CROSSFADE_SECONDS_RANGE = 2..15
    }
}

/**
 * Settings + playlists, kept in memory as a [StateFlow] and saved to
 * files/audioforge.json on every change (Android's built-in org.json, so
 * no extra library).
 */
class AppStore(context: Context, private val scope: CoroutineScope) {

    private val file = File(context.filesDir, FILE_NAME)
    private val writeLock = Mutex()
    private val _settings = MutableStateFlow(read())
    val settings: StateFlow<AppSettings> = _settings.asStateFlow()

    /** The pending save: settings are written once changes pause (a slider drag is one save, not hundreds). */
    private var saveJob: Job? = null

    fun update(transform: (AppSettings) -> AppSettings) {
        _settings.updateAndGet(transform)
        saveJob?.cancel()
        saveJob = scope.launch(Dispatchers.IO) {
            delay(SAVE_DELAY_MS)
            // Always writes the latest value, so writes finishing out of
            // order can't leave an older snapshot on disk.
            writeLock.withLock { write(_settings.value) }
        }
    }

    /** Saves any pending change now (when the app goes to the background, in case it's closed). */
    fun flush() {
        if (saveJob?.isActive != true) return
        saveJob?.cancel()
        saveJob = scope.launch(Dispatchers.IO) { writeLock.withLock { write(_settings.value) } }
    }

    private fun read(): AppSettings {
        if (!file.exists()) return AppSettings()
        return try {
            settingsFromJson(JSONObject(file.readText()))
        } catch (e: Exception) {
            // A corrupt file shouldn't stop the app from starting.
            Log.w(TAG, "Couldn't read $FILE_NAME, starting with defaults", e)
            AppSettings()
        }
    }

    private fun write(settings: AppSettings) {
        val root = settingsToJson(settings)
        try {
            if (!writeAtomically(file, root.toString())) {
                Log.w(TAG, "Couldn't replace $FILE_NAME")
            }
        } catch (e: Exception) {
            Log.w(TAG, "Couldn't save $FILE_NAME", e)
        }
    }

    private companion object {
        const val TAG = "AppStore"
        const val FILE_NAME = "audioforge.json"
        /** How long changes must pause before they're written. */
        const val SAVE_DELAY_MS = 500L
    }
}
