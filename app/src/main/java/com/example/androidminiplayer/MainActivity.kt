package com.example.androidminiplayer

import android.content.Context
import android.os.Bundle
import android.util.Log
import android.widget.Button
import android.widget.TextView

import androidx.appcompat.app.AppCompatActivity

import java.io.File
import java.io.IOException

import android.content.Intent

class MainActivity : AppCompatActivity(), MiniPlayer.Listener {

    companion object {
        const val TAG = "MiniPlayer"
    }

    private lateinit var renderView: RenderView
    private lateinit var statusText: TextView
    private lateinit var playButton: Button

    private var player: MiniPlayer? = null

    private var prepared = false

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)

        // ① 创建 XML 中声明的界面
        setContentView(R.layout.activity_main)

        // ② 找到界面控件
        renderView = findViewById(R.id.renderView)
        statusText = findViewById(R.id.statusText)
        playButton = findViewById(R.id.playButton)

        findViewById<Button>(
            R.id.playgroundButton
        ).setOnClickListener {

            startActivity(
                Intent(//Intent 是 Android 中用于描述一个操作意图的对象。
                    this,
                    GlPlaygroundActivity::class.java
                )
            )
        }

        // ③ 创建 Kotlin 播放器壳
        val p = MiniPlayer(this)

        player = p

        // ④ 让 RenderView 知道应该控制哪个播放器
        renderView.player = p

        // Surface 如果已经创建，主动补一次绑定
        if (renderView.holder.surface.isValid) {
            p.setSurface(renderView.holder.surface)
        }

        // ⑤ 用户点击播放
        playButton.setOnClickListener {

            val pl = player ?: return@setOnClickListener

            if (prepared) {
                statusText.text = "当前播放器已经准备完成"
                return@setOnClickListener
            }

            if (!renderView.holder.surface.isValid) {
                statusText.text = "视频窗口尚未准备好"
                return@setOnClickListener
            }

            val path = try {
                ensureTestVideo(this)
            } catch (e: IOException) {
                Log.e(TAG, "复制测试视频失败", e)
                statusText.text = "无法读取 sample.mp4"
                return@setOnClickListener
            }

            statusText.text = "preparing..."

            playButton.isEnabled = false

            if (!pl.prepare(path)) {
                statusText.text = "prepare failed"
                playButton.isEnabled = true
            }
        }
    }

    // FFmpeg 初始化完成后的回调
    override fun onPrepared(width: Int, height: Int) {

        runOnUiThread {

            prepared = true

            statusText.text = "prepared ${width}x$height"

            // 准备完成后启动三条工作线程
            if (player?.start() != true) {
                statusText.text = "start failed"
            }
        }
    }

    // 视频播放结束
    override fun onCompleted() {

        runOnUiThread {
            statusText.text = "completed"
        }
    }

    // 播放错误
    override fun onError(code: Int, message: String) {

        Log.e(TAG, "onError code=$code message=$message")

        runOnUiThread {
            statusText.text = "error $code: $message"
        }
    }

    override fun onStart() {
        super.onStart()

        player?.resume()
    }

    override fun onStop() {

        player?.pause()

        super.onStop()
    }

    override fun onDestroy() {
        // RenderView 不再向播放器转发 Surface 事件
        renderView.player = null

        // 主动解绑 native 窗口
        player?.setSurface(null)

        // 停止线程并销毁 C++ PlayerCore
        player?.release()
        player = null
        super.onDestroy()
    }
}

// 复制 assets 中的 sample.mp4 到应用私有目录
private fun ensureTestVideo(context: Context): String {

    val out = File(context.filesDir, "sample.mp4")

    if (!out.exists() || out.length() == 0L) {

        context.assets.open("sample.mp4").use { input ->

            out.outputStream().use { output ->

                input.copyTo(output)
            }
        }
    }

    return out.absolutePath
}