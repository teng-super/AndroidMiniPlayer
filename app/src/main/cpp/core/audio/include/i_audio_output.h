//
// Created by 张思腾 on 2026/12/4.
//
#pragma once

#include <cstdint>

namespace mp {

    class IAudioOutput {
    public:

        using PullFn = int (*)(
                void* ctx,
                uint8_t* dst,
                int maxBytes
        );

        virtual ~IAudioOutput() = default;

        // 配置音频输出的数据接口
        virtual bool Open(
                int sampleRate,
                int channels,
                PullFn pull,
                void* ctx
        ) = 0;

        // 后端报告的累计播放采样帧数
        virtual int64_t PlayedFrames() = 0;

        virtual void ResetPlayedFramesAfterJoin() = 0;
    };

} // namespace mp
