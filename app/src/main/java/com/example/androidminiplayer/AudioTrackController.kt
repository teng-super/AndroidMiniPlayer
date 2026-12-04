package com.example.androidminiplayer

import android.media.AudioAttributes
import android.media.AudioFormat
import android.media.AudioTrack

class AudioTrackController {

    companion object {

        const val SAMPLE_RATE = 48000

        const val CHANNELS = 2

        const val BYTES_PER_FRAME = 4
    }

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

        return track
    }
}