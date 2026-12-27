package com.biasnil.audioforge.data

import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class FmRadioTest {
    @Test
    fun knowsTheBrandsFmApps() {
        for (name in listOf(
            "com.caf.fmradio", "com.android.fmradio", "com.miui.fm", "com.android.mmifm", "com.motorola.fmplayer",
            "com.hmdglobal.app.fmradio", "com.sec.android.app.fm", "com.huawei.android.FMRadio", "com.tcl.fmradio",
        )) assertTrue(name, FmRadio.isFmApp(name))
    }

    @Test
    fun otherAppsAreNotFm() {
        // com.samsung.android.fmm is Samsung's Find My Mobile.
        for (name in listOf("com.samsung.android.fmm", "fm.last.android", "com.biasnil.audioforge", "com.android.settings", "com.heytap.music"))
            assertFalse(name, FmRadio.isFmApp(name))
    }
}
