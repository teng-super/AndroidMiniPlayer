//
// Created by 张思腾 on 2026/11/27.
//

#include "yuv_program.h"
#include "log.h"
#include <cstdint>

namespace mp {

    namespace {

        // Vertex Shader
        //R 作用是让我们能够直接保存多行文本，而不用手动编写大量的 \n 和转义字符
        const char* kVertexSrc = R"(

        attribute vec4 a_position;

        attribute vec2 a_texcoord;

        varying mediump vec2 v_texcoord;

        uniform vec2 u_scale;//比例缩小适配尺寸

        void main() {

            gl_Position = vec4(
                a_position.xy * u_scale,
                0.0,
                1.0
            );

            v_texcoord = a_texcoord;
        }

    )";


        // Fragment Shader
        const char* kFragmentSrc = R"(

        precision mediump float;

        varying mediump vec2 v_texcoord;

        uniform sampler2D u_tex_y;
        uniform sampler2D u_tex_u;
        uniform sampler2D u_tex_v;

        uniform float u_xscale_y;
        uniform float u_xscale_uv;

        uniform vec2 u_xmax;

        uniform mat3 u_csc;

        uniform int u_filter;

        void main() {

            // 计算纹理采样坐标
            vec2 coordY = vec2(
                v_texcoord.x * u_xscale_y,
                v_texcoord.y
            );

            vec2 coordUV = vec2(
                v_texcoord.x * u_xscale_uv,
                v_texcoord.y
            );

            // 限制采样的最大横坐标，避免线性过滤混入 padding
            coordY.x = min(coordY.x, u_xmax.x);
            coordUV.x = min(coordUV.x, u_xmax.y);

            // 从三张纹理中获取 YUV 数据
            float y = texture2D(u_tex_y, coordY).r;
            float u = texture2D(u_tex_u, coordUV).r;
            float v = texture2D(u_tex_v, coordUV).r;

            // Limited Range 范围修正
            y = 1.1643 * (y - 0.0627);

            u = u - 0.5;
            v = v - 0.5;

            // YUV 转 RGB
            vec3 rgb = u_csc * vec3(y, u, v);

            // 灰度滤镜
            if (u_filter == 1) {
                rgb = vec3(
                    dot(rgb, vec3(0.299, 0.587, 0.114))
                );
            }

            gl_FragColor = vec4(
                clamp(rgb, 0.0, 1.0),
                1.0
            );
        }

    )";

        const char* kFragmentNV12 = R"(
            precision mediump float;

            varying mediump vec2 v_texcoord;

            uniform sampler2D u_tex_y;
            uniform sampler2D u_tex_uv;

            uniform float u_xscale_y;
            uniform float u_xscale_uv;

            uniform vec2 u_xmax;
            uniform mat3 u_csc;
            uniform int u_filter;

            void main() {

                vec2 coordY = vec2(
                    v_texcoord.x * u_xscale_y,
                    v_texcoord.y
                );

                vec2 coordUV = vec2(
                    v_texcoord.x * u_xscale_uv,
                    v_texcoord.y
                );

                coordY.x = min(coordY.x, u_xmax.x);
                coordUV.x = min(coordUV.x, u_xmax.y);

                float y = texture2D(u_tex_y, coordY).r;

                vec2 uv = texture2D(u_tex_uv, coordUV).ra;//主要是这句

                y = 1.1643 * (y - 0.0627);

                uv = uv - 0.5;

                vec3 rgb = u_csc * vec3(y, uv.x, uv.y);

                if (u_filter == 1) {
                    rgb = vec3(
                        dot(rgb, vec3(0.299, 0.587, 0.114))
                    );
                }

                gl_FragColor = vec4(
                    clamp(rgb, 0.0, 1.0),
                    1.0
                );
            }

)";


        // 四个矩形顶点的位置
        const GLfloat kQuadPos[] = {
                -1.f, -1.f,
                1.f, -1.f,
                -1.f,  1.f,
                1.f,  1.f
        };


        // 四个顶点对应的纹理坐标
        const GLfloat kQuadTc[] = {
                0.f, 1.f,
                1.f, 1.f,
                0.f, 0.f,
                1.f, 0.f
        };


        // BT.601 色彩转换矩阵（列主序）
        const GLfloat kCsc601[] = {
                1.0f,    1.0f,    1.0f,
                0.0f,   -0.392f,  2.017f,
                1.596f, -0.813f,  0.0f
        };


        // BT.709 色彩转换矩阵（列主序）
        const GLfloat kCsc709[] = {
                1.0f,    1.0f,    1.0f,
                0.0f,   -0.213f,  2.112f,
                1.793f, -0.533f,  0.0f
        };

    } // 匿名命名空间

    GLuint YuvProgram::Build(
            const char* vs_src,
            const char* fs_src
    ) {

        // Lambda 表达式：封装单个 Shader 的编译流程
        auto compile = [](GLenum type, const char* src) -> GLuint {

            // 1. 创建 Shader 对象
            GLuint shader = glCreateShader(type);

            if (shader == 0) {
                LOGE("glCreateShader failed");
                return 0;
            }

            // 2. 将 GLSL 源代码交给 Shader
            glShaderSource(shader, 1, &src, nullptr);

            // 3. 编译
            glCompileShader(shader);

            // 4. 查询编译结果
            GLint ok = 0;

            glGetShaderiv(
                    shader,
                    GL_COMPILE_STATUS,
                    &ok
            );

            // 5. 编译失败，打印日志并释放资源
            if (!ok) {

                char log[512] = {};

                glGetShaderInfoLog(
                        shader,
                        sizeof(log),
                        nullptr,
                        log
                );

                LOGE("shader compile failed: %s", log);

                glDeleteShader(shader);

                return 0;
            }

            return shader;
        };


        // 分别编译顶点着色器与片段着色器
        GLuint vs = compile(GL_VERTEX_SHADER, vs_src);

        if (!vs) {
            return 0;
        }

        GLuint fs = compile(GL_FRAGMENT_SHADER, fs_src);

        if (!fs) {
            glDeleteShader(vs);
            return 0;
        }


        // 创建 Program
        GLuint prog = glCreateProgram();

        if (!prog) {
            glDeleteShader(vs);
            glDeleteShader(fs);
            return 0;
        }

        // 将两个 Shader 附加到 Program
        glAttachShader(prog, vs);
        glAttachShader(prog, fs);

        // 链接 Program
        glLinkProgram(prog);


        // 检查链接结果
        GLint ok = 0;

        glGetProgramiv(
                prog,
                GL_LINK_STATUS,
                &ok
        );

        // 链接后不再需要单独操作 Shader 对象
        glDeleteShader(vs);
        glDeleteShader(fs);

        if (!ok) {

            char log[512] = {};

            glGetProgramInfoLog(
                    prog,
                    sizeof(log),
                    nullptr,
                    log
            );

            LOGE("program link failed: %s", log);

            glDeleteProgram(prog);

            return 0;
        }

        return prog;
    }

    bool YuvProgram::Init(bool nv12) {

        if (ready() && is_nv12_ == nv12) {
            return true;
        }

        Release();

        is_nv12_ = nv12;

        program_ = Build(
                kVertexSrc,
                is_nv12_ ? kFragmentNV12 : kFragmentSrc
        );

        if (!program_) {
            return false;
        }

        // =====================================
        // 1. 创建 Program
        // =====================================

        program_ = Build(kVertexSrc, kFragmentSrc);

        if (!program_) {
            return false;
        }


        // =====================================
        // 2. 查询所有 Attribute Location
        // =====================================

        loc_pos_ = glGetAttribLocation(//从program里面找到叫a_position的句柄给到loc_pos_
                program_, "a_position"
        );

        loc_tc_ = glGetAttribLocation(
                program_, "a_texcoord"
        );


        // =====================================
        // 3. 查询所有 Uniform Location
        // =====================================

        // 三个纹理采样器，分学科用三目运算符来具体判断
        loc_tex_[0] = glGetUniformLocation(
                program_, "u_tex_y"
        );

        loc_tex_[1] = glGetUniformLocation(
                program_,
                is_nv12_ ? "u_tex_uv" : "u_tex_u"
        );

        loc_tex_[2] = is_nv12_
                ? -1
                : glGetUniformLocation(program_, "u_tex_v");

        // linesize 裁剪因子
        loc_xscale_y_ = glGetUniformLocation(program_, "u_xscale_y");

        loc_xscale_uv_ = glGetUniformLocation(program_, "u_xscale_uv");

        // 色彩转换矩阵
        loc_csc_ = glGetUniformLocation(program_, "u_csc");

        // 灰度滤镜
        loc_filter_ = glGetUniformLocation(program_, "u_filter");

        // 顶点缩放
        loc_scale_ = glGetUniformLocation(program_, "u_scale");

        loc_xmax_ = glGetUniformLocation(program_, "u_xmax");


        // 检查是否成功取得所有需要的 Location
        if (loc_pos_ < 0 ||
                loc_tc_ < 0 ||
                loc_tex_[0] < 0 ||
                loc_tex_[1] < 0 ||
                (!is_nv12_ && loc_tex_[2] < 0) ||//只有用yuv420p时候才会用到这两行
                loc_xscale_y_ < 0 ||
                loc_xscale_uv_ < 0 ||
                loc_xmax_ < 0 ||
                loc_csc_ < 0 ||
                loc_filter_ < 0 ||
                loc_scale_ < 0) {

            LOGE("Shader location lookup failed");

            Release();

            return false;
        }


        // =====================================
        // 4. 创建三张纹理
        // =====================================

        glGenTextures(3, tex_);

        if (!tex_[0] || !tex_[1] || !tex_[2]) {

            LOGE("glGenTextures failed");

            Release();

            return false;
        }


        // =====================================
        // 5. 设置纹理采样参数
        // =====================================

        glActiveTexture(GL_TEXTURE0);

        for (GLuint t : tex_) {

            glBindTexture(GL_TEXTURE_2D, t);

            // 缩小时的采样方式
            glTexParameteri(
                    GL_TEXTURE_2D,
                    GL_TEXTURE_MIN_FILTER,
                    GL_LINEAR
            );

            // 放大时的采样方式
            glTexParameteri(
                    GL_TEXTURE_2D,
                    GL_TEXTURE_MAG_FILTER,
                    GL_LINEAR
            );

            // 横向边缘处理
            glTexParameteri(
                    GL_TEXTURE_2D,
                    GL_TEXTURE_WRAP_S,
                    GL_CLAMP_TO_EDGE
            );

            // 纵向边缘处理
            glTexParameteri(
                    GL_TEXTURE_2D,
                    GL_TEXTURE_WRAP_T,
                    GL_CLAMP_TO_EDGE
            );
        }

        // 解除当前纹理绑定
        glBindTexture(GL_TEXTURE_2D, 0);

        GLenum error = glGetError();

        if (error != GL_NO_ERROR) {

            LOGE("Texture initialization failed: 0x%x", error);

            Release();

            return false;
        }

        LOGD("[YuvProgram] init ok");

        return true;
    }

    bool YuvProgram::EnsureTextures(const AVFrame* f) {

        // 1. 检查视频帧的合法性
        if (!ready() ||
                !f ||
                f->format != (is_nv12_
                        ? AV_PIX_FMT_NV12
                        : AV_PIX_FMT_YUV420P) ||
                f->width <= 0 ||
                f->height <= 0 ||
                f->width % 2 != 0 ||
                f->height % 2 != 0) {

            LOGE("Unsupported video frame");
            return false;
        }

        // 2. 检查每个平面的数据和行跨度
        for (int i = 0; i < PlaneCount(); ++i) {

            int min_bytes = (i == 0 || is_nv12_)
                    ? f->width
                    : f->width / 2;

            if (!f->data[i] ||
                    f->linesize[i] < min_bytes) {

                LOGE("Invalid YUV plane");
                return false;
            }
        }

        // NV12 的 UV 数据必须能够组成完整的 UV 对
        if (is_nv12_ && f->linesize[1] % 2 != 0) {
            LOGE("Invalid NV12 UV stride");
            return false;
        }

        // YUV420P 的 U、V 共用采样裁剪比例
        if (!is_nv12_ &&
                f->linesize[1] != f->linesize[2]) {

            LOGE("Different UV strides");
            return false;
        }

        // 3. 判断已有纹理能否复用
        bool reusable = tex_h_ == f->height;

        for (int i = 0; i < PlaneCount(); ++i) {

            if (tex_w_[i] != PlaneWidth(f, i)) {
                reusable = false;
            }
        }

        if (reusable) {
            return true;
        }

        // 4. 检查 GPU 支持的最大纹理尺寸
        GLint max_size = 0;

        glGetIntegerv(GL_MAX_TEXTURE_SIZE, &max_size);

        if (f->height > max_size) {
            LOGE("Texture height exceeds GPU limit");
            return false;
        }

        for (int i = 0; i < PlaneCount(); ++i) {

            if (PlaneWidth(f, i) > max_size) {
                LOGE("Texture width exceeds GPU limit");
                return false;
            }
        }

        // 5. 设置像素上传规则
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);//1字节对齐

        glActiveTexture(GL_TEXTURE0);

        // 使旧缓存失效
        tex_h_ = 0;

        // 6. 分配纹理存储空间
        for (int i = 0; i < PlaneCount(); ++i) {

            int height = (i == 0)
                    ? f->height
                    : f->height / 2;

            GLenum format = PlaneFormat(i);

            glBindTexture(GL_TEXTURE_2D, tex_[i]);

            glTexImage2D(
                    GL_TEXTURE_2D,
                    0,
                    format,
                    PlaneWidth(f, i),
                    height,
                    0,
                    format,
                    GL_UNSIGNED_BYTE,
                    nullptr
            );
        }

        glBindTexture(GL_TEXTURE_2D, 0);

        // 7. 检查分配结果
        GLenum error = glGetError();

        if (error != GL_NO_ERROR) {

            LOGE("Texture allocation failed: 0x%x", error);
            return false;
        }

        // 8. 更新纹理尺寸缓存
        for (int i = 0; i < PlaneCount(); ++i) {

            tex_w_[i] = PlaneWidth(f, i);
        }

        tex_h_ = f->height;

        return true;
    }

    bool YuvProgram::UploadPlanes(const AVFrame* f) {

        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);//从 CPU 内存读取像素数据时，按照 1 字节对齐规则计算每一行的起始位置。

        for (int i = 0; i < PlaneCount(); ++i) {

            int height = (i == 0)
                    ? f->height
                    : f->height / 2;


            // 检查整个待上传区域是否位于
            // FFmpeg 引用计数缓冲区的有效范围内。
            // 避免读取最后一行可能不存在的 padding。

            const auto addr = reinterpret_cast<std::uintptr_t>(f->data[i]);
            //std::uintptr_t 是能够保存指针地址值的无符号整数类型

            const auto bytes = static_cast<std::uint64_t>(f->linesize[i]) * height;

            bool readable = false;

            for (const auto* buf : f->buf) {

                if (!buf || !buf->data) {
                    continue;
                }

                const auto start = reinterpret_cast<std::uintptr_t>(buf->data);

                if (addr >= start &&
                        addr - start <= buf->size &&
                        bytes <= buf->size - (addr - start)) {

                    readable = true;
                    break;
                }
            }

            if (!readable) {
                LOGE("YUV plane buffer is too small");
                return false;
            }


            // 1. 选中对应的纹理单元
            glActiveTexture(GL_TEXTURE0 + i);

            // 2. 绑定对应的纹理对象
            glBindTexture(GL_TEXTURE_2D, tex_[i]);

            // 3. 更新纹理中的像素数据
            glTexImage2D(
                    GL_TEXTURE_2D,    // 1. target: 纹理类型，GL_TEXTURE_2D 表示二维纹理
                    0,                // 2. level: Mipmap（多级渐远纹理）层级，0 表示基础最高分辨率层
                    0,           // 3. internalformat: GPU 显存内部存储的像素格式（如 GL_LUMINANCE）
                    PlaneWidth(f, i), // 4. width: 纹理的宽度（像素数）
                    height,           // 5. height: 纹理的高度（像素数）
                    0,                // 6. border: 纹理边框大小，OpenGL ES 规范要求必须填 0
                    PlaneFormat(i),           // 7. format: CPU 内存中源像素数据的格式（通常与 internalformat 一致）
                    GL_UNSIGNED_BYTE, // 8. type: 每个通道的数据类型，GL_UNSIGNED_BYTE 表示无符号 8-bit 字节(0~255)
                    nullptr           // 9. pixels: 像素数据内存指针；传 nullptr 表示仅在 GPU 显存开辟空间而不立刻上传数据
            );
        }

        GLenum error = glGetError();

        if (error != GL_NO_ERROR) {

            LOGE("YUV upload failed: 0x%x", error);

            return false;
        }

        return true;
    }

    bool YuvProgram::Draw(
            const AVFrame* f,
            int view_w,
            int view_h
    ) {

        if (!f || view_w <= 0 || view_h <= 0) {
            return false;
        }

    // 检查是否支持当前像素格式
        if (f->format != AV_PIX_FMT_YUV420P &&
                f->format != AV_PIX_FMT_NV12) {

            LOGE("Unsupported pixel format");
            return false;
        }

    // 判断当前帧是否为 NV12
        bool nv12 = f->format == AV_PIX_FMT_NV12;

    // 选择或者复用对应的 Program
        if (!Init(nv12)) {
            return false;
        }

        // 当前 Shader 仅支持 Limited Range。
        // 未指定范围时，暂时按 Limited Range 处理。
        if (f->color_range != AVCOL_RANGE_MPEG &&
                f->color_range != AVCOL_RANGE_UNSPECIFIED) {

            LOGE("Unsupported color range");
            return false;
        }

        if (!EnsureTextures(f)) {
            return false;
        }

        if (!UploadPlanes(f)) {
            return false;
        }

        glViewport(0, 0, view_w, view_h);//前两个从哪里开始画后两个画多大

        glClearColor(0.f, 0.f, 0.f, 1.f);

        glClear(GL_COLOR_BUFFER_BIT);

        glUseProgram(program_);

        float frame_aspect =
                static_cast<float>(f->width) / f->height;

        float view_aspect =
                static_cast<float>(view_w) / view_h;

        float sx = 1.f;
        float sy = 1.f;

        if (frame_aspect > view_aspect) {

            // 上下留黑边
            sy = view_aspect / frame_aspect;

        } else {

            // 左右留黑边
            sx = frame_aspect / view_aspect;
        }

        glUniform2f(loc_scale_, sx, sy);

        float xscale_y =
                static_cast<float>(f->width)
                        / f->linesize[0];

        float xscale_uv =
                static_cast<float>(f->width / 2)
                        / PlaneWidth(f, 1);;

        glUniform1f(loc_xscale_y_, xscale_y);

        glUniform1f(loc_xscale_uv_, xscale_uv);

        // 最右侧有效纹理元素的中心坐标
        float xmax_y =
                (f->width - 0.5f) / f->linesize[0];

        float xmax_uv =
                (f->width / 2 - 0.5f) / PlaneWidth(f, 1);

        glUniform2f(loc_xmax_, xmax_y, xmax_uv);
        //解决边缘线性插值时候的模糊
        //loc这个是一个voc2可以一次存两个值

        bool use709;

        switch (f->colorspace) {

            case AVCOL_SPC_BT709:

                use709 = true;
                break;

            case AVCOL_SPC_SMPTE170M:
            case AVCOL_SPC_BT470BG:

                use709 = false;
                break;

            case AVCOL_SPC_UNSPECIFIED:

                // 视频没有明确声明色彩矩阵时，
                // 暂时使用分辨率经验规则。
                use709 = (f->height >= 720);
                break;

            default:

                LOGE("Unsupported color space");
                return false;
        }

        glUniformMatrix3fv(
                loc_csc_,
                1,
                GL_FALSE,
                use709 ? kCsc709 : kCsc601
        );

        // 设置灰度滤镜
        glUniform1i(loc_filter_, grayscale_ ? 1 : 0);

        // 设置三个采样器对应的纹理单元
        glUniform1i(loc_tex_[0], 0);
        glUniform1i(loc_tex_[1], 1);
        if (!is_nv12_) {
            glUniform1i(loc_tex_[2], 2);
        }

        // 确保使用 CPU 侧的顶点数组，
        // 而不是将指针解释成 VBO 中的偏移量。
        glBindBuffer(GL_ARRAY_BUFFER, 0);

        // 配置顶点位置
        glVertexAttribPointer(
                loc_pos_,
                2,
                GL_FLOAT,
                GL_FALSE,
                0,
                kQuadPos
        );

        glEnableVertexAttribArray(loc_pos_);


        // 配置纹理坐标
        glVertexAttribPointer(
                loc_tc_,
                2,
                GL_FLOAT,
                GL_FALSE,
                0,
                kQuadTc
        );

        glEnableVertexAttribArray(loc_tc_);


        // 正式发起绘制
        glDrawArrays(
                GL_TRIANGLE_STRIP,
                0,
                4
        );


        // 清理顶点属性状态
        glDisableVertexAttribArray(loc_pos_);

        glDisableVertexAttribArray(loc_tc_);


        GLenum error = glGetError();

        if (error != GL_NO_ERROR) {

            LOGE("Draw failed: 0x%x", error);

            return false;
        }

        return true;
    }

    void YuvProgram::Release() {

        // 1. 删除纹理对象
        // 只要存在任意一个有效纹理名称就执行清理。
        // glDeleteTextures 会忽略 ID 为0的元素。

        if (tex_[0] || tex_[1] || tex_[2]) {

            glDeleteTextures(3, tex_);

            tex_[0] = 0;
            tex_[1] = 0;
            tex_[2] = 0;
        }


        // 2. 删除 Program

        if (program_) {

            // 如果正在使用这个 Program，先解除使用。
            GLint current = 0;

            glGetIntegerv(GL_CURRENT_PROGRAM, &current);//查询当前programID

            if (static_cast<GLuint>(current) == program_) {
                glUseProgram(0);
            }

            glDeleteProgram(program_);

            program_ = 0;
        }


        // 3. 清空纹理尺寸缓存

        tex_w_[0] = 0;
        tex_w_[1] = 0;
        tex_w_[2] = 0;

        tex_h_ = 0;
    }


    YuvProgram::~YuvProgram() {

        Release();
    }

} // namespace mp