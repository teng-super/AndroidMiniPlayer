package com.example.androidminiplayer

import android.view.Surface

class MiniPlayer(listener: Listener) {

    interface Listener {

        fun onPrepared(width: Int, height: Int)
        fun onCompleted()
        fun onError(code: Int, message: String)
    }

    private var handle: Long = nativeCreate(listener)

    fun prepare(path: String): Boolean {
        return handle != 0L && nativePrepare(handle, path)
    }
    fun start(): Boolean {
        return handle != 0L && nativeStart(handle)
    }
    fun pause() {
        if (handle != 0L) nativePause(handle)
    }
    fun resume() {
        if (handle != 0L) nativeResume(handle)
    }
    fun stop() {
        if (handle != 0L) nativeStop(handle)
    }
    fun setSurface(surface: Surface?) {
        if (handle != 0L) {
            nativeSetSurface(handle, surface)
        }
    }
    fun release() {
        if (handle != 0L) {
            nativeRelease(handle)
            handle = 0L
        }
    }

    private external fun nativeCreate(listener: Listener): Long
    private external fun nativePrepare(
        handle: Long,
        path: String
    ): Boolean

    private external fun nativeStart(handle: Long): Boolean
    private external fun nativePause(handle: Long)
    private external fun nativeResume(handle: Long)
    private external fun nativeStop(handle: Long)
    private external fun nativeSetSurface(
        handle: Long,
        surface: Surface?
    )
    private external fun nativeRelease(handle: Long)

    companion object {
        init {
            System.loadLibrary("player")
        }
    }
}