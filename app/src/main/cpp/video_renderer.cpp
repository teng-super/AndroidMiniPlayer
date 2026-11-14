#include "video_renderer.h"
#include "log.h"
#include "ffmpeg_error.h"
#include <cstring>
#include <limits>
#include <utility>

namespace mp {
VideoRenderer::~VideoRenderer() { SetWindow(nullptr); }

void VideoRenderer::SetWindow(ANativeWindow* acquired_window) {
    // 与 RenderFrame 互斥，保证 surfaceDestroyed 解绑返回后不会再用旧 window。
    std::lock_guard<std::mutex> lock(mtx_);
    if (window_) ANativeWindow_release(window_);
    window_ = acquired_window;
    win_w_ = win_h_ = 0;
}

bool VideoRenderer::EnsureSws(const AVFrame* f) {
    if (sws_ctx_ && rgba_frame_ && src_w_ == f->width &&
        src_h_ == f->height && src_fmt_ == static_cast<AVPixelFormat>(f->format))
        return true;

    SwsContextPtr next_sws(sws_getContext(
        f->width, f->height, static_cast<AVPixelFormat>(f->format),
        f->width, f->height, AV_PIX_FMT_RGBA, SWS_BILINEAR,
        nullptr, nullptr, nullptr));
    if (!next_sws) {
        LOGE("sws_getContext failed");
        return false;
    }
    AVFramePtr next_frame = MakeFrame();
    if (!next_frame) {
        LOGE("av_frame_alloc(RGBA) failed");
        return false;
    }
    next_frame->format = AV_PIX_FMT_RGBA;
    next_frame->width = f->width;
    next_frame->height = f->height;
    const int ret = av_frame_get_buffer(next_frame.get(), 0);
    if (ret < 0) {
        LOGE("av_frame_get_buffer: %s", AvErr(ret).c_str());
        return false;
    }
    sws_ctx_ = std::move(next_sws);
    rgba_frame_ = std::move(next_frame);
    src_w_ = f->width;
    src_h_ = f->height;
    src_fmt_ = static_cast<AVPixelFormat>(f->format);
    return true;
}

bool VideoRenderer::RenderFrame(const AVFrame* frame) {
    std::lock_guard<std::mutex> lock(mtx_);
    if (!window_) return false; // Surface 暂时不存在时丢弃该帧
    if (!frame || frame->width <= 0 || frame->height <= 0 ||
        frame->width > std::numeric_limits<int>::max() / 4) {
        LOGE("Invalid video frame geometry");
        return false;
    }
    if (!EnsureSws(frame)) return false;

    const int converted = sws_scale(sws_ctx_.get(),
        frame->data, frame->linesize, 0, frame->height,
        rgba_frame_->data, rgba_frame_->linesize);
    if (converted != frame->height) {
        LOGE("sws_scale converted %d lines (expected %d)", converted, frame->height);
        return false;
    }

    if (win_w_ != frame->width || win_h_ != frame->height) {
        const int ret = ANativeWindow_setBuffersGeometry(
            window_, frame->width, frame->height, WINDOW_FORMAT_RGBA_8888);
        if (ret != 0) {
            LOGE("ANativeWindow_setBuffersGeometry failed: %d", ret);
            return false;
        }
        win_w_ = frame->width;
        win_h_ = frame->height;
    }

    ANativeWindow_Buffer buffer{};
    const int lock_ret = ANativeWindow_lock(window_, &buffer, nullptr);
    if (lock_ret != 0) {
        LOGE("ANativeWindow_lock failed: %d", lock_ret);
        return false;
    }
    bool valid = buffer.bits && buffer.stride >= frame->width &&
                 buffer.height >= frame->height &&
                 rgba_frame_->linesize[0] >= frame->width * 4;
    if (valid) {
        const auto* src = rgba_frame_->data[0];
        auto* dst = static_cast<uint8_t*>(buffer.bits);
        const size_t src_stride = static_cast<size_t>(rgba_frame_->linesize[0]);
        const size_t dst_stride = static_cast<size_t>(buffer.stride) * 4;
        const size_t bytes = static_cast<size_t>(frame->width) * 4;
        for (int y = 0; y < frame->height; ++y)
            std::memcpy(dst + static_cast<size_t>(y) * dst_stride,
                        src + static_cast<size_t>(y) * src_stride, bytes);
    } else {
        LOGE("ANativeWindow buffer geometry/stride invalid");
    }
    const int post_ret = ANativeWindow_unlockAndPost(window_);
    if (post_ret != 0) LOGE("ANativeWindow_unlockAndPost: %d", post_ret);
    return valid && post_ret == 0;
}
} // namespace mp
