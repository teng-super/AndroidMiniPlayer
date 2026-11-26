package com.example.androidminiplayer

import android.opengl.GLES20
import android.opengl.GLSurfaceView

import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.nio.FloatBuffer

import javax.microedition.khronos.egl.EGLConfig
import javax.microedition.khronos.opengles.GL10

class PlaygroundRenderer : GLSurfaceView.Renderer {

    companion object {

        // ==========================================
        // 1. Shader 源代码
        // ==========================================

        // Mode 1：三角形 Vertex Shader
        private const val COLOR_VERTEX_SHADER = """
            attribute vec4 a_position;

            void main() {
                gl_Position = a_position;
            }
        """

        // Mode 1：三角形 Fragment Shader
        private const val COLOR_FRAGMENT_SHADER = """
            precision mediump float;

            void main() {
                gl_FragColor = vec4(0.0, 0.8, 1.0, 1.0);
            }
        """

        // Mode 2、Mode 3 共用的 Vertex Shader
        private const val TEXTURE_VERTEX_SHADER = """
            attribute vec4 a_position;
            attribute vec2 a_texcoord;

            varying mediump vec2 v_texcoord;

            void main() {
                gl_Position = a_position;
                v_texcoord = a_texcoord;
            }
        """

        // Mode 2：棋盘 Fragment Shader
        private const val TEXTURE_FRAGMENT_SHADER = """
            precision mediump float;

            varying mediump vec2 v_texcoord;

            uniform sampler2D u_texture;

            void main() {
                gl_FragColor = texture2D(
                    u_texture,
                    v_texcoord
                );
            }
        """


        // ==========================================
        // 2. BT.601 Limited Range 色彩转换矩阵
        // ==========================================

        /*
         * 数学矩阵：
         *
         * | 1    0       1.596 |
         * | 1   -0.392  -0.813 |
         * | 1    2.017   0     |
         *
         * R = Y + 1.596 * V
         * G = Y - 0.392 * U - 0.813 * V
         * B = Y + 2.017 * U
         *
         * GL 使用列主序上传矩阵，
         * 所以下面的数组是按列排列的。
         *
         * 不需要背诵具体转换系数。
         */
        private val CSC_601 = floatArrayOf(
            1f,     1f,      1f,
            0f,    -0.392f,  2.017f,
            1.596f,-0.813f,  0f
        )


        // ==========================================
        // 3. Mode 3：YUV Fragment Shader
        // ==========================================

        private const val YUV_FRAGMENT_SHADER = """
            precision mediump float;

            // GPU 插值后得到的当前片段纹理坐标
            varying mediump vec2 v_texcoord;

            // 采样器：指定通过哪个纹理单元访问纹理
            // 本身不保存像素数据
            uniform sampler2D u_tex_y;
            uniform sampler2D u_tex_u;
            uniform sampler2D u_tex_v;

            // linesize 裁剪因子
            uniform float u_xscale_y;
            uniform float u_xscale_uv;

            // CPU 传入的色彩转换矩阵
            uniform mat3 u_csc;

            // 滤镜开关：0 正常，1 灰度
            uniform int u_filter;

            void main() {

                // 1. 计算有效纹理采样坐标
                // 横坐标乘缩放因子，避免采样右侧 padding

                vec2 coordY = vec2(
                    v_texcoord.x * u_xscale_y,
                    v_texcoord.y
                );

                vec2 coordUV = vec2(
                    v_texcoord.x * u_xscale_uv,
                    v_texcoord.y
                );


                // 2. 从三张纹理中采样

                // GL_LUMINANCE 返回 (L,L,L,1)
                // .r 只是取得第一个分量
                // 不代表 YUV 中真的存在红色通道

                float y = texture2D(u_tex_y, coordY).r;
                float u = texture2D(u_tex_u, coordUV).r;
                float v = texture2D(u_tex_v, coordUV).r;


                // 3. 修正 Limited Range 数值范围

                // 减法消除黑色偏移
                // 乘法恢复完整亮度范围
                y = 1.1643 * (y - 0.0627);

                // 将中性色度移动到0
                // 0.5 是 128/255 的近似值
                u = u - 0.5;
                v = v - 0.5;


                // 4. 矩阵乘法：YUV → RGB

                vec3 rgb = u_csc * vec3(y, u, v);


                // 5. 可选灰度滤镜

                if (u_filter == 1) {

                    // dot：对应分量相乘再相加
                    float gray = dot(
                        rgb,
                        vec3(0.299, 0.587, 0.114)
                    );

                    // vec3(gray) 等价于
                    // vec3(gray, gray, gray)
                    rgb = vec3(gray);
                }


                // 6. 输出颜色

                // clamp 将每个颜色分量限制在0~1
                // 最后一个1.0表示完全不透明
                gl_FragColor = vec4(
                    clamp(rgb, 0.0, 1.0),
                    1.0
                );
            }
        """

        private const val BAR_WIDTH = 256
        private const val BAR_HEIGHT = 128
    }


