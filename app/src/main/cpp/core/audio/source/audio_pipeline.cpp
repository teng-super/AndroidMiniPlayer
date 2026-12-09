//
// Created by 张思腾 on 2026/12/4.
//
#include "audio_pipeline.h"

#include "ffmpeg_error.h"
#include "log.h"

#include <cmath>
#include <utility>
#include <vector>

namespace mp {

    AudioPipeline::~AudioPipeline() {
        Stop();
    }

    bool AudioPipeline::Open(
            AudioDecoder* decoder,
            std::unique_ptr<IAudioOutput> output,
            AVRational time_base,
            double fallback_pts
    ) {

        // 1. 参数检查
        if (!decoder ||
                !output ||
                output_ ||
                time_base.num <= 0 ||
                time_base.den <= 0 ||
                !std::isfinite(fallback_pts)) {

            LOGE("AudioPipeline: invalid Open");

            return false;
        }

        // 2. 注册音频拉取回调
        if (!output->Open(
                kSampleRate,
                kChannels,
                &AudioPipeline::PullStatic,
                this
        )) {

            LOGE("AudioOutput Open failed");

            return false;
        }

        // 3. 保存相关参数
        decoder_ = decoder;

        time_base_ = time_base;

        fallback_pts_ = fallback_pts;

        // 4. 接管音频输出后端
        output_ = std::move(output);

        LOGD(
                "AudioPipeline opened: %dHz %dch",
                kSampleRate,
                kChannels
        );

        return true;
    }

    bool AudioPipeline::Start() {

        if (!decoder_ ||
                !output_ ||
                fill_thread_.joinable() ||
                decoder_->frame_queue().Closed() ||
                end_reason_.load() != EndReason::kNotStarted) {

            LOGE("AudioPipeline cannot start");

            return false;
        }

        end_reason_.store(EndReason::kRunning);

        try {
            //PCM 填充线程
            fill_thread_ = std::jthread(
                    [this](std::stop_token st) {

                        FillLoop(st);
                    }
            );

        } catch (...) {

            end_reason_.store(EndReason::kFailed);

            pcm_.Close();

            decoder_->frame_queue().Close();

            LOGE("AudioPipeline thread creation failed");

            return false;
        }

        return true;
    }

    void AudioPipeline::FillLoop(std::stop_token st) {

        EndReason reason = EndReason::kFailed;

        try {

            reason = Fill(st);//fill里面有很多业务逻辑
            //这样子安排可以避免每一个分支都加失败判断

        } catch (...) {

            LOGE("AudioPipeline fill loop exception");

            reason = EndReason::kFailed;
        }

        // 发布线程结束原因
        end_reason_.store(reason);

        // 关闭 PCM 写入
        pcm_.Close();//禁止新的非空写入，并不清除已经写入的数据。还可以继续播放一阵

        // 异常结束或主动停止时，
        // 唤醒可能阻塞的上游解码器
        if (reason != EndReason::kEof) {

            decoder_->frame_queue().Close();
        }

        LOGD(
                "AudioPipeline exiting: reason=%d",
                static_cast<int>(reason)
        );
    }

