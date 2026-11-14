#pragma once
#include <mutex>
#include <android/native_window.h>
#include "ffmpeg_raii.h"

namespace mp {
// 第六章 6.4：CPU renderer 是被动类，不创建自己的线程。
class VideoRenderer {
public:
    VideoRenderer() = default;
    ~VideoRenderer();
    VideoRenderer(const VideoRenderer&) = delete;
    VideoRenderer& operator=(const VideoRenderer&) = delete;

    // 接管 ANativeWindow_fromSurface 所得到的那一份 acquired 引用，可传 nullptr 解绑。
    void SetWindow(ANativeWindow* acquired_window);
    bool RenderFrame(const AVFrame* frame);

private:
    bool EnsureSws(const AVFrame* frame); // 调用时必须已持有 mtx_

    std::mutex mtx_;
    ANativeWindow* window_ = nullptr;
    int win_w_ = 0, win_h_ = 0;
    int src_w_ = 0, src_h_ = 0;
    AVPixelFormat src_fmt_ = AV_PIX_FMT_NONE;
    SwsContextPtr sws_ctx_;
    AVFramePtr rgba_frame_;
};
} // namespace mp
