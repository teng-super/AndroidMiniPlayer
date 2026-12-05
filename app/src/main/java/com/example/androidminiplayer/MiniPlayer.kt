package com.example.androidminiplayer

import android.view.Surface
import android.os.Handler
import android.os.Looper
import java.nio.ByteBuffer

class MiniPlayer(private val listener: Listener , useGl: Boolean = true) {
    interface Listener {

        fun onPrepared(width: Int, height: Int)
        fun onCompleted()
        fun onError(code: Int, message: String)
    }

    private var handle: Long = nativeCreate(listener,useGl)

    private var audioTrack: AudioTrackController? = null

    private val mainHandler = Handler(Looper.getMainLooper())//将 Writer 线程产生的错误转交给主线程处理

    private var startAttempted = false//startAttempted 则用于防止当前单轮播放版本被重复启动。

    fun prepare(path: String): Boolean {
        checkControlThread()
        return handle != 0L && nativePrepare(handle, path)
    }

    fun start(): Boolean {

        checkControlThread()

        val h = handle

        if (h == 0L || startAttempted) {
            return false
        }

        startAttempted = true

        try {

            // 1. 查询 Native 音频采样率
            val sampleRate = audioSampleRate()

            // 2. 存在音频时，创建音频输出设备
            if (sampleRate > 0) {

                check(sampleRate == AudioTrackController.SAMPLE_RATE)

                audioTrack = AudioTrackController(

                    pull = { buffer, size ->
                        audioPull(buffer, size)
                    },

                    reportPlayed = { frames ->
                        audioSetPlayedFrames(frames)
                    },

                    reportFailure = { error ->

                        mainHandler.post {

                            if (handle == h && audioTrack != null) {
                                stop()
                                listener.onError(
                                    -10,
                                    error.message ?: "Audio output failed"
                                )
                            }
                        }
                    }
                )
            }

            // 3. 启动 Native 数据线程
            if (!nativeStart(h)) {
                stop()
                return false
            }

            // 4. 启动 Kotlin Writer
            audioTrack?.start()

            return true
        }

        catch (e: Exception) {
            stop()
            listener.onError(
                -11,
                e.message ?: "Player start failed"
            )

            return false
        }
    }
    fun pause() {
        checkControlThread()

        if (handle == 0L) return
        audioTrack?.pause()
        nativePause(handle)
    }

    fun resume() {
        checkControlThread()

        if (handle == 0L) return
        nativeResume(handle)
        audioTrack?.resume()
    }

    fun stop() {

        checkControlThread()

        if (handle == 0L) return

        // 先停止 Kotlin Writer 并释放音频设备
        audioTrack?.release()

        audioTrack = null

        // 再停止 Native 数据线程
        nativeStop(handle)
    }
    fun setSurface(surface: Surface?) {
        checkControlThread()
        if (handle != 0L) {
            nativeSetSurface(handle, surface)
        }
    }
    fun setGrayscale(on: Boolean) {
        checkControlThread()
        if (handle != 0L) {
            nativeSetGrayscale(handle, on)
        }
    }
    fun release() {

        checkControlThread()

        val h = handle

        if (h == 0L) return

        // 1. 确认 Writer 已经退出
        audioTrack?.release()

        audioTrack = null

        // 2. 停止 Native 线程、注销句柄并释放资源
        nativeRelease(h)

        // 3. 清除 Kotlin 持有的句柄
        handle = 0L
    }

    fun audioSampleRate(): Int {
        val h = handle
        return if (h != 0L) {
            nativeAudioSampleRate(h)
        } else {
            0
        }
    }

    fun audioPull(buffer: ByteBuffer, maxBytes: Int): Int {
        val h = handle
        return if (h != 0L) {
            nativeAudioPull(h, buffer, maxBytes)
        } else {
            -1
        }
    }

    fun audioSetPlayedFrames(frames: Long) {
        val h = handle
        if (h != 0L) {
            nativeAudioSetPlayedFrames(h, frames)
        }
    }

    private fun checkControlThread() {
        check(Looper.myLooper() == Looper.getMainLooper()) {
            "Player control must run on the main thread"
        }
    }

    private external fun nativeCreate(listener: Listener , useGl: Boolean): Long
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
    private external fun nativeSetGrayscale(
        handle: Long,
        on: Boolean
    )//灰度滤镜
    private external fun nativeRelease(handle: Long)

    private external fun nativeAudioSampleRate(
        handle: Long
    ): Int

    private external fun nativeAudioPull(
        handle: Long,
        buffer: ByteBuffer,
        maxBytes: Int
    ): Int

    private external fun nativeAudioSetPlayedFrames(
        handle: Long,
        frames: Long
    )

    companion object {
        init {
            System.loadLibrary("player")
        }
    }
}