//
// Created by 张思腾 on 2026/12/2.
//

#include "audio_decoder.h"
#include "ffmpeg_error.h"
#include "log.h"

#include <cerrno>
#include <utility>

namespace mp {

    bool AudioDecoder::Open(
            AVCodecParameters* codecpar,
            AVRational time_base
    ) {

        if (!codecpar ||
                audio_ctx_ ||
                codecpar->codec_type != AVMEDIA_TYPE_AUDIO ||
                time_base.num <= 0 ||
                time_base.den <= 0) {

            LOGE("AudioDecoder: invalid Open");

            return false;
        }

        // 1. 查找解码器
        LOGE("TEST-A4: FFmpeg config = %s",
                avcodec_configuration());

        LOGE("TEST-A4: AAC supported = %s",
                avcodec_find_decoder(AV_CODEC_ID_AAC)
                        ? "YES" : "NO");
        const AVCodec* codec =
                avcodec_find_decoder(codecpar->codec_id);

        if (!codec) {

            LOGE(
                    "Audio decoder not found: %d",
                    static_cast<int>(codecpar->codec_id)
            );

            return false;
        }

        // 2. 创建临时解码上下文

        AVCodecContextPtr ctx(
                avcodec_alloc_context3(codec)
        );

        if (!ctx) {

            LOGE("Audio codec alloc failed");

            return false;
        }

        // 3. 复制媒体参数

        int ret = avcodec_parameters_to_context(
                ctx.get(),
                codecpar
        );

        if (ret < 0) {

            LOGE(
                    "Audio parameters_to_context failed: %s",
                    AvErr(ret).c_str()
            );

            return false;
        }

        // 4. 设置输入 packet 的时间基

        ctx->pkt_timebase = time_base;

        // 5. 打开解码器

        ret = avcodec_open2(
                ctx.get(),
                codec,
                nullptr
        );

        if (ret < 0) {

            LOGE(
                    "Audio avcodec_open2 failed: %s",
                    AvErr(ret).c_str()
            );

            return false;
        }

        // 6. 初始化成功，移交所有权

        audio_ctx_ = std::move(ctx);

        const char* fmt = av_get_sample_fmt_name(
                audio_ctx_->sample_fmt
        );

        LOGD(
                "AudioDecoder opened: codec=%s rate=%d channels=%d format=%s",
                codec->name,
                sample_rate(),
                channels(),
                fmt ? fmt : "unknown"
        );

        return true;
    }

    bool AudioDecoder::Start(Demuxer& demuxer) {

        if (!audio_ctx_ ||
                !demuxer.has_audio() ||
                thread_.joinable() ||
                frame_queue_.Closed() ||
                demuxer.audio_packet_queue().Closed()) {

            LOGE("AudioDecoder cannot start");

            return false;
        }

        demuxer_ = &demuxer;

        packet_queue_ = &demuxer.audio_packet_queue();

        first_frame_logged_ = false;

        end_reason_.store(EndReason::kRunning);

        try {

            thread_ = std::jthread(
                    [this](std::stop_token st) {

                        Run(st);

                    }
            );

        } catch (...) {

            end_reason_.store(EndReason::kFailed);

            frame_queue_.Close();

            packet_queue_->Close();

            LOGE("AudioDecoder thread creation failed");

            return false;
        }

        return true;
    }

