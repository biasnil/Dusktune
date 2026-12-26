package com.biasnil.audioforge.sync

/** Why a connection failed, for a debug build's log; silent in the released app. Never a code, key or proof. */
internal object SyncLog {
    @Volatile var out: ((text: String, cause: Throwable?) -> Unit)? = null

    fun log(text: String, cause: Throwable? = null) {
        out?.invoke(text, cause)
    }
}
