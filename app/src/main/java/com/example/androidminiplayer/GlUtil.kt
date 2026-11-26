package com.example.androidminiplayer

import android.opengl.GLES20

object GlUtil {

    fun buildProgram(
        vertexSrc: String,
        fragmentSrc: String
    ): Int {

        // 1. 分别编译两种 Shader
        val vs = compileShader(
            GLES20.GL_VERTEX_SHADER,
            vertexSrc
        )

        val fs = compileShader(
            GLES20.GL_FRAGMENT_SHADER,
            fragmentSrc
        )

        // 2. 创建 Program
        val program = GLES20.glCreateProgram()
        //Program 是 OpenGL ES 中经过成功链接、可以用于绘制的着色器程序对象。

        // 3. 将 Shader 附加到 Program
        GLES20.glAttachShader(program, vs)
        GLES20.glAttachShader(program, fs)

        // 4. 链接
        GLES20.glLinkProgram(program)

        // 5. 检查链接结果
        val status = IntArray(1)//有些函数不是通过返回值传递查询结果，而是把结果写进调用者提供的存储空间。

        GLES20.glGetProgramiv(//比如这个
            program,
            GLES20.GL_LINK_STATUS,
            status,
            0//	从数组的第几个位置开始写
        )

        check(status[0] != 0) {
            "link failed: " +
                    GLES20.glGetProgramInfoLog(program)
            //负责获取 Shader 编译器提供的日志。
            //因此，如果 Shader 写错了，程序就会明确报告编译错误，而不是让我们只能观察到黑屏。
            //这就是讲义说的 “黑屏保险丝”。
        }

        // 6. 链接成功后，标记 Shader 对象待删除
        GLES20.glDeleteShader(vs)
        GLES20.glDeleteShader(fs)

        return program
    }

    private fun compileShader(
        type: Int,
        src: String
    ): Int {

        // 1. 创建 Shader 对象
        val shader = GLES20.glCreateShader(type)

        // 2. 提供 GLSL 源代码
        GLES20.glShaderSource(shader, src)

        // 3. 编译 Shader
        GLES20.glCompileShader(shader)

        // 4. 查询编译结果
        val status = IntArray(1)

        GLES20.glGetShaderiv(
            shader,
            GLES20.GL_COMPILE_STATUS,
            status,
            0
        )

        // 5. 编译失败则显示错误日志
        check(status[0] != 0) {
            "compile failed: " +
                    GLES20.glGetShaderInfoLog(shader)
        }

        return shader
    }
}