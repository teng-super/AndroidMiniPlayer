package com.example.androidminiplayer

import android.os.Handler
import android.os.Looper
import android.view.Surface
import android.util.Log
import java.nio.ByteBuffer
import java.util.concurrent.Executors

class MiniPlayer(
    private val listener: Listener,
    useGl: Boolean = true
) {

    interface Listener {

        fun onPrepared(width: Int, height: Int)

        fun onCompleted()

        fun onError(code: Int, message: String)
    }

    companion object {

        init {
            System.loadLibrary("player")
        }
    }

    // ==========================================
    // 1. 控制线程与 UI 线程
    // ==========================================

    private val control =
        Executors.newSingleThreadExecutor { task ->
            Thread(task, "PlayerControl")
        }//单线程线程池（一个一个在里面排队）single单一的

    private val mainHandler =
        Handler(Looper.getMainLooper())
    //主线程，给 Handler 绑定了主线程的 Looper（消息循环器）。

    @Volatile
    private var closed = false

    // 以下状态由控制线程管理

    private var audioTrack: AudioTrackController? = null

    private var active = false

    private var startAttempted = false

    private var desiredPaused = false

    private var audioEpoch = 0L

    private var preparedSize: Pair<Int, Int>? = null

    private var nativeError: Pair<Int, String>? = null

    // ==========================================
    // 2. Native 回调适配
    // ==========================================

    private val nativeListener = object : Listener {

        override fun onPrepared(width: Int, height: Int) {

            preparedSize = Pair(width, height)
        }

        override fun onCompleted() {

            postUi {
                listener.onCompleted()
            }
        }

        override fun onError(code: Int, message: String) {

            nativeError = Pair(code, message)
        }
    }

    @Volatile
    private var handle: Long =
        nativeCreate(nativeListener, useGl)

    // ==========================================
    // 3. 线程辅助方法
    // ==========================================

    private fun checkUiThread() {

        check(Looper.myLooper() == Looper.getMainLooper()) {
            "UI 操作必须在主线程"
        }
    }

    private fun postUi(task: () -> Unit) {

        mainHandler.post {
            //post把一个任务打包成消息，追加到 Android UI 主线程的消息队列末尾去排队执行。

            if (!closed) {
                task()
            }
        }
    }

    private fun submit(task: () -> Unit) {//核心，吧具体任务投递给control

        checkUiThread()//1. 检查调用者是否在主线程

        if (closed) return

        control.execute {//// 2. 把任务投递到后台单线程池去排队
            //和post同理只不过是executor特有的

            if (!closed) {
                task()
            }
        }
    }

    // ==========================================
    // 4. AudioTrack 创建与销毁
    // ==========================================

    private fun createAudioTrack() {

        val h = handle

        val sampleRate = nativeAudioSampleRate(h)
        // 询问 C++：这个视频有声音吗？采样率是多少

        if (sampleRate == 0) {/// 如果等于 0，说明是纯视频（没音轨），直接退出
            return
        }

        check(sampleRate == AudioTrackController.SAMPLE_RATE)

        val epoch = ++audioEpoch//这个是表面代数号
        //之所以需要是方式旧的已经被销毁的声卡报错的干扰
        //假定这次创建是第 1 代 (epoch = 1)

        audioTrack = AudioTrackController(

            // 回调 1：Android 声卡需要数据时，通过 JNI 向 C++ 提取 PCM
            pull = { buffer, size ->
                nativeAudioPull(h, buffer, size)
            },

            // 回调 2：声卡播放了多少帧，告诉 C++ 用于音视频同步
            reportPlayed = { frames ->
                nativeAudioSetPlayedFrames(h, frames)
            },

            //// 回调 3：声卡如果报错了，如何处理？
            reportFailure = { error ->
                postUi {
                    submit {
                        // 拒绝旧 AudioTrack 的迟到回调
                        if (epoch == audioEpoch && active) {
                            fail(
                                -10,
                                error.message
                                    ?: "Audio output failed"
                            )
                        }
                    }
                }
            }
        )
    }

    private fun closeAudioTrack() {

        // 使旧 Writer 的错误回调失效
        audioEpoch++

        audioTrack?.release()

        audioTrack = null
    }

    // ==========================================
    // 5. 统一错误处理
    // ==========================================

    private fun fail(code: Int, message: String) {

        active = false

        closeAudioTrack()

        if (handle != 0L) {
            nativeStop(handle)
        }

        val error = nativeError ?: Pair(code, message)

        nativeError = null

        postUi {
            listener.onError(error.first, error.second)
        }
    }

    // ==========================================
    // 6. 准备并开始播放
    // ==========================================

    fun prepareAndStart(path: String) {
        submit { // 👈 扔进后台 control 线程池排队跑

            if (startAttempted) return@submit // 防止用户连续快速连点“播放”导致重复启动
            startAttempted = true

            try {
                // 1. 调用 JNI 告诉 C++：解析视频文件头，查找解封装器与解码器
                if (!nativePrepare(handle, path)) {
                    fail(-1, "prepare failed")
                    return@submit
                   // 只结束并跳出 submit 的那个大括号 Lambda 代码块，而不影响外部函数
                }

                // 2. 如果视频有音轨，创建 Kotlin 层的声音输出设备 AudioTrack
                createAudioTrack()

                // 3. 启动 C++ 的 3 个后台工作线程（Demuxer、VideoDecoder、AudioDecoder）
                if (!nativeStart(handle, desiredPaused)) {
                    fail(-2, "start failed")
                    return@submit
                }

                // 4. 启动 Kotlin 层的音频写入线程 AudioTrackWriter
                audioTrack?.start(desiredPaused)

                active = true // 标记播放器现在处于激活状态！

                // 5. 切回 UI 主线程，通知界面：视频尺寸拿到了（比如 1920x1080），可以更新布局了！
                val size = checkNotNull(preparedSize)
                postUi {
                    listener.onPrepared(size.first, size.second)
                }

            } catch (e: Exception) {
                fail(-11, e.message ?: "prepare/start failed")
            }
        }
    }

    // ==========================================
    // 7. 暂停与恢复
    // ==========================================

    fun pause() {

        submit {

            desiredPaused = true

            if (active) {

                audioTrack?.pause()

                nativePause(handle)
            }
        }
    }

    fun resume() {
        submit {
            desiredPaused = false

            if (active) {
                nativeResume(handle)
                audioTrack?.resume()
            }
        }
    }

    // ==========================================
    // 播放位置查询
    // ==========================================

    fun durationSeconds(): Double {
        checkUiThread()
        if (closed || handle == 0L) return 0.0

        val value = nativeDuration(handle)
        return value.takeIf { it.isFinite() && it > 0.0 } ?: 0.0
    }

    fun currentPositionSeconds(): Double {
        checkUiThread()
        if (closed || handle == 0L) return 0.0

        val value = nativeCurrentPosition(handle)
        return value.takeIf { it.isFinite() && it >= 0.0 } ?: 0.0
    }

    // ==========================================
    // 8. Seek
    // ==========================================

    fun seek(seconds: Double, onResult: (Boolean) -> Unit = {}) {
        submit {
            // 校验 1：如果未激活，或目标时间非法（小于0，非数字，超过总时长），直接回调 false 退出
            if (!active || !seconds.isFinite() || seconds < 0.0) {
                postUi { onResult(false) }
                return@submit
            }

            val duration = nativeDuration(handle)
            if (duration > 0.0 && seconds > duration) {
                postUi { onResult(false) }
                return@submit
            }

            try {
                // 1. 销毁旧时间点的 AudioTrack
                closeAudioTrack()

                // 2. 创建新时间点的 AudioTrack（代数纪元 audioEpoch 自增）
                createAudioTrack()

                // 3. 调用 C++ 执行 Native 停流、 Seek Barrier 物理跳转、清空解码器缓存
                if (!nativeSeek(handle, seconds)) {
                    fail(-20, "seek failed")
                    postUi { onResult(false) }
                    return@submit
                }

                // 4. 按照用户 Seek 前的意图 (desiredPaused) 启动新的声音设备
                audioTrack?.start(desiredPaused)

                // 5. 切回 UI 主线程，通知调用者：Seek 成功！
                postUi { onResult(true) }

            } catch (e: Exception) {
                fail(-25, e.message ?: "seek exception")
                postUi { onResult(false) }
            }
        }
    }

    // ==========================================
    // 9. 停止播放
    // ==========================================

    fun stop() {
        submit {
            active = false
            desiredPaused = false

            closeAudioTrack()

            if (handle != 0L) {
                nativeStop(handle)
            }
        }
    }

    // ==========================================
    // 10. Surface 与滤镜
    // ==========================================

    fun setSurface(surface: Surface?) {
        checkUiThread() // 强制检查在主线程！
        // ⚠️ 极其重要：这里没有用 submit 异步投递！必须要同步提交
        if (!closed && handle != 0L) {
            nativeSetSurface(handle, surface) // 同步直接调用 JNI 解绑/绑定窗口
        }
    }

    fun setGrayscale(on: Boolean) {
        submit {

            if (handle != 0L) {
                nativeSetGrayscale(handle, on)
            }
        }
    }

    // ==========================================
    // 11. 释放播放器
    // ==========================================

    fun release() {
        checkUiThread()
        if (closed) return
        closed = true // 1. 标记销毁，后续所有的 submit 都会直接忽略

        val h = handle

        // 2. 在 UI 主线程同步解除窗口绑定，防止跨线程野指针崩溃
        if (h != 0L) {
            nativeSetSurface(h, null)
        }

        // 3. 向控制线程提交最后一个收尾任务
        control.execute {
            active = false
            closeAudioTrack() // 销毁音频设备

            if (h != 0L) {
                nativeRelease(h) // 调用 JNI 彻底释放 C++ PlayerCore 堆内存
                handle = 0L
            }
        }

        // 4. 关闭线程池，不再接收新任务，已提交的收尾任务跑完后线程自动销毁
        control.shutdown()
    }

    // ==========================================
    // 12. JNI 方法
    // ==========================================

    private external fun nativeCreate(
        listener: Listener,
        useGl: Boolean
    ): Long

    private external fun nativePrepare(
        handle: Long,
        path: String
    ): Boolean

    private external fun nativeStart(
        handle: Long,
        startPaused: Boolean
    ): Boolean

    private external fun nativePause(handle: Long)

    private external fun nativeResume(handle: Long)

    private external fun nativeStop(handle: Long)

    private external fun nativeSeek(
        handle: Long,
        seconds: Double
    ): Boolean

    private external fun nativeDuration(
        handle: Long
    ): Double

    private external fun nativeSetSurface(
        handle: Long,
        surface: Surface?
    )

    private external fun nativeSetGrayscale(
        handle: Long,
        on: Boolean
    )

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

    private external fun nativeCurrentPosition(
        handle: Long
    ): Double
}