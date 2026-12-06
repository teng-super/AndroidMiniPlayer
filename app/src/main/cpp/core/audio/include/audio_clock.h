//
// Created by 张思腾 on 2026/12/6.
//
#pragma once

#include <optional>
#include "audio_pipeline.h"

namespace mp{
    class AudioClock{
        public:

        // 绑定音频管线
        void Bind(AudioPipeline* pipeline) {
            pipeline_ = pipeline;
        }

        // 获取当前音频媒体时间，单位为秒
        std::optional<double> GetSeconds() const {

            if (!pipeline_) {
                return std::nullopt;
            }

            auto first_pts = pipeline_->FirstPulledPts();

            if (!first_pts.has_value()) {
                return std::nullopt;
            }

            int64_t played = pipeline_->PlayedFrames();

            if (played <= 0) {
                return std::nullopt;
            }

            return first_pts.value() +
                    static_cast<double>(played) /
                            AudioPipeline::kSampleRate;
        }


    private:
        // 借用，不拥有 AudioPipeline
        AudioPipeline* pipeline_ = nullptr;

    };
}