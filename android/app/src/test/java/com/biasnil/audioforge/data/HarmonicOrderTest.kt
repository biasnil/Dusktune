package com.biasnil.audioforge.data

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test
import kotlin.math.max

class HarmonicOrderTest {

    private fun song(key: Int?, bpm: Double?) = SongAnalysis(
        durationMs = 200_000,
        bpm = bpm,
        bpmConfidence = 1.0,
        firstBeatMs = 0.0,
        keyIndex = key,
        keyConfidence = 1.0,
        audioStartMs = 0,
        audioEndMs = 200_000,
        outroStartMs = 190_000,
    )

    private fun expectedScore(a: SongAnalysis, b: SongAnalysis): Double {
        var score = 0.0
        val keyA = a.key
        val keyB = b.key
        if (keyA != null && keyB != null) {
            if (keyA == keyB) score += 3 else if (keyA.isCompatible(keyB)) score += 2
        }
        val bpmA = a.bpm
        val bpmB = b.bpm
        if (bpmA != null && bpmB != null) {
            val ratio = listOf(bpmA / bpmB, bpmA * 2 / bpmB, bpmA / (bpmB * 2)).minOf { max(it, 1 / it) }
            if (ratio <= 1.06) score += 2 else if (ratio <= 1.12) score += 1
        }
        return score
    }

    @Test
    fun `scores follow the key wheel and the tempo rule`() {
        val songs = ((0..23) + null).flatMap { key ->
            listOf(null, 62.0, 90.0, 95.5, 100.0, 124.0, 180.0).map { song(key, it) }
        }
        for (a in songs) for (b in songs) assertEquals(expectedScore(a, b), compatibility(a, b), 0.0)
        assertEquals(0.0, compatibility(null, songs.first()), 0.0)
    }

    @Test
    fun `only bpm and key lists follow the analysis`() {
        assertFalse(SmartPlaylist.BUILT_IN.any { it.usesAnalysis })
        assertTrue(SmartPlaylist(name = "Fast", sort = SmartSort.Bpm).usesAnalysis)
        assertTrue(SmartPlaylist(name = "Am", rules = listOf(SmartRule(field = SmartField.Key))).usesAnalysis)
    }
}
