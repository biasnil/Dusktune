package com.biasnil.audioforge.ui

import androidx.compose.runtime.saveable.SaverScope
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

class SelectionSaverTest {

    private val scope = SaverScope { true }
    private val saver = SelectionSaver(listOf("old"))

    private fun save(selection: Set<String>) = with(saver) { scope.save(selection) }

    @Test
    fun `a small selection is saved as it is`() {
        assertEquals(setOf("a", "b"), saver.restore(save(setOf("a", "b"))))
        assertEquals(emptySet<String>(), saver.restore(save(emptySet())))
    }

    @Test
    fun `a large selection comes back without filling the saved state`() {
        val selection = (1..SelectionSaver.MAX_IN_BUNDLE + 1).mapTo(LinkedHashSet()) { "content://media/$it" }
        val saved = save(selection)
        assertTrue(saved.size == 1)
        assertEquals(selection, saver.restore(saved))
    }
}
