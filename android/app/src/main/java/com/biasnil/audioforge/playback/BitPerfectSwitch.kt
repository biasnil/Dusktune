package com.biasnil.audioforge.playback

import android.content.Context
import androidx.annotation.OptIn
import androidx.media3.common.Format
import androidx.media3.common.util.UnstableApi
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow

@OptIn(UnstableApi::class)
internal class BitPerfectSwitch(context: Context, onDevicesChanged: () -> Unit) {
    private val output = BitPerfectOutput(context, onDevicesChanged)
    private val _state = MutableStateFlow<BitPerfectState>(BitPerfectState.Off)
    val state: StateFlow<BitPerfectState> = _state.asStateFlow()
    val isActive: Boolean get() = _state.value is BitPerfectState.Active
    /** The sample rate / channels last decided for. */
    private var decidedFormat: Pair<Int, Int>? = null

    fun isUndecidedFor(format: Format?): Boolean =
        format != null && format.sampleRate to format.channelCount != decidedFormat

    /**
     * Asks for bit-perfect output if it's [wanted], a USB DAC offers it for
     * the song's [format], and nothing would change the sound anyway
     * ([normalSpeedAndKey]).
     */
    fun update(wanted: Boolean, format: Format?, normalSpeedAndKey: Boolean) {
        decidedFormat = format?.let { it.sampleRate to it.channelCount }
        val state = when {
            !wanted -> BitPerfectState.Off
            !output.hasDevice() -> BitPerfectState.NoDevice
            !normalSpeedAndKey -> BitPerfectState.Blocked
            format == null || format.sampleRate <= 0 -> _state.value // not playing yet: keep it as it is
            output.request(format.sampleRate, format.channelCount) -> BitPerfectState.Active(format.sampleRate, format.channelCount)
            else -> BitPerfectState.Unsupported(format.sampleRate, format.channelCount)
        }
        if (state !is BitPerfectState.Active) output.release()
        _state.value = state
    }
}
