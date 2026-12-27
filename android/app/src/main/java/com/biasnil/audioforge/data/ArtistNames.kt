package com.biasnil.audioforge.data

/** What's known about artists' names without internet; the GitHub version bundles a table for it (linkdownload/ArtistTable.kt). */
interface ArtistNames {
    /** 0: no artist is called [name]; 1: hardly anyone knows them ... 15: very well known. */
    fun known(name: String): Int

    /** 0: nothing by others is called [name]; 15: very many songs and albums are. "Lost" is a band, but mostly a title. */
    fun titled(name: String): Int

    /** Whether [artist] made a single, EP or album called [title]. False can also mean that it isn't in the table. */
    fun made(artist: String, title: String): Boolean
}
