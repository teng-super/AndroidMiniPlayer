//
// Created by 张思腾 on 2026/12/2.
//

#pragma once

#include <atomic>
#include <thread>
#include <stop_token>

#include "demuxer.h"
#include "ffmpeg_raii.h"
#include "bounded_blocking_queue.h"

namespace mp {

    using AudioFrameQueue = BoundedBlockingQueue<AVFrame*>;

    class AudioDecoder {
    public:

        AudioDecoder() = default;
        ~AudioDecoder();

        AudioDecoder(const AudioDecoder&) = delete;
        AudioDecoder& operator=(const AudioDecoder&) = delete;

        enum class EndReason {
            kNotStarted,
            kRunning,
            kEof,
            kStopped,
            kFailed
        };

        bool Open(AVCodecParameters* codecpar , AVRational time_base);

        bool Start(Demuxer& demuxer);

        void Stop();

        bool ResetAfterJoin();

        void RequestStop();

        void Join();

        // ===== 音频参数 =====

        int sample_rate() const {
            return audio_ctx_
                    ? audio_ctx_->sample_rate
                    : 0;
        }

        int channels() const {
            return audio_ctx_
                    ? audio_ctx_->ch_layout.nb_channels
                    : 0;
        }

        AVSampleFormat sample_format() const {
            return audio_ctx_
                    ? audio_ctx_->sample_fmt
                    : AV_SAMPLE_FMT_NONE;
        }

        const AVChannelLayout* ch_layout() const {
            return audio_ctx_
                    ? &audio_ctx_->ch_layout
                    : nullptr;
        }

        AudioFrameQueue& frame_queue() {
            return frame_queue_;
        }

        EndReason end_reason() const {
            return end_reason_.load();
        }

    private:

        enum class DrainResult {
            kNeedInput,
            kEof,
            kStopped,
            kFailed
        };

        void Run(std::stop_token st);

        DrainResult DrainFrames(std::stop_token st);

        AVCodecContextPtr audio_ctx_;

        AudioFrameQueue frame_queue_{30};

        Demuxer* demuxer_ = nullptr;

        PacketQueue* packet_queue_ = nullptr;

        std::atomic<EndReason> end_reason_{
                EndReason::kNotStarted
        };

        bool first_frame_logged_ = false;

        std::jthread thread_;
    };

} // namespace mp
