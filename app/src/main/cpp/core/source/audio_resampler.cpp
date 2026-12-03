//
// Created by 张思腾 on 2026/12/2.
//

#include "audio_resampler.h"
#include "ffmpeg_error.h"
#include "log.h"

#include <algorithm>
#include <cerrno>
#include <climits>
#include <new>
#include <utility>

namespace mp {

    AudioResampler::~AudioResampler() {
        Reset();
    }

    bool AudioResampler::Open(
            const AVFrame* frame,
            int dst_sample_rate
    ) {

        if (!frame ||
                opened() ||
                frame->sample_rate <= 0 ||
                dst_sample_rate <= 0 ||
                !av_channel_layout_check(&frame->ch_layout)) {

            LOGE("AudioResampler: invalid Open");

            return false;
        }

        auto src_format =
                static_cast<AVSampleFormat>(frame->format);

        if (av_get_bytes_per_sample(src_format) <= 0) {
            return false;
        }

        // 1. 目标声道布局：双声道

        AVChannelLayout dst_layout =
                AV_CHANNEL_LAYOUT_STEREO;

        // 2. 创建并配置 SwrContext

        SwrContext* raw = nullptr;

        int ret = swr_alloc_set_opts2(
                &raw,

                &dst_layout,
                AV_SAMPLE_FMT_S16,
                dst_sample_rate,

                &frame->ch_layout,
                src_format,
                frame->sample_rate,

                0,
                nullptr
        );

        SwrContextPtr ctx(raw);

        if (ret < 0 || !ctx) {

            LOGE("swr_alloc_set_opts2 failed: %d", ret);

            return false;
        }

        // 3. 初始化转换器

        ret = swr_init(ctx.get());

        if (ret < 0) {

            LOGE(
                    "swr_init failed: %s",
                    AvErr(ret).c_str()
            );

            return false;
        }

        // 4. 保存输入声道布局

        ret = av_channel_layout_copy(
                &src_layout_,
                &frame->ch_layout
        );

        if (ret < 0) {

            av_channel_layout_uninit(&src_layout_);

            return false;
        }

        // 5. 保存输入输出参数

        src_format_ = src_format;
        src_sample_rate_ = frame->sample_rate;
        dst_sample_rate_ = dst_sample_rate;

        swr_ = std::move(ctx);

        LOGD(
                "AudioResampler opened: %dHz %dch -> %dHz S16 stereo",
                src_sample_rate_,
                src_layout_.nb_channels,
                dst_sample_rate_
        );

        return true;
    }

    int AudioResampler::ConvertInternal(
            const uint8_t* const* input,
            int input_samples,//源采样率
            std::vector<uint8_t>& out
    ) {

        out.clear();

        if (!swr_ || input_samples < 0) {
            return AVERROR(EINVAL);
        }

        // 1. 计算本次转换输出采样数的上界

        int max_frames = swr_get_out_samples(
                swr_.get(),
                input_samples
        );

        if (max_frames < 0) {

            return max_frames;
        }

        // 保证 drain 时也能提供有效输出缓冲

        max_frames = std::max(max_frames, 1);

        // 2. 防止字节数计算溢出

        if (max_frames > INT_MAX / kBytesPerFrame) {

            return AVERROR(EINVAL);
        }

        // 3. 分配输出缓冲区

        try {

            out.resize(
                    static_cast<size_t>(max_frames)
                            * kBytesPerFrame
            );

        } catch (const std::bad_alloc&) {

            return AVERROR(ENOMEM);
        }

        // 4. Packed PCM 只有一个输出平面

        uint8_t* output_planes[] = {
                out.data()
        };

        // 5. 执行转换

        int actual_frames = swr_convert(
                swr_.get(),

                output_planes,
                max_frames,

                input,
                input_samples
        );

        if (actual_frames < 0) {

            LOGE(
                    "swr_convert failed: %s",
                    AvErr(actual_frames).c_str()
            );

            out.clear();

            return actual_frames;
        }

        // 6. 根据实际产生的采样帧数调整长度

        int actual_bytes =
                actual_frames * kBytesPerFrame;

        out.resize(actual_bytes);

        return actual_bytes;
    }

    int AudioResampler::Convert(
            const AVFrame* frame,
            std::vector<uint8_t>& out
    ) {

        out.clear();

        if (!swr_ ||
                !frame ||
                !frame->extended_data ||
                frame->nb_samples <= 0) {

            return AVERROR(EINVAL);
        }

        // 当前版本不支持播放过程中动态切换输入格式

        if (frame->sample_rate != src_sample_rate_ ||
                frame->format != src_format_ ||
                av_channel_layout_compare(
                        &frame->ch_layout,
                        &src_layout_
                ) != 0) {

            LOGE("Audio input format changed");

            return AVERROR(EINVAL);
        }

        return ConvertInternal(
                frame->extended_data,
                frame->nb_samples,
                out
        );
    }

    int AudioResampler::Drain(
            std::vector<uint8_t>& out
    ) {

        return ConvertInternal(
                nullptr,
                0,
                out
        );
    }

    void AudioResampler::Reset() {
        swr_.reset();
        src_sample_rate_ = 0;
        dst_sample_rate_ = 0;
        src_format_ = AV_SAMPLE_FMT_NONE;
        av_channel_layout_uninit(&src_layout_);
        src_layout_ = {};
    }

} // namespace mp
