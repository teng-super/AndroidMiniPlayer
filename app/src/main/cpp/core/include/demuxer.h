//
// Created by 张思腾 on 2026/11/13.
//
#pragma once

#include <string>
#include <thread>
#include <stop_token>

#include "ffmpeg_raii.h"
#include "bounded_blocking_queue.h"

namespace mp {

    using PacketQueue = BoundedBlockingQueue<AVPacket*>;

    class Demuxer {
    public:
        Demuxer() = default;
        ~Demuxer();

        Demuxer(const Demuxer&) = delete;
        Demuxer& operator=(const Demuxer&) = delete;

        // 打开本地视频
        bool Open(const std::string& path);

        // 启动/停止读包线程
        bool Start();
        void Stop();

        // 视频流信息
        bool has_video() const {
            return video_stream_idx_ >= 0;
        }

        int video_stream_index() const {
            return video_stream_idx_;
        }

        AVCodecParameters* video_codecpar() const;

        AVRational video_time_base() const;

        AVRational video_frame_rate() const;

        // 提供视频 PacketQueue
        PacketQueue& video_packet_queue() {
            return video_packet_queue_;
        }

    private:
        void Run(std::stop_token st);

        AVFormatContextPtr fmt_ctx_;

        int video_stream_idx_ = -1;

        PacketQueue video_packet_queue_{200};

        std::jthread thread_;
    };

} // namespace mp