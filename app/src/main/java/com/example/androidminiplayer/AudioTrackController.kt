package com.example.androidminiplayer

import android.media.AudioAttributes
import android.media.AudioFormat
import android.media.AudioTrack
import java.nio.ByteBuffer

class AudioTrackController (
    private val pull: (ByteBuffer, Int) -> Int,
    private val reportPlayed: (Long) -> Unit,
    private val reportFailure: (Throwable) -> Unit
){

    companion object {

        const val SAMPLE_RATE = 48000

        const val CHANNELS = 2

        const val BYTES_PER_FRAME = 4
    }
    private val bufferBytes = 4096

    private val buffer =
        ByteBuffer.allocateDirect(bufferBytes)

    private val track = createTrack()

    @Volatile
    private var running = false

    private var writerThread: Thread? = null

    // 播放头回绕处理
    private var lastHead = 0L

    private var headHigh = 0L

    private val gate = java.lang.Object()

    private var paused = false

    private var started = false

    private var released = false

    private fun createTrack(): AudioTrack {

        // 1. 获取设备要求的最小缓冲区大小

        val minBytes = AudioTrack.getMinBufferSize(
            SAMPLE_RATE,
            AudioFormat.CHANNEL_OUT_STEREO,
            AudioFormat.ENCODING_PCM_16BIT//	每个样本使用 16 位整数
        )

        check(minBytes > 0) {
            "getMinBufferSize failed: $minBytes"
        }

        // 2. 设置实际缓冲区大小

        val bufferBytes =
            ((minBytes * 2 + 3) / 4) * 4

        // 3. 描述音频用途

        val attributes = AudioAttributes.Builder()//描述音频是干什么的
            .setUsage(AudioAttributes.USAGE_MEDIA)
            .setContentType(
                AudioAttributes.CONTENT_TYPE_MOVIE
            )
            .build()

        // 4. 描述 PCM 格式

        val format = AudioFormat.Builder()
            .setSampleRate(SAMPLE_RATE)
            .setChannelMask(
                AudioFormat.CHANNEL_OUT_STEREO
            )
            .setEncoding(
                AudioFormat.ENCODING_PCM_16BIT
            )
            .build()

        // 5. 创建 AudioTrack

        val track = AudioTrack.Builder()
            .setAudioAttributes(attributes)
            .setAudioFormat(format)
            .setBufferSizeInBytes(bufferBytes)
            .setTransferMode(AudioTrack.MODE_STREAM)//流式传输
            .build()

        // 6. 检查初始化状态

        if (track.state != AudioTrack.STATE_INITIALIZED) {

            track.release()

            error("AudioTrack initialization failed")
        }

        return track // AudioTrack 是 Android SDK (android.media) 提供的音频输出 API
        // 作用是将 PCM 原始音频数据推送到系统声卡进行硬件播放
        //提供 playbackHeadPosition 查询，用于报告已播放的采样帧数，方便后续实现音画同步（AV Sync）。
    }

    private fun readPlayedFrames(): Long {

        val head =
            track.playbackHeadPosition.toLong() and 0xFFFFFFFFL

        if (head < lastHead) {
            headHigh += (1L shl 32)
        }

        lastHead = head

        return headHigh + head
    }


    private fun writerLoop() {

        // 初始没有等待写入的数据
        buffer.clear()
        buffer.limit(0)

        while (running) {

            synchronized(gate) {

                // 暂停期间进入等待
                while (running && paused) {
                    gate.wait()
                }

                // 收到停止请求
                if (!running) {
                    return
                }
            }
                // 1. 上一批数据全部写完后，才能拉取新数据
                if (!buffer.hasRemaining()) {

                    buffer.clear()

                    val n = pull(buffer, bufferBytes)

                    check(
                        n >= 0 &&
                                n <= bufferBytes &&
                                n % BYTES_PER_FRAME == 0
                    ) {
                        "Invalid PCM pull result: $n"
                    }

                    buffer.position(0)
                    buffer.limit(n)
                }

            // 3. 写入设备之前再次检查状态
            synchronized(gate) {

                if (!running) {
                    return
                }

                if (!paused) {

                    var written = 0

                    if (buffer.hasRemaining()) {

                        written = track.write(
                            buffer,
                            buffer.remaining(),
                            AudioTrack.WRITE_NON_BLOCKING
                        )

                        check(written >= 0) {
                            "AudioTrack write failed: $written"
                        }
                    }

                    // 上报播放头进度
                    reportPlayed(readPlayedFrames())

                    // 暂时没有进展
                    if (written == 0) {
                        gate.wait(5L)
                    //gate.wait(5L) 会在等待期间释放 gate 的锁，最长等待约5ms，随后重新竞争锁并返回
                    }
                }
            }
        }
    }

    fun start(startPaused: Boolean = false) {
        synchronized(gate) {
            check(!released)
            check(!started)

            if (!startPaused) track.play()
            running = true
            paused = startPaused

            // 1. 创建 Writer，处理运行期间的异常
            val worker = Thread({
                try {
                    writerLoop()
                }
                catch (e: Exception) {
                    synchronized(gate) {
                        running = false
                        gate.notifyAll()
                    }
                    reportFailure(e) // 将错误交给控制层处理
                }
            }, "AudioTrackWriter")

            writerThread = worker

            // 2. 启动 Writer，处理线程创建失败
            try {
                worker.start()
                started = true
            }
            catch (e: Exception) {
                running = false
                writerThread = null
                if (!startPaused) track.pause()
                throw e
            }
        }
    }
        fun pause() {

        synchronized(gate) {

            if (!running || paused) {
                return
            }

            track.pause()

            paused = true

            // 暂停时最后一次同步设备播放头
            reportPlayed(readPlayedFrames())
        }
    }

        fun resume() {
            synchronized(gate) {

                if (!running || !paused) {
                    return
                }

                track.play()

                paused = false

                gate.notifyAll()
            }
        }

        fun quiesce() {

            val worker = synchronized(gate) {
                writerThread
            }

            check(worker !== Thread.currentThread())

            try {

                synchronized(gate) {

                    running = false

                    gate.notifyAll()

                    if (started) {
                        track.pause()
                    }
                }

            } finally {

                // 必须在锁外等待线程退出
                worker?.join()
            }

            writerThread = null
        }

        fun release() {

            if (released) {
                return
            }

            quiesce()

            track.flush()

            track.release()

            released = true
        }

}