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
import android.widget.SeekBar
import android.os.Handler
import android.os.Looper
import java.util.Locale
import android.media.AudioManager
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
    private lateinit var seekBar: SeekBar
    private lateinit var currentTimeText: TextView
    private lateinit var durationText: TextView
    private var player: MiniPlayer? = null

    private var prepared = false
    private var userPaused = false
    private var userSeeking = false
    private var seekInFlight = false

    private var durationSeconds = 0.0
    private var foreground = false
    private var pausedByAudioFocus = false
    private var resumeAfterFocusGain = false
    private var resumeAfterLifecycle = false//离开前Activity是否在正常播放
    private lateinit var audioFocusHelper: AudioFocusHelper//保存我们刚刚创建的焦点管理对象。

    // 绑定主线程的 Handler，用于调度进度条的定时循环更新任务
    private val progressHandler = Handler(Looper.getMainLooper())

    // 进度条定时循环更新任务（使用匿名 Runnable 对象）
    private val progressUpdater = object : Runnable {
        override fun run() {
            // 1. 安全检查：如果视频未准备就绪，或者 App 当前退到了后台，终止本次刷新
            if (!prepared || !foreground) return

            // 2. 执行进度刷新：获取 C++ 底层最新播放秒数，更新 SeekBar 与时间文本
            refreshProgress()

            // 3. 【自驱动循环核心】：预约 250 毫秒（0.25 秒）后再次让 Handler 调用自己
            progressHandler.postDelayed(this, 250L)
        }
    }

    // 将秒数格式化为人类易读的时间字符串（如 01:25 或 01:15:30）
    private fun formatTime(seconds: Double): String {
        val total = seconds.toLong().coerceAtLeast(0L)
        val h = total / 3600
        val m = (total % 3600) / 60
        val s = total % 60

        return if (h > 0)
            String.format(Locale.ROOT, "%d:%02d:%02d", h, m, s)
        else
            String.format(Locale.ROOT, "%02d:%02d", m, s)
    }

    // 刷新进度条与当前时间文本
    private fun refreshProgress() {
        val p = player ?: return
        if (durationSeconds <= 0.0 || userSeeking || seekInFlight) return

        // 从底层获取当前实际播放秒数，并约束在合法区间 [0, duration] 内
        val position = p.currentPositionSeconds()
            .coerceIn(0.0, durationSeconds)

        // 归一化计算并更新 SeekBar 进度（0 ~ 1000）
        seekBar.progress = (position * 1000.0).toInt()
            .coerceIn(0, seekBar.max)

        // 格式化并更新左侧当前时间文本（如 "00:15"）
        currentTimeText.text = formatTime(position)
    }

    // 启动进度条定时刷新任务
    private fun startProgressUpdates() {
        // 先移除旧任务，防止重复启动多个 Handler 队列
        progressHandler.removeCallbacks(progressUpdater)
        if (prepared && foreground) {
            // 将刷新任务投递给 Handler 开始第一轮运行
            progressHandler.post(progressUpdater)//让主线程开始调用updater里面的那个接口函数
        }
    }

    // 停止进度条定时刷新任务
    private fun stopProgressUpdates() {
        // 移除 Handler 队列中的刷新任务，停止轮询，节省 CPU 资源
        progressHandler.removeCallbacks(progressUpdater)
    }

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
        seekBar = findViewById(R.id.seekBar)
        currentTimeText = findViewById(R.id.currentTimeText)
        durationText = findViewById(R.id.durationText)

        audioFocusHelper = AudioFocusHelper(
            this,
            ::handleAudioFocusChange
        )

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
            if (!prepared)  return@setOnClickListener

            val shouldResume = userPaused || pausedByAudioFocus || resumeAfterLifecycle

            if (shouldResume) {
                if (!audioFocusHelper.requestFocus()) {
                    statusText.text = "无法获取音频焦点"
                    return@setOnClickListener
                }

                p.resume()

                userPaused = false
                statusText.text = "playing"
                pausedByAudioFocus = false
                resumeAfterFocusGain = false
                resumeAfterLifecycle = false


                // 恢复播放：隐藏暂停图标
                pauseOverlay.visibility = View.GONE

            } else {
                p.pause()

                userPaused = true
                statusText.text = "paused"
                pausedByAudioFocus = false
                resumeAfterFocusGain = false
                resumeAfterLifecycle = false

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

            //申请音频焦点
            if (!audioFocusHelper.requestFocus()) {
                statusText.text = "无法获取音频焦点"
                return@setOnClickListener
            }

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
            p.prepareAndStart(path)

            }

        grayToggle.setOnCheckedChangeListener { _, on ->
            player?.setGrayscale(on)
        }

        seekBar.setOnSeekBarChangeListener(object : SeekBar.OnSeekBarChangeListener {

            // 用户开始拖动
            override fun onStartTrackingTouch(bar: SeekBar) {
                userSeeking = true
            }

            // 进度条发生变化
            override fun onProgressChanged(bar: SeekBar, progress: Int, fromUser: Boolean) {
                if (fromUser && userSeeking) {
                    currentTimeText.text = formatTime(progress / 1000.0)
                }
            }

            // 用户松开手指
            override fun onStopTrackingTouch(bar: SeekBar) {
                userSeeking = false
                val p = player ?: return
                if (!prepared || !foreground || seekInFlight) return

                val target = bar.progress / 1000.0
                seekInFlight = true
                seekBar.isEnabled = false

                p.seek(target) { success ->
                    if (player !== p) return@seek
                    seekInFlight = false
                    seekBar.isEnabled = prepared && durationSeconds > 0.0
                    if (!success) Log.e(TAG, "Seek failed")
                    refreshProgress()
                }
            }
        })

    }

    private fun handleAudioFocusChange(change: Int) {
        when (change) {

            AudioManager.AUDIOFOCUS_LOSS -> {
                if (!prepared || !foreground || userPaused) return

                pausedByAudioFocus = true
                resumeAfterFocusGain = false

                player?.pause()
            }

            AudioManager.AUDIOFOCUS_LOSS_TRANSIENT,
            AudioManager.AUDIOFOCUS_LOSS_TRANSIENT_CAN_DUCK -> {
                if (!prepared || !foreground || userPaused) return

                pausedByAudioFocus = true
                resumeAfterFocusGain = true

                player?.pause()
            }

            AudioManager.AUDIOFOCUS_GAIN -> {
                if (!pausedByAudioFocus || !resumeAfterFocusGain ||
                    !prepared || !foreground || userPaused) return

                pausedByAudioFocus = false
                resumeAfterFocusGain = false

                player?.resume()
            }
        }
    }

    // FFmpeg 初始化完成后的回调
    override fun onPrepared(width: Int, height: Int) {
        prepared = true
        userPaused = false

        // 初始化进度条
        durationSeconds = player?.durationSeconds() ?: 0.0
        seekBar.max = (durationSeconds * 1000.0).toInt().coerceAtLeast(1)
        seekBar.progress = 0
        seekBar.isEnabled = durationSeconds > 0.0
        currentTimeText.text = formatTime(0.0)
        durationText.text = formatTime(durationSeconds)

        // 原有逻辑
        pauseOverlay.visibility = View.GONE
        statusText.text = "prepared ${width}x$height"

        startProgressUpdates()
    }

    // 视频播放结束
    override fun onCompleted() {
        stopProgressUpdates()
        userSeeking = false
        seekInFlight = false
        seekBar.isEnabled = false
        prepared = false
        pausedByAudioFocus = false
        resumeAfterFocusGain = false
        resumeAfterLifecycle = false
        statusText.text = "completed"
    }

    // 播放错误
    override fun onError(code: Int, message: String) {
        stopProgressUpdates()

        Log.e(TAG, "onError code=$code message=$message")

        prepared = false

        renderView.player = null

        player?.release()

        player = null

        pauseOverlay.visibility = View.GONE

        glSwitch.isEnabled = true

        grayToggle.isEnabled = true

        playButton.isEnabled = true

        userPaused = false

        userSeeking = false
        seekInFlight = false
        seekBar.isEnabled = false

        pausedByAudioFocus = false
        resumeAfterFocusGain = false
        resumeAfterLifecycle = false

        statusText.text = "error $code: $message"
    }

    // App 切回前台时触发的生命周期函数（如从后台切回 App、解锁屏幕等）
    override fun onStart() {
        super.onStart()
        foreground = true // 1. 标记当前 App 已回到前台活跃状态

        // 2. 判断切回前台后是否需要自动恢复播放：
        // 只有当【离开前视频正在正常播放 (resumeAfterLifecycle == true)】且【视频已准备就绪 (prepared == true)】才自动恢复
        if (resumeAfterLifecycle && prepared) {
            // 重新向 Android 系统申请音频焦点
            if (audioFocusHelper.requestFocus()) {
                player?.resume() // 成功拿到焦点后，恢复底层音视频解码与渲染
                resumeAfterLifecycle = false // 重置标志位（消费掉恢复意图），防止重复恢复

                statusText.text = "playing"
                pauseOverlay.visibility = View.GONE // 恢复播放，隐藏中间的暂停图标
            }
        }

        // 3. 重新开启进度条与时间的 250ms 定时轮询更新
        startProgressUpdates()
    }

    // App 退到后台时触发的生命周期函数（如按 Home 键、切换到其他 App、锁屏等）
    override fun onStop() {
        // 1. 【核心计算】：在真正离开前，提前记录“切回前台后要不要自动恢复播放”
        // 逻辑：只有当【视频已准备就绪】且【用户自己没点暂停(!userPaused)】且【不是因为音频焦点打断(!pausedByAudioFocus)】时，切回前台才自动恢复
        resumeAfterLifecycle = prepared && !userPaused && !pausedByAudioFocus

        foreground = false // 2. 标记当前 App 已离开前台
        stopProgressUpdates() // 3. 停止进度条定时轮询，节省手机 CPU 算力与电量

        player?.pause() // 4. 暂停底层 Native 音视频解码与播放
        audioFocusHelper.abandonFocus() // 5. 主动向 Android 系统归还/释放音频焦点

        super.onStop()
    }

    override fun onDestroy() {
        foreground = false
        stopProgressUpdates()

        audioFocusHelper.abandonFocus()

        renderView.player = null
        player?.release()
        player = null

        super.onDestroy()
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
}