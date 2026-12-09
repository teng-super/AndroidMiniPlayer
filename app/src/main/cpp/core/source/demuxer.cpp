//
// Created by 张思腾 on 2026/11/13.
//
#include "demuxer.h"
#include "log.h"

namespace mp {

    Demuxer::~Demuxer() {

        Stop();

        video_packet_queue_.Clear(
                [](AVPacket* pkt) {
                    av_packet_free(&pkt);
                }
        );

        audio_packet_queue_.Clear(
                [](AVPacket* pkt) {
                    av_packet_free(&pkt);
                }
        );

    }

    bool Demuxer::Open(const std::string& path) {
        if (fmt_ctx_) {
            LOGE("Demuxer already opened");
            return false;
        }

        video_stream_idx_ = -1;
        audio_stream_idx_ = -1;

        AVFormatContext* raw = nullptr;

        // 1. 打开本地视频文件
        int ret = avformat_open_input(
                &raw,
                path.c_str(),
                nullptr,
                nullptr
        );

        if (ret < 0) {
            LOGE("avformat_open_input failed: %d", ret);
            return false;
        }

        // 2. 交给智能指针管理
        fmt_ctx_.reset(raw);

        // 3. 读取媒体流信息
        ret = avformat_find_stream_info(
                fmt_ctx_.get(),
                nullptr
        );

        if (ret < 0) {
            LOGE("avformat_find_stream_info failed: %d", ret);
            fmt_ctx_.reset();
            return false;
        }

        // 4. 查找视频流
        for (unsigned i = 0; i < fmt_ctx_->nb_streams; ++i) {

            AVStream* stream = fmt_ctx_->streams[i];

            if (stream->codecpar->codec_type == AVMEDIA_TYPE_VIDEO) {
                video_stream_idx_ = static_cast<int>(i);
            }
            if (stream->codecpar->codec_type == AVMEDIA_TYPE_AUDIO) {
                audio_stream_idx_ = static_cast<int>(i);
            }

        }

        if (video_stream_idx_ < 0) {
            LOGE("No video stream found");
            fmt_ctx_.reset();
            return false;
        }

        // 当前播放器仍然要求存在视频流
        if (!has_video()) {

            LOGE("No video stream found");

            fmt_ctx_.reset();

            audio_stream_idx_ = -1;

            return false;
        }

        if (!has_audio()) {
            LOGD("No audio stream, video-only mode");
        }

        LOGD(
                "Demuxer opened: video=%d audio=%d",
                video_stream_idx_,
                audio_stream_idx_
        );

        if (has_audio()) {

            auto* par = audio_codecpar();

            LOGD(
                    "Audio stream: codec=%s rate=%d channels=%d",
                    avcodec_get_name(par->codec_id),
                    par->sample_rate,
                    par->ch_layout.nb_channels
            );
        }

        return true;
    }

    AVCodecParameters* Demuxer::audio_codecpar() const {

        if (!fmt_ctx_ || !has_audio()) {
            return nullptr;
        }

        return fmt_ctx_->streams[audio_stream_idx_]->codecpar;
    }

    bool Demuxer::Start(bool route_audio) {
        if (
                !fmt_ctx_ ||!has_video() ||
                video_packet_queue_.Closed() ||
                 audio_packet_queue_.Closed()) {

            LOGE("Demuxer not prepared or queues closed");

            return false;
        }

        if (thread_.joinable()) {
            LOGE("Demuxer already started");
            return false;
        }

        // 没有音轨时，不启用音频分流
        route_audio = route_audio && has_audio();

        end_reason_.store(EndReason::kRunning);

        try {

            thread_ = std::jthread(
                    [this, route_audio](std::stop_token st) {

                        Run(st, route_audio);

                    }
            );

        } catch (...) {

            end_reason_.store(EndReason::kFailed);

            video_packet_queue_.Close();
            audio_packet_queue_.Close();

            LOGE("Failed to create Demuxer thread");

            return false;
        }
        return true;
    }

    AVRational Demuxer::audio_time_base() const {

        if (!fmt_ctx_ || !has_audio()) {
            return AVRational{0, 1};
        }

        return fmt_ctx_->streams[audio_stream_idx_]->time_base;
    }

    void Demuxer::Run(std::stop_token st , bool route_audio) {

        EndReason reason = EndReason::kStopped;

        long long video_packets = 0;
        long long audio_packets = 0;

        while (!st.stop_requested()) {

            // 1. 创建 Packet，由智能指针管理

            auto pkt = MakePacket();

            if (!pkt) {
                LOGE("av_packet_alloc failed");
                reason = EndReason::kFailed;
                break;
            }

            int ret = av_read_frame(
                    fmt_ctx_.get(),
                    pkt.get()
            );

            if (ret < 0) {

                if (st.stop_requested()) {

                    reason = EndReason::kStopped;

                } else if (ret == AVERROR_EOF) {

                    LOGD("Demuxer reached EOF");

                    reason = EndReason::kEof;

                } else {

                    LOGE("av_read_frame failed: %d", ret);

                    reason = EndReason::kFailed;
                }

                break;

            }

            // 3. 视频包

            if (pkt->stream_index == video_stream_idx_) {

                if (!video_packet_queue_.push(pkt.get())) {
                    break;
                }

                pkt.release();

                ++video_packets;
            }

                // 4. 音频包

            else if (pkt->stream_index == audio_stream_idx_) {

                ++audio_packets;

                if (route_audio) {

                    if (!audio_packet_queue_.push(pkt.get())) {
                        break;
                    }

                    pkt.release();
                }
            }
        }

            // 先发布结束原因，再通知下游队列关闭

            end_reason_.store(reason);

            video_packet_queue_.Close();
            audio_packet_queue_.Close();

            LOGD(
                    "Demuxer exiting: video=%lld audio=%lld route_audio=%d reason=%d",
                    video_packets,
                    audio_packets,
                    static_cast<int>(route_audio),
                    static_cast<int>(reason)
            );

    }
    void Demuxer::RequestStop() {

        thread_.request_stop();

        video_packet_queue_.Close();

        audio_packet_queue_.Close();
    }

    void Demuxer::Join() {

        if (thread_.joinable()) {

            thread_.join();
        }
    }

    void Demuxer::Stop() {

        RequestStop();

        Join();
    }

    AVCodecParameters* Demuxer::video_codecpar() const {

        if (!fmt_ctx_ || video_stream_idx_ < 0) {
            return nullptr;
        }

        return fmt_ctx_->streams[video_stream_idx_]->codecpar;
    }

    AVRational Demuxer::video_time_base() const {

        if (!fmt_ctx_ || video_stream_idx_ < 0) {
            return AVRational{0, 1};
        }

        return fmt_ctx_->streams[video_stream_idx_]->time_base;
    }

    AVRational Demuxer::video_frame_rate() const {

        if (!fmt_ctx_ || video_stream_idx_ < 0) {
            return AVRational{0, 1};
        }

        return av_guess_frame_rate(
                fmt_ctx_.get(),
                fmt_ctx_->streams[video_stream_idx_],
                nullptr
        );
    }

} // namespace mp