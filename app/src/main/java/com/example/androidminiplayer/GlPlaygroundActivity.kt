package com.example.androidminiplayer

import android.app.Activity
import android.opengl.GLSurfaceView
import android.os.Bundle

class GlPlaygroundActivity : Activity() {

    private lateinit var glView: GLSurfaceView

    private val renderer = PlaygroundRenderer()

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)

        // 创建 GLSurfaceView
        glView = GLSurfaceView(this)

        // 指定 OpenGL ES 2.0
        glView.setEGLContextClientVersion(2)

        // 注册 Renderer
        glView.setRenderer(renderer)
        //GLSurfaceView 会建立自己的 GL 渲染线程，并在适当时机调用 Renderer 的三个回调。

        // 显示 GLSurfaceView
        setContentView(glView)

        // 验证跨线程任务投递
        glView.setOnClickListener {

            glView.setOnClickListener {

                    glView.queueEvent {

                        renderer.nextMode()

                }
            }
        }
    }

    override fun onResume() {
        super.onResume()
        glView.onResume()
    }

    override fun onPause() {
        glView.onPause()
        super.onPause()
    }
}