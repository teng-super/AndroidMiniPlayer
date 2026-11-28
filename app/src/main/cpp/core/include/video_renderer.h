//
// Created by 张思腾 on 2026/11/15.
//
#pragma once

#include <mutex>
#include <android/native_window.h>
#include "ffmpeg_raii.h"
#include "i_video_renderer.h"

extern "C" {
#include "libavutil/frame.h"
#include "libswscale/swscale.h"
}
namespace mp {

    class VideoRenderer : public IVideoRenderer {
    public:
        VideoRenderer() = default;
        ~VideoRenderer() override;
        VideoRenderer(const VideoRenderer&) = delete;
        VideoRenderer& operator=(const VideoRenderer&) = delete;

        // 接管外部传入的 ANativeWindow 引用
        void SetWindow(ANativeWindow* window);//surface窗口不会一直存在

        // ========== 窗口控制接口 ==========

        uint64_t QueueWindow(ANativeWindow* window) override {

                SetWindow(window);

                return 0;
        }

        void WaitWindowApplied(uint64_t ticket) override {
                // CPU 后端已经同步完成，无需等待
        }

        bool HasPendingWindow() const override {
                return false;
        }

        // ========== 滤镜接口 ==========

        void SetGrayscale(bool on) override {
                // 当前 CPU 后端不支持灰度滤镜
        }

        // ========== 渲染线程接口 ==========

        void OnRenderThreadStart() override {
        }

        void ApplyPendingWindow() override {
        }

        bool RenderFrame(const AVFrame* frame) override;

        void OnRenderThreadExit() override {
                SetWindow(nullptr);
        }

    private:
        // 准备 swscale 上下文与 RGBA 中转帧
        bool EnsureSws(const AVFrame* frame);//当前的 SwsContext 和 RGBA 中转帧是否适合这张视频帧？

        // 保护窗口和渲染资源
        std::mutex mtx_;

        // 当前使用的 Android 窗口
        ANativeWindow* window_ = nullptr;
        // 已配置的窗口缓冲区尺寸
        int win_w_ = 0;
        int win_h_ = 0;

        // FFmpeg 像素格式转换上下文
        SwsContextPtr sws_ctx_;
        // 保存转换后的 RGBA 视频帧
        AVFramePtr rgba_frame_;
        //当前的像素格式
        AVPixelFormat src_fmt_ = AV_PIX_FMT_NONE;
    };
}