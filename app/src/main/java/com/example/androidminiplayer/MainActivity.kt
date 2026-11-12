package com.example.androidminiplayer

import android.os.Bundle
import androidx.activity.enableEdgeToEdge
import androidx.appcompat.app.AppCompatActivity
import androidx.core.view.ViewCompat
import androidx.core.view.WindowInsetsCompat
import android.content.Context
import java.io.File

class MainActivity : AppCompatActivity() {
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        enableEdgeToEdge()
        setContentView(R.layout.activity_main)

        val version = nativeFFmpegBanner()

        val textView = findViewById<android.widget.TextView>(
            R.id.ffmpegInfo
        )
        textView.text = version

        val videoPath = ensureTestVideo(this)
        android.util.Log.i(
            "A2-Video",
            "视频路径：$videoPath，文件大小：${File(videoPath).length()} bytes"
        )

        ViewCompat.setOnApplyWindowInsetsListener(findViewById(R.id.main)) { v, insets ->
            val systemBars = insets.getInsets(WindowInsetsCompat.Type.systemBars())
            v.setPadding(systemBars.left, systemBars.top, systemBars.right, systemBars.bottom)
            insets
        }
    }
    private external fun nativeFFmpegBanner(): String

    companion object {
        init {
            System.loadLibrary("player")
        }
    }
}

private fun ensureTestVideo(context: Context): String{
    val out = File(context.filesDir, "sample.mp4")
    if (!out.exists() || out.length() == 0L){
        context.assets.open("sample.mp4").use { //.use的作用是在执行完之后自动关闭
            //下面的是一个lambda表达式{参数->函数体}
            instream -> out.outputStream().use {
                outstream -> instream.copyTo(outstream)//.copyTo()的作用是拷贝，把读取来的数据全部拷贝到outstream中
            }
        }
    }
        return out.absolutePath
}
