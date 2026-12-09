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

        // 解封装线程结束的原因
        enum class EndReason {
            kNotStarted,
            kRunning,
            kEof,
            kStopped,
            kFailed
        };

        // 打开本地视频
        bool Open(const std::string& path);

        // 启动/停止读包线程
        bool Start(bool route_audio = false);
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

        // ===== 音频流信息 =====

        bool has_audio() const {
            return audio_stream_idx_ >= 0;
        }

        int audio_stream_index() const {
            return audio_stream_idx_;
        }

        AVCodecParameters* audio_codecpar() const;

        AVRational audio_time_base() const;


        // 提供视频 PacketQueue
        PacketQueue& video_packet_queue() {
            return video_packet_queue_;
        }
        PacketQueue & audio_packet_queue() {
            return audio_packet_queue_;
        }

        EndReason end_reason() const {
            return end_reason_.load();
        }

        void RequestStop();

        void Join();

        bool SeekAfterJoin(double target_seconds);

        bool ResetAfterJoin();

        double DurationSeconds() const;

    private:
        void Run(std::stop_token st  , bool route_audio);

        AVFormatContextPtr fmt_ctx_;

        int video_stream_idx_ = -1;

        int audio_stream_idx_ = -1;

        PacketQueue video_packet_queue_{200};

        PacketQueue audio_packet_queue_{120};

        std::atomic<EndReason> end_reason_{
                EndReason::kNotStarted
        };

        std::jthread thread_;

    };

} // namespace mp