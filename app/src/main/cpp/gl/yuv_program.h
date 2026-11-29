//
// Created by 张思腾 on 2026/11/27.
//

#pragma once

#include <GLES2/gl2.h>

extern "C" {
#include <libavutil/frame.h>
}

namespace mp {

    // 管理 Shader、纹理及视频帧绘制。
    // 涉及 GL 的操作必须在 Context current 时执行。
    class YuvProgram {
    public:

        YuvProgram() = default;

        ~YuvProgram();

        // 禁止复制，避免多个对象管理相同的 GL 资源
        YuvProgram(const YuvProgram&) = delete;
        YuvProgram& operator=(const YuvProgram&) = delete;

        // 初始化 Shader、Program、纹理对象
        bool Init(bool nv12 = false);

        // 释放 GL 资源
        void Release();

        // 判断 Program 是否已经准备好
        bool ready() const {
            return program_ != 0;
        }

        // 灰度滤镜开关，仅由渲染线程调用
        void SetGrayscale(bool on) {
            grayscale_ = on;
        }

        // 绘制一帧视频
        bool Draw(
                const AVFrame* frame,
                int view_w,
                int view_h
        );

    private:

        // 确保纹理存储空间满足当前帧的要求
        bool EnsureTextures(const AVFrame* frame);

        // 上传 Y、U、V 三个平面的数据
        bool UploadPlanes(const AVFrame* frame);

        // 编译 Shader 并链接 Program
        static GLuint Build(
                const char* vs,
                const char* fs
        );


        // ========== GL 资源 ==========

        GLuint program_ = 0;

        // 三张纹理的 ID，分别对应 Y、U、V
        GLuint tex_[3] = {0, 0, 0};


        // ========== 纹理存储尺寸 ==========

        // 分别记录 Y、U、V 的纹理宽度
        GLsizei tex_w_[3] = {0, 0, 0};

        // 记录亮度平面的纹理高度
        GLsizei tex_h_ = 0;


        // ========== 滤镜参数 ==========

        bool grayscale_ = false;


        // ========== Attribute Location ==========

        GLint loc_pos_ = -1;

        GLint loc_tc_ = -1;


        // ========== Uniform Location ==========

        // Y、U、V 三个采样器的位置
        GLint loc_tex_[3] = {-1, -1, -1};

        // linesize 裁剪因子的位置
        GLint loc_xscale_y_ = -1;
        GLint loc_xscale_uv_ = -1;

        // 色彩转换矩阵的位置
        GLint loc_csc_ = -1;

        // 灰度滤镜开关的位置
        GLint loc_filter_ = -1;

        // 顶点缩放参数的位置
        GLint loc_scale_ = -1;

        // Y、UV 纹理最右侧有效采样坐标的位置
        GLint loc_xmax_ = -1
                ;
        //====nv12相关
        bool is_nv12_ = false;

        int PlaneCount() const {
            return is_nv12_ ? 2 : 3;
        }

        GLenum PlaneFormat(int i) const {
            return is_nv12_ && i == 1
                    ? GL_LUMINANCE_ALPHA
                    : GL_LUMINANCE;
        }

        int PlaneWidth(const AVFrame* f, int i) const {
            return is_nv12_ && i == 1
                    ? f->linesize[i] / 2
                    : f->linesize[i];
        }

    };

}