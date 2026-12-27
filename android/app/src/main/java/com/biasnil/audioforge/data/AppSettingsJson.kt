package com.biasnil.audioforge.data

import org.json.JSONArray
import org.json.JSONObject

internal fun settingsFromJson(root: JSONObject): AppSettings = AppSettings()
    .withLook(root)
    .withLibrary(root)
    .withPlayback(root)
    .withEqualizer(root)
    .withEffects(root)
    .withOnline(root)

internal fun settingsToJson(settings: AppSettings): JSONObject = JSONObject()
    .put("version", 1)
    .putLook(settings)
    .putLibrary(settings)
    .putPlayback(settings)
    .putEqualizer(settings)
    .putEffects(settings)
    .putOnline(settings)

private fun AppSettings.withLook(root: JSONObject) = copy(
    // Older versions only had a dark-theme switch.
    appearance = Appearance.entries.firstOrNull { it.name == root.optString("appearance") }
        ?: if (root.has("darkTheme")) {
            if (root.optBoolean("darkTheme", true)) Appearance.Dark else Appearance.Light
        } else Appearance.System,
    pureBlack = root.optBoolean("pureBlack", true),
    colourStyle = root.optEnum("colourStyle", ColourStyle.AudioForge),
    accentColor = root.optInt("accentColor", AppSettings.DEFAULT_ACCENT),
    albumLayout = root.optEnum("albumLayout", AlbumLayout.Grid),
    // "Tracks" is now Songs, which can't be hidden.
    hiddenTabs = root.optJSONArray("hiddenTabs").toStringList().toSet() - "Tracks",
    tabBar = root.optJSONArray("tabBar")?.toStringList(),
    visualizerStyle = root.optEnum("visualizerStyle", VisualizerStyle.ClassicBars),
    customMedia = root.optJSONArray("customMedia").toObjects().map(::readCustomMedia),
    videoWallpaperEnabled = root.optBoolean("videoWallpaperEnabled", true),
    videoWallpaperOpacityPercent = root.optInt("videoWallpaperOpacityPercent", 100).coerceIn(0, 100),
    globalWallpaperUri = root.optString("globalWallpaperUri", ""),
    wallpapers = root.optJSONArray("wallpapers").toObjects().map(::readWallpaper),
)

private fun JSONObject.putLook(settings: AppSettings): JSONObject = this
    .put("appearance", settings.appearance.name)
    .put("pureBlack", settings.pureBlack)
    .put("colourStyle", settings.colourStyle.name)
    .put("accentColor", settings.accentColor)
    .put("albumLayout", settings.albumLayout.name)
    .put("hiddenTabs", JSONArray(settings.hiddenTabs.toList()))
    .apply { settings.tabBar?.let { put("tabBar", JSONArray(it)) } }
    .put("visualizerStyle", settings.visualizerStyle.name)
    .put("customMedia", JSONArray(settings.customMedia.map(::writeCustomMedia)))
    .put("videoWallpaperEnabled", settings.videoWallpaperEnabled)
    .put("videoWallpaperOpacityPercent", settings.videoWallpaperOpacityPercent)
    .put("globalWallpaperUri", settings.globalWallpaperUri)
    .put("wallpapers", JSONArray(settings.wallpapers.map(::writeWallpaper)))

private fun AppSettings.withLibrary(root: JSONObject) = copy(
    includePhoneLibrary = root.optBoolean("includePhoneLibrary", true),
    folders = root.optJSONArray("folders").toStringList(),
    hiddenFolders = root.optJSONArray("hiddenFolders").toStringList().toSet(),
    podcastFolders = root.optJSONArray("podcastFolders").toStringList().toSet(),
    audiobookFolders = root.optJSONArray("audiobookFolders").toStringList().toSet(),
    playlists = root.optJSONArray("playlists").toObjects().map(::readPlaylist),
    smartPlaylists = root.optJSONArray("smartPlaylists").toObjects().map(::readSmartPlaylist),
    titleRules = root.optJSONObject("titleRules")?.let(::readTitleRules) ?: TitleRules(),
    skipShortAndLong = root.optBoolean("skipShortAndLong", true),
    lengthNoticeShown = root.optBoolean("lengthNoticeShown", false),
    addedByHand = root.optJSONArray("addedByHand").toStringList().toSet(),
    savedBySync = root.optJSONArray("savedBySync").toStringList().toSet(),
)

