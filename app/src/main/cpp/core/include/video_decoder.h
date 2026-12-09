//
// Created by 张思腾 on 2026/11/13.
//
#pragma once
#include <thread>
#include <stop_token>
#include "demuxer.h"
#include "ffmpeg_raii.h"
#include "bounded_blocking_queue.h"

namespace mp {

    using FrameQueue = BoundedBlockingQueue<AVFrame*>;

    class VideoDecoder {
    public:
        VideoDecoder() = default;
        ~VideoDecoder();

        VideoDecoder(const VideoDecoder&) = delete;
        VideoDecoder& operator=(const VideoDecoder&) = delete;

        // 初始化视频解码器
        bool Open(AVCodecParameters* codecpar);

        // 启动解码线程
        bool Start(PacketQueue* packet_queue);

        // 停止解码线程
        void Stop();

        //重置与恢复解码管线
        bool ResetAfterJoin();

        // 供外部消费解码完成的视频帧
        FrameQueue& frame_queue() {
            return frame_queue_;
        }

        int width() const {
            return video_ctx_ ? video_ctx_->width : 0;
        }

        int height() const {
            return video_ctx_ ? video_ctx_->height : 0;
        }

        AVPixelFormat pixelformat() const {
            return video_ctx_
                    ? video_ctx_->pix_fmt
                    : AV_PIX_FMT_NONE;
        }

        // 保留桌面版接口，供后续 PTS 处理使用
        void SetTimeBase(double time_base_sec) {
            time_base_sec_ = time_base_sec;
        }

        void RequestStop();

        void Join();

    private:
        // 解码线程主函数
        void Run(std::stop_token st);

        // 不断接收解码后的视频帧
        bool DrainFrames(std::stop_token st);

        // FFmpeg 解码上下文
        AVCodecContextPtr video_ctx_;

        // 已解码视频帧队列
        FrameQueue frame_queue_{4};

        // 上游 PacketQueue，不拥有其所有权
        PacketQueue* packet_queue_ = nullptr;

        // C++20 自动管理线程
        std::jthread thread_;

        // 预留视频时间基
        double time_base_sec_ = 0.0;
    };

} // namespace mp