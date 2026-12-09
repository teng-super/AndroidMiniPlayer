//
// Created by 张思腾 on 2026/12/4.
//
#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <stop_token>
#include <limits>

#include "audio_decoder.h"
#include "audio_resampler.h"
#include "bounded_pcm_buffer.h"
#include "i_audio_output.h"

namespace mp {

    class AudioPipeline {
    public:

        AudioPipeline() = default;
        ~AudioPipeline();

        AudioPipeline(const AudioPipeline&) = delete;
        AudioPipeline& operator=(const AudioPipeline&) = delete;

        static constexpr int kSampleRate = 48000;

        static constexpr int kChannels = 2;

        static constexpr int kBytesPerFrame = 4;

        enum class EndReason {
            kNotStarted,
            kRunning,
            kEof,
            kStopped,
            kFailed
        };

        // 初始化音频管线
        bool Open(
                AudioDecoder* decoder,
                std::unique_ptr<IAudioOutput> output,
                AVRational time_base,
                double fallback_pts = 0.0
        );

        // 启动 PCM 填充线程
        bool Start();

        // 请求停止，不等待线程退出
        void RequestStop();

        // 确认填充线程退出
        void Join();

        // 请求停止 + 等待退出
        void Stop();

        // 是否已经完整播放完音频
        bool Drained();

        EndReason end_reason() const {
            return end_reason_.load();
        }

        // 首次拉出的 PCM 对应的媒体时间
        std::optional<double> FirstPulledPts() const;

        // 累计从 PCM 缓冲区拉出的采样帧数
        std::uint64_t PulledFrames() const;

        // 当前后端报告的播放采样帧数
        int64_t PlayedFrames();

        IAudioOutput* output() {
            return output_.get();
        }

        bool ResetAfterJoin(double fallback_pts);
        //当新一轮音频没有有效 PTS 时，使用用户请求的目标时间作为备用锚点

    private:

        void FillLoop(std::stop_token st);

        EndReason Fill(std::stop_token st);

        static int PullStatic(
                void* ctx,
                uint8_t* dst,
                int maxBytes
        );

        int Pull(
                uint8_t* dst,
                int maxBytes
        );

        // 不拥有解码器
        AudioDecoder* decoder_ = nullptr;

        AudioResampler resampler_;

        // 一秒钟的 PCM 容量
        BoundedPcmBuffer pcm_{
                kSampleRate,
                kSampleRate
        };

        AVRational time_base_{0, 1};

        double fallback_pts_ = 0.0;

        // 保护消费侧统计信息
        mutable std::mutex pull_mu_;

        std::optional<double> first_pulled_pts_;

        std::uint64_t pulled_frames_ = 0;

        // 拥有音频输出后端
        std::unique_ptr<IAudioOutput> output_;

        std::atomic<EndReason> end_reason_{
                EndReason::kNotStarted
        };

        std::jthread fill_thread_;

    };

} // namespace mp