private fun JSONObject.putLibrary(settings: AppSettings): JSONObject = this
    .put("includePhoneLibrary", settings.includePhoneLibrary)
    .put("folders", JSONArray(settings.folders))
    .put("hiddenFolders", JSONArray(settings.hiddenFolders.toList()))
    .put("podcastFolders", JSONArray(settings.podcastFolders.toList()))
    .put("audiobookFolders", JSONArray(settings.audiobookFolders.toList()))
    .put("playlists", JSONArray(settings.playlists.map(::writePlaylist)))
    .put("smartPlaylists", JSONArray(settings.smartPlaylists.map(::writeSmartPlaylist)))
    .put("titleRules", writeTitleRules(settings.titleRules))
    .put("skipShortAndLong", settings.skipShortAndLong)
    .put("lengthNoticeShown", settings.lengthNoticeShown)
    .put("addedByHand", JSONArray(settings.addedByHand.toList()))
    .put("savedBySync", JSONArray(settings.savedBySync.toList()))

private fun AppSettings.withPlayback(root: JSONObject) = copy(
    volumePercent = root.optInt("volumePercent", 100).coerceIn(0, AppSettings.MAX_VOLUME_PERCENT),
    replayGainEnabled = root.optBoolean("replayGainEnabled", true),
    crossfadeEnabled = root.optBoolean("crossfadeEnabled", false),
    crossfadeSeconds = root.optInt("crossfadeSeconds", 5).coerceIn(AppSettings.CROSSFADE_SECONDS_RANGE),
    sleepFadeOut = root.optBoolean("sleepFadeOut", true),
    rememberLongTrackPosition = root.optBoolean("rememberLongTrackPosition", true),
    searchKeepsQueue = root.optBoolean("searchKeepsQueue", true),
    analysisCompleted = root.optBoolean("analysisCompleted", false),
    smartTransitions = root.optBoolean("smartTransitions", false),
    beatMatchedCrossfade = root.optBoolean("beatMatchedCrossfade", false),
    harmonicShuffle = root.optBoolean("harmonicShuffle", false),
    lyricsOnNowPlaying = root.optBoolean("lyricsOnNowPlaying", false),
    skipSilencePodcasts = root.optBoolean("skipSilencePodcasts", false),
    skipSilenceSongs = root.optBoolean("skipSilenceSongs", false),
    bitPerfectUsb = root.optBoolean("bitPerfectUsb", false),
)

private fun JSONObject.putPlayback(settings: AppSettings): JSONObject = this
    .put("volumePercent", settings.volumePercent)
    .put("replayGainEnabled", settings.replayGainEnabled)
    .put("crossfadeEnabled", settings.crossfadeEnabled)
    .put("crossfadeSeconds", settings.crossfadeSeconds)
    .put("sleepFadeOut", settings.sleepFadeOut)
    .put("rememberLongTrackPosition", settings.rememberLongTrackPosition)
    .put("searchKeepsQueue", settings.searchKeepsQueue)
    .put("analysisCompleted", settings.analysisCompleted)
    .put("smartTransitions", settings.smartTransitions)
    .put("beatMatchedCrossfade", settings.beatMatchedCrossfade)
    .put("harmonicShuffle", settings.harmonicShuffle)
    .put("lyricsOnNowPlaying", settings.lyricsOnNowPlaying)
    .put("skipSilencePodcasts", settings.skipSilencePodcasts)
    .put("skipSilenceSongs", settings.skipSilenceSongs)
    .put("bitPerfectUsb", settings.bitPerfectUsb)

