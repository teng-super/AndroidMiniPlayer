//
// Created by 张思腾 on 2026/11/13.
//
#include "demuxer.h"
#include "log.h"
#include <cmath>
#include <limits>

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

    bool Demuxer::SeekAfterJoin(double target_seconds) {

        if (!fmt_ctx_ || thread_.joinable()) {
            return false;
        }

        if (!video_packet_queue_.Closed() ||
                !audio_packet_queue_.Closed()) {
            return false;
        }//确保之前的 Demuxer 线程已经完全结束（!thread_.joinable()）
    //且音视频 Packet 队列都处于关闭状态，防止多线程竞争读写文件。
        if (!std::isfinite(target_seconds) ||
                target_seconds < 0.0) {
            return false;
        }

        const double scaled = target_seconds * AV_TIME_BASE;

        if (!std::isfinite(scaled) ||
                scaled >= static_cast<double>(
                        std::numeric_limits<int64_t>::max()
                )) {
            return false;
        }

        const int64_t target = static_cast<int64_t>(scaled);

        //将输入的秒数（如 15.5 秒）乘以 FFmpeg 内部微秒基准
        // AV_TIME_BASE（1,000,000），换算成 int64_t 时间戳。

        int ret = avformat_seek_file(
                fmt_ctx_.get(),
                -1,
                std::numeric_limits<int64_t>::min(),
                target,
                target,
                0
        );

        //将文件读取指针精确移动到目标时间戳附近最近的关键帧（I 帧）

        if (ret < 0) {
            LOGE("Seek failed: target=%.3f ret=%d",
                    target_seconds, ret);
            return false;
        }

        LOGD("Seek successful: target=%.3f", target_seconds);

        return true;
    }

    bool Demuxer::ResetAfterJoin() {
        //在 Seek 跳转文件位置后，清空旧队列数据并恢复队列开启状态。
        if (thread_.joinable() ||
                !video_packet_queue_.Closed() ||
                !audio_packet_queue_.Closed()) {
            return false;
        }

        video_packet_queue_.Clear([](AVPacket* pkt) {
            av_packet_free(&pkt);
        });

        audio_packet_queue_.Clear([](AVPacket* pkt) {
            av_packet_free(&pkt);
        });

        if (!video_packet_queue_.ResetAfterJoin() ||
                !audio_packet_queue_.ResetAfterJoin()) {
            return false;
        }//调用 ResetAfterJoin() 将队列的关闭标志位 stop_ 设回 false
        // 使其恢复可读可写状态。

        end_reason_.store(EndReason::kNotStarted);

        return true;
    }

    double Demuxer::DurationSeconds() const {

        if (!fmt_ctx_ ||
                fmt_ctx_->duration == AV_NOPTS_VALUE ||
                fmt_ctx_->duration <= 0) {
            return 0.0;
        }

        return static_cast<double>(fmt_ctx_->duration)
                / AV_TIME_BASE;
        //视频总时长
    }

} // namespace mp