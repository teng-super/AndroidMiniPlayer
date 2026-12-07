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
import android.widget.Switch
import android.widget.ToggleButton
import android.view.View
import android.widget.ImageView

class MainActivity : AppCompatActivity(), MiniPlayer.Listener {

    companion object {
        const val TAG = "MiniPlayer"
    }

    private lateinit var renderView: RenderView
    private lateinit var statusText: TextView
    private lateinit var playButton: Button
    private lateinit var glSwitch: Switch
    private lateinit var grayToggle: ToggleButton
    private lateinit var pauseOverlay: ImageView // 👈 新增：绑定暂停遮罩图标

    private var player: MiniPlayer? = null

    private var prepared = false
    private var userPaused = false

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)

        // ① 创建 XML 中声明的界面
        setContentView(R.layout.activity_main)

        // ② 找到界面控件
        renderView = findViewById(R.id.renderView)
        statusText = findViewById(R.id.statusText)
        playButton = findViewById(R.id.playButton)
        glSwitch = findViewById(R.id.glSwitch)
        grayToggle = findViewById(R.id.grayToggle)
        pauseOverlay = findViewById(R.id.pauseOverlay)
        glSwitch.isChecked = true//默认选择GPU后端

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

        renderView.setOnClickListener {

            val p = player ?: return@setOnClickListener

            if (!prepared) {
                return@setOnClickListener
            }

            if (userPaused) {
                p.resume()

                userPaused = false
                statusText.text = "playing"

                // 恢复播放：隐藏暂停图标
                pauseOverlay.visibility = View.GONE

            } else {
                p.pause()

                userPaused = true
                statusText.text = "paused"

                //暂停播放：显示暂停图标
                pauseOverlay.visibility = View.VISIBLE
            }
        }

        // ⑤ 用户点击播放
        playButton.setOnClickListener {

            // 1. 防止重复创建播放器
            if (player != null) {
                return@setOnClickListener
            }

            // 2. 检查 Surface 是否准备完成
            if (!renderView.holder.surface.isValid) {

                statusText.text = "视频窗口尚未准备好"

                return@setOnClickListener
            }

            // 3. 准备测试视频
            val path = try {

                ensureTestVideo(this)

            } catch (e: IOException) {

                Log.e(TAG, "复制测试视频失败", e)

                statusText.text = "无法读取 sample.mp4"

                return@setOnClickListener
            }

            // 4. 获取用户选择的渲染后端
            val useGl = glSwitch.isChecked

            // 5. 创建播放器
            val p = MiniPlayer(this, useGl)

            player = p

            // 6. 让 RenderView 管理 Surface 事件
            renderView.player = p

            // 7. 绑定当前已经存在的 Surface
            p.setSurface(renderView.holder.surface)

            // 8. 同步当前灰度滤镜状态
            p.setGrayscale(grayToggle.isChecked)

            // 9. 禁止播放过程中切换后端
            glSwitch.isEnabled = false

            grayToggle.isEnabled = useGl

            playButton.isEnabled = false

            val backend = if (useGl) "GPU" else "CPU"

            statusText.text = "$backend preparing..."

            // 10. 准备解封装器与解码器
            if (!p.prepare(path)) {

                statusText.text = "prepare failed"

                renderView.player = null

                p.release()

                player = null

                prepared = false

                glSwitch.isEnabled = true

                grayToggle.isEnabled = true

                playButton.isEnabled = true
            }
        }

        grayToggle.setOnCheckedChangeListener { _, on ->
            player?.setGrayscale(on)
        }

    }

    // FFmpeg 初始化完成后的回调
    override fun onPrepared(width: Int, height: Int) {

        runOnUiThread {

            statusText.text = "prepared ${width}x$height"

                if (player?.start() == true) {
                    prepared = true
                    userPaused = false
                }
                else {
                prepared = false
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

        if (prepared && !userPaused) {
            player?.resume()//防止暂停时切了后台结果切回来又自动播放
        }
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