package com.biasnil.audioforge.ui

import android.content.Context
import android.util.Log
import androidx.compose.runtime.Stable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import com.biasnil.audioforge.R
import com.biasnil.audioforge.data.LibraryRepository
import com.biasnil.audioforge.data.Track
import com.biasnil.audioforge.edit.AudioEdit
import com.biasnil.audioforge.edit.EditSaver
import com.biasnil.audioforge.edit.RingtoneSetter
import com.biasnil.audioforge.edit.RingtoneUse
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import java.io.File

@Stable
internal class AudioEditorOutput(
    private val context: Context,
    private val library: LibraryRepository,
    private val scope: CoroutineScope,
    private val track: Track,
    private val editor: AudioEditorState,
    private val workDir: File,
) {
    var progress by mutableStateOf<Float?>(null)
        private set

    var message by mutableStateOf<String?>(null)

    fun save(replace: Boolean, writeFile: (Track, suspend () -> Unit, (Throwable?) -> Unit) -> Unit) {
        val edit = editor.edit
        editor.stopPreview()
        progress = 0f
        scope.launch {
            val rendered = try {
                withContext(Dispatchers.IO) { render(edit, "out") }
            } catch (e: CancellationException) {
                throw e
            } catch (e: Exception) {
                progress = null
                message = context.getString(R.string.editor_save_failed)
                return@launch
            }
            if (replace) replaceOriginal(rendered, writeFile) else saveCopy(rendered)
        }
    }

    fun setSound(use: RingtoneUse) {
        val part = editor.selectedPart
        editor.stopPreview()
        progress = 0f
        scope.launch {
            message = try {
                withContext(Dispatchers.IO) {
                    val rendered = render(part, "ringtone")
                    try {
                        RingtoneSetter.set(context, track, rendered, use)
                    } finally {
                        rendered.delete()
                    }
                }
                context.getString(R.string.ringtone_done, use.folder)
            } catch (e: CancellationException) {
                throw e
            } catch (e: Exception) {
                Log.w("AudioTab", "Couldn't set ${track.uri} as $use", e)
                context.getString(R.string.ringtone_failed)
            }
            progress = null
        }
    }

    private suspend fun render(edit: AudioEdit, folder: String): File =
        EditSaver.renderTagged(context, track, editor.source, edit, File(workDir, folder)) { progress = it }

    private fun replaceOriginal(rendered: File, writeFile: (Track, suspend () -> Unit, (Throwable?) -> Unit) -> Unit) {
        writeFile(track, { withContext(Dispatchers.IO) { EditSaver.replace(context, track, rendered) } }) { error ->
            progress = null
            rendered.delete()
            message = when (error) {
                null -> context.getString(R.string.editor_replaced)
                is WriteCancelled -> null
                else -> context.getString(R.string.editor_save_failed)
            }
        }
    }

    private suspend fun saveCopy(rendered: File) {
        val saved = withContext(Dispatchers.IO) { EditSaver.saveCopy(context, track, rendered) }
        rendered.delete()
        progress = null
        if (saved == null) {
            message = context.getString(R.string.editor_save_failed)
            return
        }
        message = context.getString(R.string.editor_saved_copy, saved.folder)
        // Made by hand, so never left out for its length.
        library.addByHand(listOf(saved.uri))
        library.refresh()
    }
}