private fun AppSettings.withEqualizer(root: JSONObject) = copy(
    eqEnabled = root.optBoolean("eqEnabled", false),
    eqBandGainsDb = root.optJSONArray("eqBandGainsDb").toFloatList(AppSettings.EQ_BAND_COUNT),
    eqPostGainDb = root.optDouble("eqPostGainDb", 0.0).toFloat(),
    headphoneCorrection = root.optJSONObject("headphoneCorrection")?.let(::readHeadphoneProfile),
    deviceSoundEnabled = root.optBoolean("deviceSoundEnabled", false),
    deviceSounds = root.optJSONArray("deviceSounds").toObjects().mapNotNull(::readDeviceSound).associateBy { it.device.key },
)

private fun JSONObject.putEqualizer(settings: AppSettings): JSONObject = this
    .put("eqEnabled", settings.eqEnabled)
    .put("eqBandGainsDb", JSONArray(settings.eqBandGainsDb.map { it.toDouble() }))
    .put("eqPostGainDb", settings.eqPostGainDb.toDouble())
    .apply { settings.headphoneCorrection?.let { put("headphoneCorrection", writeHeadphoneProfile(it)) } }
    .put("deviceSoundEnabled", settings.deviceSoundEnabled)
    .put("deviceSounds", JSONArray(settings.deviceSounds.values.map(::writeDeviceSound)))

private fun AppSettings.withEffects(root: JSONObject) = copy(
    bassBoostDb = root.optDouble("bassBoostDb", 0.0).toFloat().coerceIn(0f, 12f),
    loudnessEnabled = root.optBoolean("loudnessEnabled", false),
    limiterEnabled = root.optBoolean("limiterEnabled", true),
    karaokeVocalRemovalPercent = root.optInt("karaokeVocalRemovalPercent", 0).coerceIn(0, 100),
    karaokeKeySemitones = root.optInt("karaokeKeySemitones", 0)
        .coerceIn(-AppSettings.MAX_KEY_SEMITONES, AppSettings.MAX_KEY_SEMITONES),
    monoAudio = root.optBoolean("monoAudio", false),
    balancePercent = root.optInt("balancePercent", 0).coerceIn(-100, 100),
    surroundPreset = root.optEnum("surroundPreset", SurroundPreset.Off),
    surroundAmountPercent = root.optInt("surroundAmountPercent", 50).coerceIn(0, 100),
    stereoWidthPercent = root.optInt("stereoWidthPercent", 100).coerceIn(0, AppSettings.MAX_STEREO_WIDTH_PERCENT),
    reverbPreset = root.optEnum("reverbPreset", ReverbPreset.Off),
    reverbMixPercent = root.optInt("reverbMixPercent", 30).coerceIn(0, 100),
    androidSpatialAudio = root.optBoolean("androidSpatialAudio", true),
)

private fun JSONObject.putEffects(settings: AppSettings): JSONObject = this
    .put("bassBoostDb", settings.bassBoostDb.toDouble())
    .put("loudnessEnabled", settings.loudnessEnabled)
    .put("limiterEnabled", settings.limiterEnabled)
    .put("karaokeVocalRemovalPercent", settings.karaokeVocalRemovalPercent)
    .put("karaokeKeySemitones", settings.karaokeKeySemitones)
    .put("monoAudio", settings.monoAudio)
    .put("balancePercent", settings.balancePercent)
    .put("surroundPreset", settings.surroundPreset.name)
    .put("surroundAmountPercent", settings.surroundAmountPercent)
    .put("stereoWidthPercent", settings.stereoWidthPercent)
    .put("reverbPreset", settings.reverbPreset.name)
    .put("reverbMixPercent", settings.reverbMixPercent)
    .put("androidSpatialAudio", settings.androidSpatialAudio)

