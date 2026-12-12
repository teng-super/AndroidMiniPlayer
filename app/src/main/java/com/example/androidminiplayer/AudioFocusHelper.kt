package com.example.androidminiplayer

import android.content.Context
import android.media.AudioAttributes
import android.media.AudioFocusRequest
import android.media.AudioManager
import android.os.Build
import android.os.Handler
import android.os.Looper

class AudioFocusHelper(
    context: Context,
    private val onFocusChange: (Int) -> Unit
) {
    private val audioManager =
        context.getSystemService(Context.AUDIO_SERVICE) as AudioManager

    private val mainHandler = Handler(Looper.getMainLooper())
    //绑定主线程的Handler

    private var focusRequest: AudioFocusRequest? = null
    //音频焦点请求对象

    private var focusListener: AudioManager.OnAudioFocusChangeListener? = null
    //系统监听接口

    private var generation = 0L//版本号

    @Suppress("DEPRECATION")//表示为了兼容老旧设备使用的旧版api，不需要因此报错

    fun requestFocus(): Boolean {
        abandonFocus()

        val id = generation

        val listener = AudioManager.OnAudioFocusChangeListener { change ->
            mainHandler.post {
                if (id == generation && focusListener != null) {//判断有没有东西再监听以及是否是一个版本的
                    onFocusChange(change)
                }
            }
        }

        val result = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
           // 当前版本是否大于8.0（判断使用新旧api）
            val request = AudioFocusRequest.Builder(AudioManager.AUDIOFOCUS_GAIN)
                //先创建一个 Builder，然后逐步设置对象的属性，最后调用 build() 生成完整对象。
                .setAudioAttributes(
                    AudioAttributes.Builder()
                        .setUsage(AudioAttributes.USAGE_MEDIA)
                        .setContentType(AudioAttributes.CONTENT_TYPE_MOVIE)
                        .build()
                )
                .setWillPauseWhenDucked(true)
                .setOnAudioFocusChangeListener(listener, mainHandler)
                //将刚才创建的监听器交给 Android 系统
                .build()

            focusRequest = request
            audioManager.requestAudioFocus(request)
            //向系统申请获取对应的Manager

        } else {

            audioManager.requestAudioFocus(
                listener,
                AudioManager.STREAM_MUSIC,
                AudioManager.AUDIOFOCUS_GAIN
            )
        }

        val granted = result == AudioManager.AUDIOFOCUS_REQUEST_GRANTED

        if (granted) {
            focusListener = listener
        } else {
            focusRequest = null
        }

        return granted
    }

    @Suppress("DEPRECATION")
    fun abandonFocus() {
        generation++

        val listener = focusListener
        val request = focusRequest

        focusListener = null
        focusRequest = null

        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            if (request != null) {
                audioManager.abandonAudioFocusRequest(request)
            }
        } else {
            if (listener != null) {
                audioManager.abandonAudioFocus(listener)
            }
        }
    }
}