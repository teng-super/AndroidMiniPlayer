//
// Created by 张思腾 on 2026/11/15.
//
#include "video_renderer.h"
#include <cstring>
#include <utility>
#include <cstdint>
#include "log.h"

namespace mp{
    VideoRenderer::~VideoRenderer() {
        SetWindow(nullptr);
    }
    void VideoRenderer::SetWindow(ANativeWindow* window) {
        std::lock_guard<std::mutex> lock(mtx_);

        if (window_) {
            ANativeWindow_release(window_);
        }
        window_ = window;
        win_w_ = 0;
        win_h_ = 0;
    }
    bool VideoRenderer::EnsureSws(const AVFrame* frame) {

        if (!frame || frame->width <= 0 || frame->height <= 0) {
            LOGE("EnsureSws: invalid frame");
            return false;
        }

        AVPixelFormat fmt =
                static_cast<AVPixelFormat>(frame->format);

        // 已经存在适合当前视频帧的转换资源
        if (sws_ctx_ && rgba_frame_ &&
                rgba_frame_->width == frame->width &&
                rgba_frame_->height == frame->height &&
                src_fmt_ == fmt) {
            return true;
        }

        // 创建新的像素格式转换上下文
        SwsContextPtr new_sws(
                sws_getContext(
                        frame->width,frame->height,fmt,
                        frame->width,frame->height,AV_PIX_FMT_RGBA,SWS_BILINEAR,
                        nullptr,nullptr,nullptr
                )
        );
        if (!new_sws) {
            LOGE("sws_getContext failed");
            return false;
        }

        // 创建 RGBA 中转帧
        AVFramePtr new_frame = MakeFrame();
        if (!new_frame) {
            LOGE("av_frame_alloc failed");
            return false;
        }

        new_frame->format = AV_PIX_FMT_RGBA;
        new_frame->width = frame->width;
        new_frame->height = frame->height;

        if (av_frame_get_buffer(new_frame.get(), 0) < 0) {
            LOGE("av_frame_get_buffer failed");
            return false;
        }

        // 所有新资源准备成功后，再替换旧资源
        sws_ctx_ = std::move(new_sws);
        rgba_frame_ = std::move(new_frame);
        src_fmt_ = fmt;

        return true;
    }

    bool VideoRenderer::RenderFrame(const AVFrame* frame) {
        std::lock_guard<std::mutex> lock(mtx_);

        // ① 检查窗口是否存在
        if (!window_) {
            return false;
        }
        // ② 确保像素转换资源可用
        if (!EnsureSws(frame)) {
            return false;
        }
        // 防止后续 width * 4 发生整数溢出
        if (frame->width > INT32_MAX / 4) {
            LOGE("Frame width is too large");
            return false;
        }

        // ③ YUV → RGBA
        int ret = sws_scale(
                sws_ctx_.get(), frame->data, frame->linesize,
                0, frame->height, rgba_frame_->data, rgba_frame_->linesize
        );
        if (ret != frame->height) {
            LOGE("sws_scale failed: %d", ret);
            return false;
        }

        // ④ 配置 Android 窗口缓冲区
        if (win_w_ != frame->width || win_h_ != frame->height) {
            ret = ANativeWindow_setBuffersGeometry(
                    window_,
                    frame->width,
                    frame->height,
                    WINDOW_FORMAT_RGBA_8888
            );
            if (ret != 0) {
                LOGE("setBuffersGeometry failed: %d", ret);
                return false;
            }

            win_w_ = frame->width;
            win_h_ = frame->height;
        }

        // ⑤ 锁定窗口缓冲区
        ANativeWindow_Buffer buffer{};
        ret = ANativeWindow_lock(window_,&buffer,nullptr);
        if (ret != 0) {
            LOGE("ANativeWindow_lock failed: %d", ret);
            return false;
        }
        // ⑥ 准备逐行复制
        const uint8_t* src = rgba_frame_->data[0];//RGB数据部分第0行的地址
        auto* dst = static_cast<uint8_t*>(buffer.bits);//指向buffer的指针
        //ANativeWindow_Buffer的内部成员
        const int src_stride = rgba_frame_->linesize[0];//表示相邻两行起始地址之间的字节距离，而不是这一行有多少个像素。
        const int copy_bytes = frame->width * 4;//每一行真正需要复制多少个字节的有效像素
        //RGBA8888的一个像素有多少字节

        const bool valid =
                src != nullptr &&
                        dst != nullptr &&
                        src_stride >= copy_bytes &&
                        buffer.stride >= frame->width &&
                        buffer.height >= frame->height &&
                        buffer.format == WINDOW_FORMAT_RGBA_8888;//Android 返回的缓冲区格式与我们准备复制的 RGBA 数据一致

        if (valid) {
            const size_t dst_stride = static_cast<size_t>(buffer.stride) * 4;

            for (int y = 0; y < frame->height; ++y) {
                std::memcpy(
                        dst + static_cast<size_t>(y) * dst_stride,
                        src + static_cast<size_t>(y) * src_stride,
                        static_cast<size_t>(copy_bytes)//决定复制多少，但是后面为了内存对齐还需要加
                );
            }
        } else {
            LOGE("Invalid window buffer geometry");
        }

        // ⑦ 提交缓冲区
        ret = ANativeWindow_unlockAndPost(window_);
        if (ret != 0) {
            LOGE("unlockAndPost failed: %d", ret);
        }
        return valid && ret == 0;
    }
}