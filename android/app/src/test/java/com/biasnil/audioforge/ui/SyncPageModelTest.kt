package com.biasnil.audioforge.ui

import com.biasnil.audioforge.sync.CopyProblem
import com.biasnil.audioforge.sync.CopyProgress
import com.biasnil.audioforge.sync.CopyState
import com.biasnil.audioforge.sync.LinkProblem
import com.biasnil.audioforge.sync.PairState
import com.biasnil.audioforge.sync.PlanSong
import com.biasnil.audioforge.sync.PlayOn
import com.biasnil.audioforge.sync.RemotePlayer
import com.biasnil.audioforge.sync.SyncPlan
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.runBlocking
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotEquals
import org.junit.Assert.assertSame
import org.junit.Assert.assertTrue
import org.junit.Test

class SyncPageModelTest {
    private fun song(e: String, size: Long = 1_000_000, title: String = "Song $e") = PlanSong(e, title, "Artist", size)
    private val gb = 1_000_000_000L
    private val plan = SyncPlan(
        toHere = listOf(song("a"), song("b", 3_000_000)),
        toThere = listOf(song("c")),
        checkHere = listOf(song("d")),
        checkThere = listOf(song("e")),
        freeHere = 10 * gb,
        freeThere = 10 * gb,
    )
    private val copying = CopyState.Copying(CopyProgress(), CopyProgress(), waiting = false, byOther = true)

    private fun step(
        pair: PairState = PairState.Off, name: String? = null, copy: CopyState = CopyState.Idle,
        method: PairMethod = PairMethod.None, another: Boolean = false,
    ) = syncStep(pair, name, copy, method, another)

    // --- Which step ---

    @Test
    fun notPairedGoesFromTheChoiceToTheChosenWay() {
        assertEquals(SyncStep.Start, step())
        assertEquals(SyncStep.Code(null), step(method = PairMethod.Show))
        val showing = PairState.Showing("AFSYNC:1?", "K7QF-2M9X", 60_000)
        assertEquals(SyncStep.Code(showing), step(showing, method = PairMethod.Show))
        assertEquals(SyncStep.Scan, step(method = PairMethod.Scan))
        assertEquals(SyncStep.Type, step(method = PairMethod.Type))
        assertEquals(SyncStep.Joining, step(PairState.Joining, method = PairMethod.Scan))
        assertEquals(SyncStep.PairFailed(LinkProblem.WrongCode), step(PairState.Failed(LinkProblem.WrongCode), method = PairMethod.Type))
    }

    @Test
    fun pairedShowsTheDeviceEvenBeforeItsNameIsSaved() {
        assertEquals(SyncStep.Home("DESK-1", true), step(PairState.Paired("DESK-1"), method = PairMethod.Show))
        assertEquals(SyncStep.Home("DESK-1", false), step(name = "DESK-1"))
        assertEquals(SyncStep.Start, step(name = "DESK-1", another = true))
        assertEquals(SyncStep.Scan, step(name = "DESK-1", another = true, method = PairMethod.Scan))
    }

    @Test
    fun aRunningCopyIsAlwaysShown() {
        assertEquals(SyncStep.Copying(copying), step(PairState.Joining, "DESK-1", copying, PairMethod.Scan))
        assertEquals(SyncStep.Copying(copying), step(copy = copying)) // forgotten on the other side meanwhile
        assertEquals(SyncStep.Lists, step(PairState.Failed(LinkProblem.Lost), "DESK-1", CopyState.Lists))
    }

    @Test
    fun aPlanOrAResultComesBeforeTheDevice() {
        assertEquals(SyncStep.Reading, step(name = "D", copy = CopyState.Reading))
        assertEquals(SyncStep.Plan(plan), step(PairState.Paired("D"), "D", CopyState.Ready(plan)))
        val done = CopyState.Done(1, 2, 0, stopped = false)
        assertEquals(SyncStep.Result(done), step(name = "D", copy = done))
        assertEquals(SyncStep.CopyFailed(CopyProblem.Busy), step(name = "D", copy = CopyState.Failed(CopyProblem.Busy)))
    }

    @Test
    fun everyProblemHasItsOwnWords() {
        for (pairing in listOf(true, false)) {
            val words = LinkProblem.entries.map { problemWords(it, pairing) }
            assertEquals(words.size, words.map { it.title }.toSet().size)
            assertEquals(words.size, words.map { it.text }.toSet().size)
        }
        assertTrue(problemWords(LinkProblem.NotFound, pairing = false).checks.size >= 4)
        assertEquals(CopyProblem.entries.size, CopyProblem.entries.map(::copyProblemText).toSet().size)
    }

    // --- Small things ---

    @Test
    fun secondsCountDownToZeroAndNeverBeyond() {
        assertEquals(60, secondsLeft(60_000, 0))
        assertEquals(60, secondsLeft(60_000, 999))
        assertEquals(59, secondsLeft(60_000, 1_000))
        assertEquals(1, secondsLeft(60_000, 59_999))
        assertEquals(0, secondsLeft(60_000, 60_000))
        assertEquals(0, secondsLeft(60_000, 90_000))
        assertEquals(60, secondsLeft(Long.MAX_VALUE, 0))
    }

