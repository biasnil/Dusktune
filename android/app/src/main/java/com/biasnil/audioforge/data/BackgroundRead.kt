package com.biasnil.audioforge.data

import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.asExecutor
import java.util.concurrent.ExecutionException
import java.util.concurrent.FutureTask

/**
 * A store's file, read on an IO thread from the moment this is made, so
 * the main thread doesn't read and parse it before the first frame. [get]
 * waits for the result. Stores make their flow from it lazily: whoever
 * needs the data first waits for what's left of the read, and nothing can
 * be saved over the file before it has been read.
 */
class BackgroundRead<T>(read: () -> T) {
    private val task = FutureTask(read)

    init {
        Dispatchers.IO.asExecutor().execute(task)
    }

    fun get(): T {
        task.run() // reads here if no thread has got to it yet; else does nothing
        return try {
            task.get()
        } catch (e: ExecutionException) {
            throw e.cause ?: e
        }
    }
}