    // ==========================================
    // 4. 模式切换
    // ==========================================

    // 1：三角形
    // 2：棋盘
    // 3：YUV 彩条

    @Volatile
    private var mode = 1

    // 由 Activity 使用 queueEvent 投递到 GL 线程
    fun nextMode() {
        mode = mode % 3 + 1
    }

    fun modeForDisplay(): Int {
        return mode
    }


    // ==========================================
    // 5. GL 资源
    // ==========================================

    // Program ID
    private var colorProgram = 0
    private var textureProgram = 0
    private var yuvProgram = 0

    // 纹理 ID
    private var checkerTexture = 0
    private var texY = 0
    private var texU = 0
    private var texV = 0

    /*
     * 这些 Int 只是 GL 对象的标识。
     *
     * 纹理 ID 不是纹理单元编号，
     * 也不是实际像素数据或内存指针。
     *
     * 这些资源属于当前 Renderer，
     * 所以应该定义在类内部，而不是文件级全局变量。
     */


    // ==========================================
    // 6. 顶点数据
    // ==========================================

    // 三角形三个顶点
    private val triangleBuffer = makeFloatBuffer(
        floatArrayOf(
            0f,  0.6f,
            -0.6f,-0.4f,
            0.6f,-0.4f
        )
    )

    // 矩形四个顶点
    private val quadPositionBuffer = makeFloatBuffer(
        floatArrayOf(
            -1f, -1f,
            1f, -1f,
            -1f,  1f,
            1f,  1f
        )
    )

    // 四个顶点对应的纹理坐标
    private val quadTexCoordBuffer = makeFloatBuffer(
        floatArrayOf(
            0f, 1f,
            1f, 1f,
            0f, 0f,
            1f, 0f
        )
    )

    /*
     * 顶点坐标：决定画在哪里。
     * 纹理坐标：决定从图像哪里读取颜色。
     */


    private fun makeFloatBuffer(
        values: FloatArray
    ): FloatBuffer {

        val byteBuffer = ByteBuffer.allocateDirect(
            values.size * 4
        )

        byteBuffer.order(ByteOrder.nativeOrder())

        val buffer = byteBuffer.asFloatBuffer()

        buffer.put(values)

        // put会移动position，写完后恢复到开头
        buffer.position(0)

        return buffer
    }


    // ==========================================
    // 7. GL 初始化
    // ==========================================

    override fun onSurfaceCreated(
        gl: GL10?,
        config: EGLConfig?
    ) {

        /*
         * GLSurfaceView 已经替我们建立 EGL 环境。
         *
         * EGLDisplay
         * EGLConfig
         * EGLContext
         * EGLSurface
         *
         * 当前回调运行在 GL 线程中。
         *
         * 如果 EGLContext 丢失并重新创建，
         * Program 和纹理也需要重新创建。
         */

        colorProgram = GlUtil.buildProgram(
            COLOR_VERTEX_SHADER,
            COLOR_FRAGMENT_SHADER
        )

        textureProgram = GlUtil.buildProgram(
            TEXTURE_VERTEX_SHADER,
            TEXTURE_FRAGMENT_SHADER
        )

        yuvProgram = GlUtil.buildProgram(
            TEXTURE_VERTEX_SHADER,
            YUV_FRAGMENT_SHADER
        )

        // 创建棋盘纹理
        checkerTexture = makeCheckerTexture()

        // 创建Y、U、V三张纹理
        makeYuvBars()

        // 设置清屏颜色
        GLES20.glClearColor(0.1f, 0.1f, 0.1f, 1f)
    }


    override fun onSurfaceChanged(
        gl: GL10?,
        width: Int,
        height: Int
    ) {

        // 设置绘制区域
        GLES20.glViewport(0, 0, width, height)
    }


