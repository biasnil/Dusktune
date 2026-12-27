package com.biasnil.audioforge.ui

import org.junit.Assert.assertEquals
import org.junit.Test

/** The editor's address survives a restart of the app, also when it was opened to make a ringtone. */
class SongEditorPageAddressTest {
    @Test
    fun comesBackAsItWas() {
        for (ringtone in listOf(true, false)) {
            val page = Page.SongEditor("content://media/external/audio/media/7", ringtone)
            assertEquals(page, Page.decode(page.encode()))
        }
    }
}
