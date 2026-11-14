#include "demuxer.h"
#include "log.h"
#include "ffmpeg_error.h"

namespace mp {
Demuxer::~Demuxer() {
    Stop();
    video_packet_queue_.Clear([](AVPacket* p) { av_packet_free(&p); });
}

bool Demuxer::Open(const std::string& path) {
    if (fmt_ctx_ || video_packet_queue_.Closed()) {
        LOGE("Demuxer::Open called in invalid state");
        return false;
    }
    AVFormatContext* raw = nullptr;
    int ret = avformat_open_input(&raw, path.c_str(), nullptr, nullptr);
    if (ret < 0) {
        LOGE("avformat_open_input: %s", AvErr(ret).c_str());
        return false;
    }
    fmt_ctx_.reset(raw);
    ret = avformat_find_stream_info(fmt_ctx_.get(), nullptr);
    if (ret < 0) {
        LOGE("avformat_find_stream_info: %s", AvErr(ret).c_str());
        fmt_ctx_.reset();
        return false;
    }
    video_stream_idx_ = -1;
    for (unsigned i = 0; i < fmt_ctx_->nb_streams; ++i) {
        if (fmt_ctx_->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_VIDEO) {
            video_stream_idx_ = static_cast<int>(i);
            break;
        }
    }
    if (video_stream_idx_ < 0) {
        LOGE("No video stream in %s", path.c_str());
        fmt_ctx_.reset();
        return false;
    }
    LOGD("Demuxer opened video_stream=%d", video_stream_idx_);
    return true;
}

void Demuxer::Start() {
    if (!fmt_ctx_ || !has_video() || thread_.joinable() ||
        video_packet_queue_.Closed() || result_.load() != Result::kNotStarted) {
        LOGE("Demuxer::Start invalid state");
        return;
    }
    thread_ = std::jthread([this](std::stop_token st) { Run(st); });
}

void Demuxer::Run(std::stop_token st) {
    while (!st.stop_requested()) {
        AVPacketPtr pkt = MakePacket();
        if (!pkt) {
            LOGE("av_packet_alloc failed");
            result_.store(Result::kError);
            break;
        }
        const int ret = av_read_frame(fmt_ctx_.get(), pkt.get());
        if (ret < 0) {
            if (st.stop_requested()) {
                result_.store(Result::kStopped);
            } else if (ret == AVERROR_EOF) {
                LOGD("Demuxer reached EOF");
                result_.store(Result::kEof);
            } else {
                LOGE("av_read_frame: %s", AvErr(ret).c_str());
                result_.store(Result::kError);
            }
            break;
        }
        if (pkt->stream_index != video_stream_idx_) continue;
        if (!video_packet_queue_.push(pkt.get())) {
            result_.store(Result::kStopped);
            break;
        }
        (void)pkt.release(); // 队列接管这一份 AVPacket 所有权
    }
    if (result_.load() == Result::kNotStarted)
        result_.store(Result::kStopped);
    video_packet_queue_.Close();
    LOGD("Demuxer thread exiting");
}

void Demuxer::Stop() {
    thread_.request_stop();
    video_packet_queue_.Close();
    if (thread_.joinable()) thread_.join();
}

AVCodecParameters* Demuxer::video_codecpar() const {
    if (!fmt_ctx_ || video_stream_idx_ < 0) return nullptr;
    return fmt_ctx_->streams[video_stream_idx_]->codecpar;
}
AVRational Demuxer::video_time_base() const {
    if (!fmt_ctx_ || video_stream_idx_ < 0) return {0, 1};
    return fmt_ctx_->streams[video_stream_idx_]->time_base;
}
AVRational Demuxer::video_frame_rate() const {
    if (!fmt_ctx_ || video_stream_idx_ < 0) return {0, 1};
    return av_guess_frame_rate(fmt_ctx_.get(), fmt_ctx_->streams[video_stream_idx_], nullptr);
}
} // namespace mp