    // ==========================================
    // 8. 每帧绘制入口
    // ==========================================

    override fun onDrawFrame(gl: GL10?) {

        // glClearColor：设置清屏颜色
        // glClear：真正执行清屏
        GLES20.glClear(GLES20.GL_COLOR_BUFFER_BIT)

        when (mode) {

            1 -> drawTriangle()

            2 -> drawChecker()

            3 -> drawYuvBars()
        }

        // GLSurfaceView 自动完成缓冲区交换。
        // 第六章自己搭建 EGL 时，
        // 才需要手动调用 eglSwapBuffers。
    }


    // ==========================================
    // 9. 顶点属性配置
    // ==========================================

    private fun bindAttribute(
        program: Int,
        name: String,
        buffer: FloatBuffer
    ): Int {

        /*
         * 原笔记：
         * 从 program 里面找到 a_position 的索引？
         *
         * 正确。
         *
         * glGetAttribLocation 只是查询属性索引，
         * 并没有建立数据连接。
         *
         * Location 不是坐标，也不是内存地址。
         *
         * 不同 Program 中的同名属性，
         * 可能拥有不同的属性索引。
         */
        val loc = GLES20.glGetAttribLocation(
            program,
            name
        )

        check(loc >= 0) {
            "找不到 attribute：$name"
        }

        buffer.position(0)

        /*
         * 原笔记：
         * 把这个通过那个索引两两一组塞到
         * a_position 里面。
         *
         * 更准确地说：
         * 配置该属性索引的数据来源和读取规则。
         *
         * GL 此时并没有执行 Shader。
         * 真正绘制时才会根据配置读取数据。
         */

        GLES20.glVertexAttribPointer(
            loc,                // 属性索引
            2,                  // 每个顶点两个分量
            GLES20.GL_FLOAT,    // 数据类型
            false,              // 不进行整数归一化
            0,                  // 数据紧密排列
            buffer              // 数据来源
        )

        // 如果 Shader 声明的是 vec4，
        // 而这里只提供两个分量，
        // GL 自动补充 z=0、w=1。

        /*
         * 原笔记：
         * 还要开启这个顶点属性的数组输入功能，
         * 使它在绘制时按照配置读取数据。
         *
         * Pointer：配置数据线。
         * Enable：打开数据线。
         */
        GLES20.glEnableVertexAttribArray(loc)

        return loc
    }


    // 棋盘、YUV 彩条共用矩形顶点
    private fun bindQuad(
        program: Int
    ): Pair<Int, Int> {

        // 将顶点位置数据提供给 a_position
        val pos = bindAttribute(
            program,
            "a_position",
            quadPositionBuffer
        )

        // 将纹理坐标数据提供给 a_texcoord
        val tc = bindAttribute(
            program,
            "a_texcoord",
            quadTexCoordBuffer
        )

        // Pair 类似 C++ 的 std::pair
        // 返回两个索引，方便绘制结束后关闭
        return Pair(pos, tc)
    }


    // ==========================================
    // 10. 纹理创建
    // ==========================================

    private fun newTexture(): Int {

        // 生成纹理名称
        val t = IntArray(1)

        GLES20.glGenTextures(1, t, 0)

        check(t[0] != 0) {
            "创建纹理失败"
        }

        // 选中纹理单元0
        GLES20.glActiveTexture(GLES20.GL_TEXTURE0)

        // 将新纹理绑定到当前单元
        GLES20.glBindTexture(
            GLES20.GL_TEXTURE_2D,
            t[0]
        )

        // 缩小时采用线性过滤
        GLES20.glTexParameteri(
            GLES20.GL_TEXTURE_2D,
            GLES20.GL_TEXTURE_MIN_FILTER,
            GLES20.GL_LINEAR
        )

        // 放大时采用线性过滤
        GLES20.glTexParameteri(
            GLES20.GL_TEXTURE_2D,
            GLES20.GL_TEXTURE_MAG_FILTER,
            GLES20.GL_LINEAR
        )

        // 横向坐标超出范围时使用边缘采样
        GLES20.glTexParameteri(
            GLES20.GL_TEXTURE_2D,
            GLES20.GL_TEXTURE_WRAP_S,
            GLES20.GL_CLAMP_TO_EDGE
        )

        // 纵向坐标超出范围时使用边缘采样
        GLES20.glTexParameteri(
            GLES20.GL_TEXTURE_2D,
            GLES20.GL_TEXTURE_WRAP_T,
            GLES20.GL_CLAMP_TO_EDGE
        )

        // 此时纹理仍然处于绑定状态
        return t[0]
    }


