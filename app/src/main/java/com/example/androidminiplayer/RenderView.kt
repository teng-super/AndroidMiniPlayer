package com.example.androidminiplayer

import android.content.Context
import android.util.AttributeSet
import android.view.SurfaceHolder
import android.view.SurfaceView

class RenderView @JvmOverloads constructor(
//@JvmOverloads 则是为了生成适用于 Java/Android 框架调用的构造函数重载。
    context: Context,
    attrs: AttributeSet? = null
) : SurfaceView(context, attrs), SurfaceHolder.Callback {

    // MainActivity 创建播放器后赋值
    var player: MiniPlayer? = null

    init {
        holder.addCallback(this)
    }

    override fun surfaceCreated(holder: SurfaceHolder) {
        player?.setSurface(holder.surface)
    }

    override fun surfaceChanged(
        holder: SurfaceHolder,
        format: Int,
        width: Int,
        height: Int
    ) {
        // A2 暂时不需要额外处理
    }

    override fun surfaceDestroyed(holder: SurfaceHolder) {
        player?.setSurface(null)
    }
}