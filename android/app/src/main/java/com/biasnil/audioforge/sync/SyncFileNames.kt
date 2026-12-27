package com.biasnil.audioforge.sync

/** The only file endings Sync ever copies. */
val SYNC_EXTENSIONS: Set<String> = setOf("mp3", "m4a", "aac", "flac", "ogg", "opus", "wav")

/**
 * A file name (without its ending) from the other device, made safe here
 * whatever was sent: no folders, no characters Windows or Android refuse, at
 * most 120 characters and 200 bytes.
 */
fun safeSongName(name: String): String {
    val cleaned = name.filterNot { it in "\\/:*?\"<>|" || it.isISOControl() || it.category == CharCategory.FORMAT }.trim { it == ' ' || it == '.' || it == '\u00a0' }
    val out = StringBuilder()
    var bytes = 0
    var i = 0
    while (i < cleaned.length && out.length < 120) {
        val c = cleaned.codePointAt(i)
        val part = String(Character.toChars(c))
        bytes += part.toByteArray(Charsets.UTF_8).size
        if (bytes > 200) break
        out.append(part)
        i += part.length
    }
    val safe = out.toString().trimEnd(' ', '.').ifEmpty { "Song" }
    return if (safe.substringBefore('.').trimEnd().uppercase() in RESERVED) "${safe}_" else safe
}

/** Names Windows keeps for devices; a card or folder may be shared with a PC. */
private val RESERVED = setOf("CON", "PRN", "AUX", "NUL") + "123456789¹²³".flatMap { listOf("COM$it", "LPT$it") }