    @Test
    fun cameraAnswers() {
        assertEquals(CameraAccess.Granted, cameraAccess(granted = true, canAskAgain = false))
        assertEquals(CameraAccess.Refused, cameraAccess(granted = false, canAskAgain = true))
        assertEquals(CameraAccess.Blocked, cameraAccess(granted = false, canAskAgain = false))
    }

    @Test
    fun textFromOutsideStaysOnePlainLine() {
        assertEquals("a b c", plainText("a\nb\u0000c"))
        assertEquals("evil3pm.exe", plainText("evil\u202E3pm.exe\u2069"))
        assertEquals("👨‍👩‍👧 مرحبا", plainText(" 👨‍👩‍👧 مرحبا "))
        assertTrue(plainText("x".repeat(100_000)).length <= 300)
    }

    // --- The plan ---

    @Test
    fun missingIsTickedAndToCheckIsNot() {
        val view = planView(plan)
        val totals = planTotals(view, emptyMap(), plan.freeHere, plan.freeThere, lists = true)
        assertEquals(CountAndSize(2, 4_000_000), totals.here)
        assertEquals(CountAndSize(1, 1_000_000), totals.there)
        assertEquals(CopyButton.CopyAllMissing, totals.button)
        assertEquals(setOf("a", "b") to setOf("c"), tickedIds(view, emptyMap()))
    }

    @Test
    fun ticksChangeWhatIsCopied() {
        val view = planView(plan)
        val ticks = mapOf("ha" to false, "te" to true)
        val totals = planTotals(view, ticks, plan.freeHere, plan.freeThere, lists = true)
        assertEquals(CopyButton.CopySome, totals.button)
        assertEquals(1, totals.unticked)
        assertEquals(setOf("b") to setOf("c", "e"), tickedIds(view, ticks))
        // All missing plus one to check isn't "all missing" either.
        assertEquals(CopyButton.CopySome, planTotals(view, mapOf("hd" to true), 10 * gb, 10 * gb, true).button)
    }

    @Test
    fun nothingTickedIsContinueAndNothingToDoIsClose() {
        val none = mapOf("ha" to false, "hb" to false, "tc" to false)
        assertEquals(CopyButton.Continue, planTotals(planView(plan), none, 0, 0, lists = false).button)
        val empty = planView(SyncPlan(emptyList(), emptyList(), emptyList(), emptyList(), 0, 0))
        assertEquals(CopyButton.Continue, planTotals(empty, emptyMap(), 0, 0, lists = true).button)
        assertEquals(CopyButton.Close, planTotals(empty, emptyMap(), 0, 0, lists = false).button)
        assertTrue(planTotals(empty, emptyMap(), 0, 0, lists = true).canCopy) // a full device can still sync its playlists
    }

    @Test
    fun saysHowMuchSpaceIsMissing() {
        val view = planView(plan)
        val enough = planTotals(view, emptyMap(), KEEP_FREE_BYTES + 4_000_000, KEEP_FREE_BYTES + 1_000_000, true)
        assertTrue(enough.canCopy)
        val short = planTotals(view, emptyMap(), KEEP_FREE_BYTES + 3_000_000, 0, true)
        assertEquals(1_000_000, short.shortHere)
        assertEquals(KEEP_FREE_BYTES + 1_000_000, short.shortThere)
        assertFalse(short.canCopy)
        assertTrue(planTotals(view, mapOf("hb" to false, "tc" to false), KEEP_FREE_BYTES + 3_000_000, 0, true).canCopy)
    }

    @Test
    fun hostileSizesAndIdsDoNoHarm() {
        val bad = plan.copy(
            toHere = listOf(song("a", Long.MAX_VALUE), song("a"), song("b", Long.MAX_VALUE), song("n", -5)),
            checkHere = listOf(song("a")), // also missing: shown once
            toThere = listOf(song("a")), // the same id on the other side is another song
            freeHere = -1,
        )
        val view = planView(bad)
        assertEquals(listOf("ha", "hb", "hn"), view.toHere.map { it.key })
        assertEquals(listOf("ta"), view.toThere.map { it.key })
        val keys = view.rows.map { it.key }.toList()
        assertEquals(keys.size, keys.toSet().size)
        val totals = planTotals(view, emptyMap(), bad.freeHere, bad.freeThere, true)
        assertEquals(Long.MAX_VALUE, totals.here.bytes)
        assertTrue(totals.shortHere > 0)
        assertEquals(0, view.toHere.last().song.sizeBytes)
    }

