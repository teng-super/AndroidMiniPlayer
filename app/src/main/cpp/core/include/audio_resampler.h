//
// Created by 张思腾 on 2026/12/2.
//
#pragma once

#include <cstdint>
#include <vector>

#include "ffmpeg_raii.h"

namespace mp {

    class AudioResampler {
    public:

        AudioResampler() = default;

        ~AudioResampler();

        AudioResampler(const AudioResampler&) = delete;
        AudioResampler& operator=(const AudioResampler&) = delete;

        static constexpr int kChannels = 2;

        static constexpr int kBytesPerSample = 2;

        static constexpr int kBytesPerFrame =
                kChannels * kBytesPerSample;

        bool Open(
                const AVFrame* frame,
                int dst_sample_rate = 48000
        );

        // 返回实际输出字节数，负数表示失败
        int Convert(
                const AVFrame* frame,
                std::vector<uint8_t>& out
        );

        // 自然 EOF 后排出内部剩余 PCM
        int Drain(std::vector<uint8_t>& out);

        void Reset();

        bool opened() const {
            return swr_ != nullptr;
        }

        int dst_sample_rate() const {
            return dst_sample_rate_;
        }

    private:

        int ConvertInternal(
                const uint8_t* const* input,
                int input_samples,
                std::vector<uint8_t>& out
        );

        SwrContextPtr swr_;

        int src_sample_rate_ = 0;
        int dst_sample_rate_ = 0;

        AVSampleFormat src_format_ = AV_SAMPLE_FMT_NONE;

        AVChannelLayout src_layout_{};
    };

} // namespace mp