    AudioPipeline::EndReason AudioPipeline::Fill(
            std::stop_token st
    ) {

        // 本次重采样使用的临时缓冲区
        std::vector<uint8_t> pcm;

        // 获取当前播放世代号
        const auto generation = pcm_.generation();

        // 媒体时间轴原点
        double origin_pts = fallback_pts_;

        // 本轮累计生产的采样帧数
        std::uint64_t produced_frames = 0;

        auto writePcm = [&](int bytes) -> bool {

            // 1. 没有输出数据
            if (bytes == 0) {
                return true;
            }

            // 2. 检查数据是否合法
            if (bytes < 0 ||
                    bytes % kBytesPerFrame != 0 ||
                    static_cast<std::size_t>(bytes) != pcm.size()) {

                return false;
            }

            // 3. 计算这批 PCM 的起始 PTS
            double pts =
                    origin_pts +
                            static_cast<double>(produced_frames) / kSampleRate;

            // 4. 写入环形缓冲区
            if (!pcm_.Write(
                    pcm.data(),
                    static_cast<std::size_t>(bytes),
                    pts,
                    generation
            )) {
                return false;
            }

            // 5. 更新累计生产的采样帧数
            produced_frames +=
                    static_cast<std::uint64_t>(
                            bytes / kBytesPerFrame
                    );

            return true;
        };

        while (!st.stop_requested()) {

            // 1. 从解码器获取音频帧
            auto opt = decoder_->frame_queue().pop();

            if (!opt) {

                if (st.stop_requested()) {
                    return EndReason::kStopped;
                }

                auto upstream = decoder_->end_reason();

                if (upstream == AudioDecoder::EndReason::kFailed) {
                    return EndReason::kFailed;
                }

                if (upstream != AudioDecoder::EndReason::kEof) {
                    return EndReason::kStopped;
                }

                // 自然 EOF，退出循环，准备排空 SWR
                break;
            }

            // 2. RAII 接管 AVFrame
            AVFramePtr frame(*opt);

            if (st.stop_requested()) {
                return EndReason::kStopped;
            }

            if (!frame) {
                return EndReason::kFailed;
            }

            // 3. 首次收到音频帧时初始化重采样器
            if (!resampler_.opened()) {

                if (!resampler_.Open(
                        frame.get(),
                        kSampleRate
                )) {

                    LOGE("AudioResampler Open failed");

                    return EndReason::kFailed;
                }

                // 建立媒体时间轴原点
                int64_t timestamp = frame->best_effort_timestamp;

                if (timestamp == AV_NOPTS_VALUE) {
                    timestamp = frame->pts;
                }

                if (timestamp != AV_NOPTS_VALUE) {

                    origin_pts = timestamp * av_q2d(time_base_);

                } else {

                    origin_pts = fallback_pts_;

                    LOGD("Audio first frame has no valid PTS");
                }

                LOGD(
                        "Audio timeline initialized: %.6f",
                        origin_pts
                );
            }

            // 4. 执行重采样
            int bytes = resampler_.Convert(
                    frame.get(),
                    pcm
            );

            frame.reset();

            if (bytes < 0) {

                LOGE(
                        "Audio convert failed: %s",
                        AvErr(bytes).c_str()
                );

                return EndReason::kFailed;
            }

            if (st.stop_requested()) {
                return EndReason::kStopped;
            }

            // 5. 写入 PCM 环形缓冲区
            if (!writePcm(bytes)) {

                return st.stop_requested()
                        ? EndReason::kStopped
                        : EndReason::kFailed;
            }
        }
        // 主动停止时，不需要排空旧音频
        //开始eof排空
        if (st.stop_requested()) {
            return EndReason::kStopped;
        }

        // 自然 EOF：排空重采样器
        if (resampler_.opened()) {

            while (!st.stop_requested()) {

                int bytes = resampler_.Drain(pcm);

                if (bytes < 0) {

                    LOGE(
                            "Audio resampler drain failed: %s",
                            AvErr(bytes).c_str()
                    );

                    return EndReason::kFailed;
                }

                // 已经全部排空
                if (bytes == 0) {
                    break;
                }

                // 将残留 PCM 写入环形缓冲区
                if (!writePcm(bytes)) {

                    return st.stop_requested()
                            ? EndReason::kStopped
                            : EndReason::kFailed;
                }
            }
        }

        return st.stop_requested()
                ? EndReason::kStopped
                : EndReason::kEof;

    } // Fill() 函数结束

    int AudioPipeline::PullStatic(
            void* ctx,
            uint8_t* dst,
            int maxBytes
    ) {
        if (!ctx) {
            return -1;
        }

        return static_cast<AudioPipeline*>(ctx)
                ->Pull(dst, maxBytes);
    }