    // ==========================================
    // 11. 纹理上传
    // ==========================================

    /*
     * newTexture：创建纹理。
     *
     * uploadTexture：创建纹理并上传数据。
     *
     * format：
     * GL_RGBA      = 每个纹理元素四个分量
     * GL_LUMINANCE = 每个纹理元素一个分量
     */
    private fun uploadTexture(
        width: Int,
        height: Int,
        format: Int,
        buffer: ByteBuffer
    ): Int {

        val tex = newTexture()

        // 设置像素上传时的行对齐规则
        // 注意不能代替真实视频的 linesize 处理
        GLES20.glPixelStorei(
            GLES20.GL_UNPACK_ALIGNMENT,
            1
        )

        buffer.position(0)

        GLES20.glTexImage2D(
            GLES20.GL_TEXTURE_2D,
            0,                       // mipmap层级
            format,                  // 纹理内部格式
            width,
            height,
            0,                       // ES2要求border为0
            format,                  // 原始数据格式
            GLES20.GL_UNSIGNED_BYTE, // 无符号字节
            buffer                   // 实际像素数据
        )

        // 解除绑定，不会删除纹理
        GLES20.glBindTexture(GLES20.GL_TEXTURE_2D, 0)

        return tex
    }


    // 上传一个YUV平面
    private fun uploadPlane(
        width: Int,
        height: Int,
        buffer: ByteBuffer
    ): Int {

        return uploadTexture(
            width,
            height,
            GLES20.GL_LUMINANCE,
            buffer
        )
    }


    // ==========================================
    // 12. 纹理单元与采样器绑定
    // ==========================================

    /*
     * 【重点复习笔记】
     *
     * 纹理：
     * 真正保存图像数据的GL资源。
     *
     * 纹理单元：
     * GL Context中具有编号的纹理绑定槽位。
     * 记录绑定关系，而不复制整张图像。
     *
     * 采样器：
     * Shader中用于指定纹理访问来源的类型。
     * sampler2D关联的是纹理单元序号。
     *
     * 可以用C++模拟GL Context中的状态：
     *
     * struct GLContext {
     *     int currentUnit;
     *     int textureUnits[32];
     * };
     *
     * currentUnit：
     * 当前选中的纹理单元序号。
     *
     * textureUnits：
     * 模拟全部纹理单元的绑定关系。
     *
     * textureUnits[1] = 23：
     * 表示单元1绑定纹理对象23。
     *
     * 注意：
     * 这里只是模拟，不是真实GL源码，
     * 实际纹理单元数量也不一定是32。
     */

    private fun bindPlane(
        program: Int,
        unit: Int,
        tex: Int,
        name: String
    ) {

        // 第一步：选中纹理单元
        //
        // GL_TEXTURE0 + 1 等于 GL_TEXTURE1
        // 因为这些枚举常量是连续编号的。
        //
        // 模拟：currentUnit = unit;

        GLES20.glActiveTexture(
            GLES20.GL_TEXTURE0 + unit
        )


        // 第二步：绑定纹理
        //
        // 模拟：
        // textureUnits[currentUnit] = tex;
        //
        // glActiveTexture与glBindTexture
        // 通过GL内部状态发生联系。
        // 不需要直接传递参数。
        //
        // 切换单元不会清除其他单元的绑定。

        GLES20.glBindTexture(
            GLES20.GL_TEXTURE_2D,
            tex
        )


        // 第三步：查询采样器的 uniform location
        //
        // Get只负责查询，并不修改采样器的值。

        val location = GLES20.glGetUniformLocation(
            program,
            name
        )

        check(location >= 0) {
            "找不到 uniform：$name"
        }


        // 第四步：给采样器设置纹理单元序号
        //
        // 假设unit=1，相当于让采样器关联单元1。
        //
        // 注意传的是1，而不是纹理ID，
        // 也不是GL_TEXTURE1这个枚举常量。
        //
        // 前提：program已经被glUseProgram激活。

        GLES20.glUniform1i(location, unit)

        /*
         * 最终关系：
         *
         * Shader中的sampler2D
         *         ↓
         *   纹理单元序号
         *         ↓
         *   对应的纹理对象
         *         ↓
         *   实际图像数据
         *
         * texture2D(sampler, coord)
         * 才是真正进行纹理采样的函数。
         */
    }