    void AudioDecoder::Run(std::stop_token st) {

        EndReason reason = EndReason::kStopped;

        // ===================================
        // 1. 封装发送 Packet 的操作
        // ===================================

        auto sendPacket = [&](const AVPacket* pkt) -> bool {

            while (!st.stop_requested()) {

                int ret = avcodec_send_packet(
                        audio_ctx_.get(),
                        pkt
                );

                // 解码器暂时无法接收新的 Packet
                if (ret == AVERROR(EAGAIN)) {

                    // 先取出解码器内部已有的 Frame
                    auto result = DrainFrames(st);

                    if (result == DrainResult::kNeedInput) {

                        // 重新提交同一个 Packet
                        continue;
                    }

                    reason = result == DrainResult::kStopped
                            ? EndReason::kStopped
                            : EndReason::kFailed;

                    return false;
                }

                // 发送失败
                if (ret < 0) {

                    LOGE(
                            "Audio send_packet failed: %s",
                            AvErr(ret).c_str()
                    );

                    reason = EndReason::kFailed;

                    return false;
                }

                // 发送成功
                return true;
            }

            reason = EndReason::kStopped;

            return false;
        };

        // ===================================
        // 2. 音频解码主循环
        // ===================================

        while (!st.stop_requested()) {

            // 从上游获取压缩音频包
            auto opt = packet_queue_->pop();

            // 输入队列已经关闭且为空
            if (!opt) {

                if (st.stop_requested()) {
                    break;
                }

                // 获取 Demuxer 的结束原因
                auto upstream = demuxer_->end_reason();

                // 上游读取失败
                if (upstream == Demuxer::EndReason::kFailed) {

                    reason = EndReason::kFailed;

                    break;
                }

                // 主动停止，不需要排空解码器
                if (upstream != Demuxer::EndReason::kEof) {

                    reason = EndReason::kStopped;

                    break;
                }

                // 自然 EOF，排出解码器内部剩余帧
                if (sendPacket(nullptr)) {

                    auto result = DrainFrames(st);

                    if (result == DrainResult::kEof) {

                        reason = EndReason::kEof;

                    } else if (result == DrainResult::kStopped) {

                        reason = EndReason::kStopped;

                    } else {

                        reason = EndReason::kFailed;
                    }
                }

                break;
            }

            // 接管 Packet 的所有权
            AVPacketPtr pkt(*opt);

            if (st.stop_requested()) {
                break;
            }

            // 将 Packet 送入解码器
            if (!sendPacket(pkt.get())) {
                break;
            }

            // 接收解码器当前能够输出的所有 Frame
            auto result = DrainFrames(st);

            // 当前输出已经取完，继续获取下一个 Packet
            if (result == DrainResult::kNeedInput) {
                continue;
            }

            if (result == DrainResult::kStopped) {

                reason = EndReason::kStopped;

            } else {

                // 正常解码阶段不应提前进入 EOF
                reason = EndReason::kFailed;
            }

            break;
        }

        // ===================================
        // 3. 发布结束状态并关闭队列
        // ===================================

        end_reason_.store(reason);

        // 非正常 EOF 时，通知上游停止向音频队列写入
        if (reason != EndReason::kEof) {

            packet_queue_->Close();
        }

        // 通知下游不会再产生新的 AVFrame
        frame_queue_.Close();

        LOGD(
                "AudioDecoder exiting: reason=%d",
                static_cast<int>(reason)
        );
    }

    AudioDecoder::DrainResult AudioDecoder::DrainFrames(
            std::stop_token st
    ) {

        while (!st.stop_requested()) {

            // 1. 创建 AVFrame

            auto frame = MakeFrame();

            if (!frame) {

                LOGE("Audio av_frame_alloc failed");

                return DrainResult::kFailed;
            }

            // 2. 接收解码结果

            int ret = avcodec_receive_frame(
                    audio_ctx_.get(),
                    frame.get()
            );

            if (ret == AVERROR(EAGAIN)) {

                return DrainResult::kNeedInput;
            }

            if (ret == AVERROR_EOF) {

                return DrainResult::kEof;
            }

            if (ret < 0) {

                LOGE(
                        "Audio receive_frame failed: %s",
                        AvErr(ret).c_str()
                );

                return DrainResult::kFailed;
            }

            // 3. 首帧验证日志

            if (!first_frame_logged_) {

                first_frame_logged_ = true;

                const char* fmt = av_get_sample_fmt_name(
                        static_cast<AVSampleFormat>(frame->format)
                );

                LOGD(
                        "FIRST AUDIO FRAME: rate=%d channels=%d samples=%d format=%s pts=%lld",
                        frame->sample_rate,
                        frame->ch_layout.nb_channels,
                        frame->nb_samples,
                        fmt ? fmt : "unknown",
                        static_cast<long long>(frame->pts)
                );
            }

            // 4. 移交给音频帧队列

            AVFrame* raw = frame.release();

            try {

                if (frame_queue_.push(raw)) {

                    continue;
                }

            } catch (...) {

                av_frame_free(&raw);

                LOGE("Audio frame queue push failed");

                return DrainResult::kFailed;
            }

            // 队列关闭，移交失败

            av_frame_free(&raw);

            return DrainResult::kStopped;
        }

        return DrainResult::kStopped;
    }

    void AudioDecoder::RequestStop() {

        thread_.request_stop();

        if (packet_queue_) {

            packet_queue_->Close();
        }

        frame_queue_.Close();
    }

    void AudioDecoder::Join() {

        if (thread_.joinable()) {

            thread_.join();
        }
    }

    void AudioDecoder::Stop() {

        RequestStop();

        Join();
    }

    AudioDecoder::~AudioDecoder() {

        Stop();

        frame_queue_.Clear(
                [](AVFrame* frame) {

                    av_frame_free(&frame);

                }
        );
    }

    bool AudioDecoder::ResetAfterJoin() {

        if (!audio_ctx_ ||
                thread_.joinable() ||
                !frame_queue_.Closed()) {
            return false;
        }

        frame_queue_.Clear([](AVFrame* frame) {
            av_frame_free(&frame);
        });

        avcodec_flush_buffers(audio_ctx_.get());

        if (!frame_queue_.ResetAfterJoin()) {
            return false;
        }

        end_reason_.store(EndReason::kNotStarted);

        first_frame_logged_ = false;

        return true;
    }


} // namespace mp