    int AudioPipeline::Pull(
            uint8_t* dst,
            int maxBytes
    ) {
        if (!dst ||
                maxBytes < 0 ||
                maxBytes % kBytesPerFrame != 0) {
            return -1;
        }

        std::lock_guard<std::mutex> lk(pull_mu_);

        if (end_reason_.load() == EndReason::kFailed) {
            return -1;
        }

        if (end_reason_.load() == EndReason::kStopped) {
            return 0;
        }

        auto result = pcm_.Read(
                dst,
                static_cast<std::size_t>(maxBytes)
        );

        if (result.bytes == 0) {
            return 0;
        }

        // 记录首次拉取的 PCM 时间戳
        if (!first_pulled_pts_.has_value()) {
            first_pulled_pts_ = result.pts;

            LOGD("First PCM pulled: pts=%.6f", result.pts);
        }

        // 累计已经拉出的采样帧数
        pulled_frames_ += result.bytes / kBytesPerFrame;

        return static_cast<int>(result.bytes);
    }

    bool AudioPipeline::Drained() {

        std::lock_guard<std::mutex> lk(pull_mu_);

        if (end_reason_.load() != EndReason::kEof) {
            return false;
        }

        if (pcm_.frames() != 0) {
            return false;
        }

        if (!output_) {
            return false;
        }

        int64_t played = output_->PlayedFrames();

        if (played < 0) {
            return false;
        }

        return static_cast<std::uint64_t>(played)
                >= pulled_frames_;
    }

    void AudioPipeline::RequestStop() {

        fill_thread_.request_stop();

        pcm_.Close();

        if (decoder_) {
            decoder_->frame_queue().Close();
        }
    }

    void AudioPipeline::Join() {

        if (fill_thread_.joinable()) {
            fill_thread_.join();
        }
    }

    void AudioPipeline::Stop() {

        RequestStop();

        Join();
    }

    std::optional<double>
    AudioPipeline::FirstPulledPts() const {

        std::lock_guard<std::mutex> lk(pull_mu_);

        return first_pulled_pts_;
    }

    std::uint64_t AudioPipeline::PulledFrames() const {

        std::lock_guard<std::mutex> lk(pull_mu_);

        return pulled_frames_;
    }

    int64_t AudioPipeline::PlayedFrames() {

        if (!output_) {
            return 0;
        }

        return output_->PlayedFrames();
    }

    bool AudioPipeline::ResetAfterJoin(double fallback_pts) {

        // 1. 检查是否具备重置条件
        if (fill_thread_.joinable() ||
                !decoder_ ||
                !output_ ||
                !std::isfinite(fallback_pts)) {

            LOGE("AudioPipeline cannot reset");

            return false;
        }

        // 2. 获取下一轮播放的世代号
        const auto generation = pcm_.generation();

        if (generation ==
                std::numeric_limits<std::uint64_t>::max()) {

            return false;
        }

        try {

            // 3. 清除重采样器内部残留
            resampler_.Reset();

            // 4. 清空 PCM，更新世代号并重新开放
            pcm_.ResetAfterJoin(generation + 1);

            // 5. 重置消费侧时间统计
            {
                std::lock_guard<std::mutex> lock(pull_mu_);

                first_pulled_pts_.reset();

                pulled_frames_ = 0;

                output_->ResetPlayedFramesAfterJoin();
            }

            // 6. 更新备用媒体时间
            fallback_pts_ = fallback_pts;

            // 7. 恢复为可启动状态
            end_reason_.store(EndReason::kNotStarted);

            LOGD("AudioPipeline reset: generation=%llu target=%.3f",
                    static_cast<unsigned long long>(generation + 1),
                    fallback_pts);

            return true;

        } catch (...) {

            pcm_.Close();

            end_reason_.store(EndReason::kFailed);

            LOGE("AudioPipeline reset failed");

            return false;
        }
    }

}
// namespace mp