    // 查询普通 uniform 的位置
    private fun uniform(
        program: Int,
        name: String
    ): Int {

        val loc = GLES20.glGetUniformLocation(
            program,
            name
        )

        check(loc >= 0) {
            "找不到 uniform：$name"
        }

        return loc
    }


    // ==========================================
    // 13. 生成棋盘纹理
    // ==========================================

    private fun makeCheckerTexture(): Int {

        val n = 8

        // RGBA每个像素占4字节
        val buffer = ByteBuffer.allocateDirect(n * n * 4)

        for (y in 0 until n) {
            for (x in 0 until n) {

                val c: Byte =
                    if ((x + y) % 2 == 0) {
                        0xEE.toByte()
                    } else {
                        0x22.toByte()
                    }

                buffer.put(c)             // R
                buffer.put(c)             // G
                buffer.put(c)             // B
                buffer.put(0xFF.toByte()) // A
            }
        }

        buffer.position(0)

        // 复用通用纹理上传函数
        return uploadTexture(
            n,
            n,
            GLES20.GL_RGBA,
            buffer
        )
    }


    // ==========================================
    // 14. RGB → YUV
    // ==========================================

    private fun rgb2yuv(
        rgb: FloatArray
    ): Triple<Int, Int, Int> {

        // 解构声明，类似C++结构化绑定
        val (r, g, b) = rgb

        val y = 16f + 65.481f * r +
                128.553f * g + 24.966f * b

        val u = 128f - 37.797f * r -
                74.203f * g + 112f * b

        val v = 128f + 112f * r -
                93.786f * g - 18.214f * b

        // Triple类似C++的std::tuple
        // coerceIn将数值限制在指定区间内
        return Triple(
            y.toInt().coerceIn(0, 255),
            u.toInt().coerceIn(0, 255),
            v.toInt().coerceIn(0, 255)
        )
    }


    // ==========================================
    // 15. 生成八色彩条的YUV数据
    // ==========================================

    private fun generateYuvBars():
            Triple<ByteBuffer, ByteBuffer, ByteBuffer> {

        val w = BAR_WIDTH
        val h = BAR_HEIGHT

        val colors = arrayOf(
            floatArrayOf(1f, 1f, 1f), // 白
            floatArrayOf(1f, 1f, 0f), // 黄
            floatArrayOf(0f, 1f, 1f), // 青
            floatArrayOf(0f, 1f, 0f), // 绿
            floatArrayOf(1f, 0f, 1f), // 品红
            floatArrayOf(1f, 0f, 0f), // 红
            floatArrayOf(0f, 0f, 1f), // 蓝
            floatArrayOf(0f, 0f, 0f)  // 黑
        )

        // 每根彩条宽度：256/8=32
        val barWidth = w / colors.size

        // YUV420P三个平面
        val yBuf = ByteBuffer.allocateDirect(w * h)

        val uBuf = ByteBuffer.allocateDirect(
            (w / 2) * (h / 2)
        )

        val vBuf = ByteBuffer.allocateDirect(
            (w / 2) * (h / 2)
        )


        // 填充Y平面
        for (y in 0 until h) {
            for (x in 0 until w) {

                // 整数除法确定所属彩条
                // 下划线表示忽略对应返回值
                val (yy, _, _) =
                    rgb2yuv(colors[x / barWidth])

                yBuf.put(yy.toByte())
            }
        }


        // 填充U、V平面
        for (y in 0 until h / 2) {
            for (x in 0 until w / 2) {

                // 色度平面宽度是亮度平面的一半
                // 所以先将坐标乘2映射回Y平面
                //
                // 例如：
                // UV平面x=16
                // Y平面x=32
                // 对应第1号彩条（黄色）
                val (_, uu, vv) =
                    rgb2yuv(colors[(x * 2) / barWidth])

                uBuf.put(uu.toByte())
                vBuf.put(vv.toByte())
            }
        }

        // Kotlin Byte是有符号的，
        // 但GL_UNSIGNED_BYTE按照无符号位模式解释。
        //
        // 当前彩条边界与2×2色度区域对齐，
        // 因此可以这样直接生成UV。
        // 真实RGB图像不能无条件照搬这种下采样方式。

        yBuf.position(0)
        uBuf.position(0)
        vBuf.position(0)

        return Triple(yBuf, uBuf, vBuf)
    }


