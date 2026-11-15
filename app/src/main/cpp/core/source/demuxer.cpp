//
// Created by 张思腾 on 2026/11/13.
//
#include "demuxer.h"
#include "log.h"

namespace mp {

    Demuxer::~Demuxer() {
        Stop();
        video_packet_queue_.Clear([](AVPacket* pkt) {
            av_packet_free(&pkt);
        });
    }

    bool Demuxer::Open(const std::string& path) {
        if (fmt_ctx_) {
            LOGE("Demuxer already opened");
            return false;
        }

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
                break;
            }
        }

        if (video_stream_idx_ < 0) {
            LOGE("No video stream found");
            fmt_ctx_.reset();
            return false;
        }

        LOGD(
                "Demuxer opened: video stream index=%d",
                video_stream_idx_
        );

        return true;
    }

    bool Demuxer::Start() {
        if (!fmt_ctx_ || !has_video() || video_packet_queue_.Closed()) {
            LOGE("Demuxer not prepared or packet queue already closed");
            return false;
        }
        if (thread_.joinable()) {
            LOGE("Demuxer already started");
            return false;
        }
        thread_ = std::jthread([this](std::stop_token st) {
            Run(st);
        });
        return true;
    }

    void Demuxer::Run(std::stop_token st) {

        while (!st.stop_requested()) {

            AVPacket* pkt = av_packet_alloc();

            if (!pkt) {
                LOGE("av_packet_alloc failed");
                break;
            }

            int ret = av_read_frame(
                    fmt_ctx_.get(),
                    pkt
            );

            if (ret < 0) {

                av_packet_free(&pkt);

                if (ret == AVERROR_EOF) {
                    LOGD("Demuxer reached EOF");
                } else {
                    LOGE("av_read_frame failed: %d", ret);
                }

                break;
            }

            // 当前 A2 只保留视频包
            if (pkt->stream_index != video_stream_idx_) {

                av_packet_free(&pkt);
                continue;
            }

            // 放入视频队列
            if (!video_packet_queue_.push(pkt)) {

                av_packet_free(&pkt);
                break;
            }
        }

        video_packet_queue_.Close();

        LOGD("Demuxer thread exiting");
    }

    void Demuxer::Stop() {

        thread_.request_stop();

        video_packet_queue_.Close();

        if (thread_.joinable()) {
            thread_.join();
        }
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