    @Test
    fun ticksSurviveTheSamePlanAndANewSyncStartsFresh() = runBlocking {
        val choices = SyncPlanChoices(Dispatchers.Unconfined)
        choices.show(plan)
        val view = choices.view.value!!
        choices.setTicked(view.toHere, false)
        choices.show(plan) // the phone was turned
        assertSame(view, choices.view.value)
        assertFalse(isTicked(view.toHere[0], choices.ticks.value))
        choices.clear()
        assertEquals(null, choices.view.value)
        choices.show(plan)
        assertTrue(isTicked(choices.view.value!!.toHere[0], choices.ticks.value))
    }

    @Test
    fun droppedSongsStayAwayWhenThePlanIsMadeAgain() = runBlocking {
        val choices = SyncPlanChoices(Dispatchers.Unconfined)
        choices.show(plan)
        val first = choices.view.value!!
        choices.setTicked(listOf(first.toHere[1]), false)
        choices.dropped(listOf(first.toHere[0]))
        assertEquals(listOf("hb"), choices.view.value!!.toHere.map { it.key })
        choices.show(plan.copy()) // still with the song in it
        assertEquals(listOf("hb"), choices.view.value!!.toHere.map { it.key })
        assertEquals(setOf<String>() to setOf("c"), tickedIds(choices.view.value!!, choices.ticks.value))
    }

    @Test
    fun aBigPlanIsQuick() {
        val big = plan.copy(toHere = List(50_000) { song("h$it") }, toThere = List(50_000) { song("t$it") })
        val start = System.nanoTime()
        val view = planView(big)
        assertEquals(50_000, planTotals(view, emptyMap(), 1000 * gb, 1000 * gb, true).here.songs)
        assertTrue((System.nanoTime() - start) / 1_000_000 < 5_000)
    }

    @Test
    fun progressStaysBetweenNothingAndAll() {
        assertEquals(0f, copyFraction(CopyProgress()))
        assertEquals(0.5f, copyFraction(CopyProgress(done = 1, total = 8, bytes = 5, totalBytes = 10)))
        assertEquals(0.5f, copyFraction(CopyProgress(done = 3, failed = 1, total = 8)))
        assertEquals(1f, copyFraction(CopyProgress(done = 9, total = 8)))
        assertEquals(0f, copyFraction(CopyProgress(bytes = -4, totalBytes = 10)))
    }

    // --- Play on ---

    @Test
    fun positionIsCountedOnWhilePlaying() {
        val player = RemotePlayer(playing = true, durMs = 200_000, posMs = 10_000, at = 5_000)
        assertEquals(12_000, remotePositionMs(player, 7_000))
        assertEquals(10_000, remotePositionMs(player, 4_000)) // a clock that reads earlier doesn't go back
        assertEquals(14_000, remotePositionMs(player.copy(rate = 2f), 7_000))
        assertEquals(10_000, remotePositionMs(player.copy(playing = false), 90_000))
        assertEquals(200_000, remotePositionMs(player, 900_000))
    }

    @Test
    fun positionSurvivesNonsense() {
        val player = RemotePlayer(playing = true, durMs = 1_000, posMs = -50, at = Long.MIN_VALUE / 2, rate = Float.NaN)
        assertEquals(1_000, remotePositionMs(player, 0))
        assertTrue(remotePositionMs(player.copy(durMs = -1, rate = Float.POSITIVE_INFINITY), 0) >= 0)
        assertEquals(0, remotePositionMs(player.copy(playing = false), 0))
    }

    @Test
    fun playOnSaysWhyNot() {
        val can = setOf("player", "both")
        assertEquals(PlayOnChoice.Ok, playOnChoice(PlayOn.There, PlayOn.Here, can, music = true))
        assertEquals(PlayOnChoice.NotConnected, playOnChoice(PlayOn.Both, PlayOn.Here, null, music = true))
        assertEquals(PlayOnChoice.MusicOnly, playOnChoice(PlayOn.There, PlayOn.Here, can, music = false))
        assertEquals(PlayOnChoice.NeedsUpdate, playOnChoice(PlayOn.Both, PlayOn.Here, setOf("player"), music = true))
        // Coming back always works, also without a connection.
        assertEquals(PlayOnChoice.Ok, playOnChoice(PlayOn.Here, PlayOn.There, null, music = false))
    }

    @Test
    fun modesGoRoundAlsoFromAnUnknownOne() {
        assertEquals(listOf("random", "smart", "off", "off"), listOf("off", "random", "smart", "?").map(::nextShuffle))
        assertEquals(listOf("all", "one", "off", "off"), listOf("off", "all", "one", "?").map(::nextRepeat))
    }

    @Test
    fun aDraggedSliderSendsAtMostFiveASecond() {
        val limit = SendLimit()
        assertEquals(5, (0L until 1000L step 10).count(limit::allow))
    }

    @Test
    fun syncPageSurvivesTheAppBeingClosed() {
        val page = Page.SettingsSectionPage(SettingsSection.Sync.key, "sync.lists")
        assertEquals(page, Page.decode(page.encode()))
        assertNotEquals(-1, settingsCatalogIds().indexOf("sync.lists"))
    }
}
