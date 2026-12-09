//
// Created by 张思腾 on 2026/12/4.
//

#pragma once

#include <atomic>

#include "i_audio_output.h"

namespace mp {

    class AudioTrackOutput : public IAudioOutput {
    public:

        bool Open(
                int sampleRate,
                int channels,
                PullFn pull,
                void* ctx
        ) override {

            if (sampleRate <= 0 ||
                    channels != 2 ||
                    !pull ||
                    !ctx ||
                    pull_) {

                return false;
            }

            sample_rate_ = sampleRate;

            channels_ = channels;

            pull_ = pull;

            pull_ctx_ = ctx;

            played_frames_.store(0);

            return true;
        }

        int64_t PlayedFrames() override {

            return played_frames_.load();
        }

        int Pull(
                uint8_t* dst,
                int maxBytes
        ) {

            if (!pull_ || !dst || maxBytes < 0 || maxBytes % 4 != 0) {
                return -1;
            }

            return pull_(pull_ctx_ , dst , maxBytes);
        }

        void SetPlayedFrames(int64_t frames) {

            if (frames >= 0) {

                played_frames_.store(frames);
            }
        }

        int sample_rate() const {

            return sample_rate_;
        }

        int channels() const {

            return channels_;
        }

        void ResetPlayedFramesAfterJoin() override{

            played_frames_.store(0);
        }

    private:

        int sample_rate_ = 0;

        int channels_ = 2;

        PullFn pull_ = nullptr;

        void* pull_ctx_ = nullptr;

        std::atomic<int64_t> played_frames_{0};
    };

} // namespace mp