private fun AppSettings.withOnline(root: JSONObject) = copy(
    autoUpdateCheck = root.optBoolean("autoUpdateCheck", true),
    lastUpdateCheckMs = root.optLong("lastUpdateCheckMs", 0),
    latestKnownVersion = root.optString("latestKnownVersion", ""),
    chartCountry = root.optString("chartCountry", ""),
    podcastChartCountry = root.optString("podcastChartCountry", ""),
    chartKind = ChartKind.entries.firstOrNull { it.name == root.optString("chartKind") && it != ChartKind.Podcasts }
        ?: ChartKind.Songs,
    chartNotifications = root.optBoolean("chartNotifications", false),
    syncLists = root.optBoolean("syncLists", true),
    syncAllowControl = root.optBoolean("syncAllowControl", true),
    musixmatchKeyEncrypted = root.optString("musixmatchKeyEncrypted", ""),
)

private fun JSONObject.putOnline(settings: AppSettings): JSONObject = this
    .put("autoUpdateCheck", settings.autoUpdateCheck)
    .put("lastUpdateCheckMs", settings.lastUpdateCheckMs)
    .put("latestKnownVersion", settings.latestKnownVersion)
    .put("chartCountry", settings.chartCountry)
    .put("podcastChartCountry", settings.podcastChartCountry)
    .put("chartKind", settings.chartKind.name)
    .put("chartNotifications", settings.chartNotifications)
    .put("syncLists", settings.syncLists)
    .put("syncAllowControl", settings.syncAllowControl)
    .put("musixmatchKeyEncrypted", settings.musixmatchKeyEncrypted)

private fun readCustomMedia(obj: JSONObject) = CustomMediaEntry(
    id = obj.getString("id"),
    uri = obj.optString("uri"),
    isVideo = obj.optBoolean("video", false),
    round = obj.optBoolean("round", true),
    spin = obj.optBoolean("spin", true),
    trackUris = obj.optJSONArray("tracks").toStringList(),
    global = obj.optBoolean("global", false),
)

private fun writeCustomMedia(entry: CustomMediaEntry): JSONObject = JSONObject()
    .put("id", entry.id)
    .put("uri", entry.uri)
    .put("video", entry.isVideo)
    .put("round", entry.round)
    .put("spin", entry.spin)
    .put("tracks", JSONArray(entry.trackUris))
    .put("global", entry.global)

private fun readWallpaper(obj: JSONObject) = WallpaperEntry(
    id = obj.getString("id"),
    videoUri = obj.optString("videoUri"),
    trackUris = obj.optJSONArray("tracks").toStringList(),
)

private fun writeWallpaper(entry: WallpaperEntry): JSONObject = JSONObject()
    .put("id", entry.id)
    .put("videoUri", entry.videoUri)
    .put("tracks", JSONArray(entry.trackUris))

private fun readPlaylist(obj: JSONObject) = Playlist(
    id = obj.getString("id"),
    name = obj.optString("name"),
    trackUris = obj.optJSONArray("tracks").toStringList(),
    coverFile = obj.optString("coverFile").ifEmpty { null },
)

private fun writePlaylist(playlist: Playlist): JSONObject = JSONObject()
    .put("id", playlist.id)
    .put("name", playlist.name)
    .put("tracks", JSONArray(playlist.trackUris))
    .put("coverFile", playlist.coverFile.orEmpty())

private fun readDeviceSound(obj: JSONObject): DeviceSound? {
    val kind = OutputKind.entries.firstOrNull { it.name == obj.optString("kind") } ?: return null
    return DeviceSound(
        device = OutputDevice(kind, obj.optString("productName")),
        eqEnabled = obj.optBoolean("eqEnabled", false),
        eqBandGainsDb = obj.optJSONArray("eqBandGainsDb").toFloatList(AppSettings.EQ_BAND_COUNT),
        eqPostGainDb = obj.optDouble("eqPostGainDb", 0.0).toFloat(),
        headphoneCorrection = obj.optJSONObject("headphoneCorrection")?.let(::readHeadphoneProfile),
    )
}