    // ==========================================
    // 16. 创建三张YUV纹理
    // ==========================================

    private fun makeYuvBars() {

        val (yBuf, uBuf, vBuf) = generateYuvBars()

        texY = uploadPlane(
            BAR_WIDTH,
            BAR_HEIGHT,
            yBuf
        )

        texU = uploadPlane(
            BAR_WIDTH / 2,
            BAR_HEIGHT / 2,
            uBuf
        )

        texV = uploadPlane(
            BAR_WIDTH / 2,
            BAR_HEIGHT / 2,
            vBuf
        )
    }


    // ==========================================
    // 17. Mode 1：绘制三角形
    // ==========================================

    private fun drawTriangle() {

        // 选择当前使用的Program
        GLES20.glUseProgram(colorProgram)

        // 配置顶点属性
        val pos = bindAttribute(
            colorProgram,
            "a_position",
            triangleBuffer
        )

        // 正式绘制
        GLES20.glDrawArrays(
            GLES20.GL_TRIANGLES,
            0,
            3
        )

        // 关闭属性数组输入，不会删除Buffer
        GLES20.glDisableVertexAttribArray(pos)
    }


    // ==========================================
    // 18. Mode 2：绘制棋盘
    // ==========================================

    private fun drawChecker() {

        // 1. 选择Program
        GLES20.glUseProgram(textureProgram)

        // 2. 配置矩形顶点
        val (pos, tc) = bindQuad(textureProgram)

        // 3. 绑定纹理与采样器
        // u_texture → 单元0 → 棋盘纹理
        bindPlane(
            textureProgram,
            0,
            checkerTexture,
            "u_texture"
        )

        // 4. 正式绘制
        GLES20.glDrawArrays(
            GLES20.GL_TRIANGLE_STRIP,
            0,
            4
        )

        // 5. 清理顶点属性状态
        GLES20.glDisableVertexAttribArray(pos)
        GLES20.glDisableVertexAttribArray(tc)
    }


    // ==========================================
    // 19. Mode 3：绘制YUV彩条
    // ==========================================

    private fun drawYuvBars() {

        // 1. 选择Program
        GLES20.glUseProgram(yuvProgram)

        // 2. 配置矩形顶点
        val (pos, tc) = bindQuad(yuvProgram)


        // 3. 绑定三张纹理与对应采样器
        //
        // u_tex_y → 单元0 → texY
        // u_tex_u → 单元1 → texU
        // u_tex_v → 单元2 → texV

        bindPlane(yuvProgram, 0, texY, "u_tex_y")

        bindPlane(yuvProgram, 1, texU, "u_tex_u")

        bindPlane(yuvProgram, 2, texV, "u_tex_v")


        // 4. 设置linesize裁剪因子
        //
        // 当前测试数据没有padding，
        // 所以有效宽度/纹理宽度=1。

        GLES20.glUniform1f(
            uniform(yuvProgram, "u_xscale_y"),
            1f
        )

        GLES20.glUniform1f(
            uniform(yuvProgram, "u_xscale_uv"),
            1f
        )


        // 5. 上传BT.601转换矩阵
        //
        // 参数：
        // location：uniform的位置
        // count：上传1个矩阵
        // transpose：ES2要求false
        // value：矩阵数据
        // offset：从数组下标0开始读取

        GLES20.glUniformMatrix3fv(
            uniform(yuvProgram, "u_csc"),
            1,
            false,
            CSC_601,
            0
        )


        // 6. 关闭灰度滤镜

        GLES20.glUniform1i(
            uniform(yuvProgram, "u_filter"),
            0
        )


        // 7. 正式执行绘制
        //
        // 前面的API都在准备GL状态。
        // glDrawArrays才真正发起绘制。

        GLES20.glDrawArrays(
            GLES20.GL_TRIANGLE_STRIP,
            0,
            4
        )


        // 8. 清理顶点属性状态

        GLES20.glDisableVertexAttribArray(pos)
        GLES20.glDisableVertexAttribArray(tc)
    }
}