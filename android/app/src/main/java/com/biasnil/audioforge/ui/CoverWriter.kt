package com.biasnil.audioforge.ui

import android.content.Context
import com.biasnil.audioforge.R
import com.biasnil.audioforge.data.Track
import com.biasnil.audioforge.tags.TagEditor
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.launch

/** What [rememberTrackFileWriter] returns: write(track, action, onResult). */
internal typealias WriteTrackFile = (Track, suspend () -> Unit, (Throwable?) -> Unit) -> Unit

internal class CoverWriter(
    private val tagEditor: TagEditor,
    private val context: Context,
    private val scope: CoroutineScope,
    private val writeFile: WriteTrackFile,
    private val showMessage: (String) -> Unit,
) {
    fun change(track: Track, onError: (String) -> Unit, prepareImage: suspend () -> TagEditor.CoverImage) {
        scope.launch {
            val image = try {
                prepareImage()
            } catch (e: Exception) {
                showMessage(context.getString(R.string.cover_error_image))
                return@launch
            }
            writeFile(track, { tagEditor.writeCover(track, image) }) { error ->
                when (error) {
                    null -> showMessage(context.getString(R.string.cover_changed))
                    WriteCancelled -> Unit
                    else -> onError(errorMessage(context, error))
                }
            }
        }
    }
}