private fun writeDeviceSound(sound: DeviceSound): JSONObject = JSONObject()
    .put("kind", sound.device.kind.name)
    .put("productName", sound.device.productName)
    .put("eqEnabled", sound.eqEnabled)
    .put("eqBandGainsDb", JSONArray(sound.eqBandGainsDb.map { it.toDouble() }))
    .put("eqPostGainDb", sound.eqPostGainDb.toDouble())
    .apply { sound.headphoneCorrection?.let { put("headphoneCorrection", writeHeadphoneProfile(it)) } }

private fun readSmartPlaylist(obj: JSONObject) = SmartPlaylist(
    id = obj.getString("id"),
    name = obj.optString("name"),
    rules = obj.optJSONArray("rules").toObjects().map { rule ->
        SmartRule(
            field = rule.optEnum("field", SmartField.Genre),
            op = rule.optEnum("op", SmartOperator.Contains),
            value = rule.optString("value"),
        )
    },
    matchAll = obj.optBoolean("matchAll", true),
    limit = if (obj.has("limit")) obj.optInt("limit").takeIf { it > 0 } else null,
    sort = obj.optEnum("sort", SmartSort.Title),
)

private fun writeSmartPlaylist(playlist: SmartPlaylist): JSONObject = JSONObject()
    .put("id", playlist.id)
    .put("name", playlist.name)
    .put("matchAll", playlist.matchAll)
    .put("limit", playlist.limit ?: 0)
    .put("sort", playlist.sort.name)
    .put("rules", JSONArray(playlist.rules.map { rule ->
        JSONObject().put("field", rule.field.name).put("op", rule.op.name).put("value", rule.value)
    }))

/** Older rule versions read the same way; unknown fields are ignored, so nothing the user chose is lost. */
private fun readTitleRules(obj: JSONObject) = TitleRules(
    enabled = obj.optBoolean("enabled", true),
    order = obj.optEnum("order", TitleOrder.Automatic),
    custom = obj.optJSONArray("custom").toStringList().map(String::trim).filter(String::isNotEmpty).distinct(),
    disabled = obj.optJSONArray("disabled").toStringList().toSet(),
)

private fun writeTitleRules(rules: TitleRules): JSONObject = JSONObject()
    .put("version", TitleRules.VERSION)
    .put("enabled", rules.enabled)
    .put("order", rules.order.name)
    .put("custom", JSONArray(rules.custom))
    .put("disabled", JSONArray(rules.disabled.sorted()))

private inline fun <reified T : Enum<T>> JSONObject.optEnum(key: String, default: T): T =
    enumValues<T>().firstOrNull { it.name == optString(key) } ?: default

private fun JSONArray?.toStringList(): List<String> =
    if (this == null) emptyList() else (0 until length()).mapNotNull { optString(it, null) }

private fun JSONArray?.toObjects(): List<JSONObject> =
    if (this == null) emptyList() else (0 until length()).mapNotNull { optJSONObject(it) }

/** Exactly [count] values, 0 dB for any missing ones. */
private fun JSONArray?.toFloatList(count: Int): List<Float> =
    List(count) { index -> this?.optDouble(index, 0.0)?.toFloat()?.takeUnless { it.isNaN() } ?: 0f }

private fun readHeadphoneProfile(obj: JSONObject): HeadphoneProfile? =
    HeadphoneProfile(
        name = obj.optString("name"),
        source = obj.optString("source"),
        kind = obj.optString("kind"),
        preampDb = obj.optDouble("preampDb", 0.0).takeIf { it.isFinite() } ?: 0.0,
        filters = decodeFilters(obj.optString("filters")),
    ).takeIf { it.name.isNotEmpty() && it.filters.isNotEmpty() }

private fun writeHeadphoneProfile(profile: HeadphoneProfile): JSONObject =
    JSONObject()
        .put("name", profile.name)
        .put("source", profile.source)
        .put("kind", profile.kind)
        .put("preampDb", profile.preampDb)
        .put("filters", encodeFilters(profile.filters))
