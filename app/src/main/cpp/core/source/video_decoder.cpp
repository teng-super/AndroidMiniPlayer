#include "video_decoder.h"
#include "log.h"
#include "ffmpeg_error.h"
#include <cerrno>

namespace mp {
VideoDecoder::~VideoDecoder() {
    Stop();
    frame_queue_.Clear([](AVFrame* f) { av_frame_free(&f); });
}

bool VideoDecoder::Open(AVCodecParameters* codecpar) {
    if (!codecpar || video_ctx_) {
        LOGE("VideoDecoder::Open invalid state");
        return false;
    }
    const AVCodec* codec = avcodec_find_decoder(codecpar->codec_id);
    if (!codec) {
        LOGE("Decoder not found: codec_id=%d", static_cast<int>(codecpar->codec_id));
        return false;
    }
    video_ctx_.reset(avcodec_alloc_context3(codec));
    if (!video_ctx_) {
        LOGE("avcodec_alloc_context3 failed");
        return false;
    }
    int ret = avcodec_parameters_to_context(video_ctx_.get(), codecpar);
    if (ret >= 0) ret = avcodec_open2(video_ctx_.get(), codec, nullptr);
    if (ret < 0) {
        LOGE("decoder open: %s", AvErr(ret).c_str());
        video_ctx_.reset();
        return false;
    }
    LOGD("VideoDecoder opened: %dx%d", video_ctx_->width, video_ctx_->height);
    return true;
}

void VideoDecoder::Start(PacketQueue* packet_queue) {
    if (!video_ctx_ || !packet_queue || thread_.joinable() || frame_queue_.Closed()
        || result_.load() != Result::kNotStarted) {
        LOGE("VideoDecoder::Start invalid state");
        return;
    }
    packet_queue_ = packet_queue;
    thread_ = std::jthread([this](std::stop_token st) { Run(st); });
}

VideoDecoder::DrainStatus VideoDecoder::DrainFrames(std::stop_token st) {
    while (!st.stop_requested()) {
        AVFramePtr frame = MakeFrame();
        if (!frame) {
            LOGE("av_frame_alloc failed");
            return DrainStatus::kError;
        }
        const int ret = avcodec_receive_frame(video_ctx_.get(), frame.get());
        if (ret == AVERROR(EAGAIN)) return DrainStatus::kNeedInput;
        if (ret == AVERROR_EOF) return DrainStatus::kEof;
        if (ret < 0) {
            LOGE("avcodec_receive_frame: %s", AvErr(ret).c_str());
            return DrainStatus::kError;
        }
        AVFrame* raw = frame.get();
        if (!frame_queue_.push(raw)) return DrainStatus::kStopped;
        (void)frame.release(); // 入队成功后，帧所有权移交队列
    }
    return DrainStatus::kStopped;
}

void VideoDecoder::Run(std::stop_token st) {
    if (!video_ctx_ || !packet_queue_) {
        LOGE("VideoDecoder::Run invalid state");
        result_.store(Result::kError);
        frame_queue_.Close();
        return;
    }

    auto sendPacket = [&](const AVPacket* pkt) -> bool {
        while (!st.stop_requested()) {
            const int ret = avcodec_send_packet(video_ctx_.get(), pkt);
            if (ret == AVERROR(EAGAIN)) {
                // 原 Packet 保留在 AVPacketPtr 中，取完输出后重试同一 Packet
                const DrainStatus status = DrainFrames(st);
                if (status == DrainStatus::kNeedInput) continue;
                if (status == DrainStatus::kError ||
                    status == DrainStatus::kEof) result_.store(Result::kError);
                return false;
            }
            if (ret < 0) {
                LOGE("avcodec_send_packet: %s", AvErr(ret).c_str());
                result_.store(Result::kError);
                return false;
            }
            return true;
        }
        return false;
    };

    while (!st.stop_requested()) {
        auto opt = packet_queue_->pop();
        if (!opt) {
            if (!st.stop_requested() && sendPacket(nullptr)) {
                // NULL packet 表示自然输入 EOF：必须收完缓存帧直到解码器 EOF
                const DrainStatus status = DrainFrames(st);
                if (status == DrainStatus::kEof) result_.store(Result::kEof);
                else if (status == DrainStatus::kError ||
                         status == DrainStatus::kNeedInput) result_.store(Result::kError);
            }
            break;
        }
        AVPacketPtr pkt(*opt);
        if (!sendPacket(pkt.get())) break;
        const DrainStatus status = DrainFrames(st);
        if (status != DrainStatus::kNeedInput) {
            if (status == DrainStatus::kError || status == DrainStatus::kEof)
                result_.store(Result::kError);
            break;
        }
    }

    if (result_.load() == Result::kNotStarted)
        result_.store(st.stop_requested() ? Result::kStopped : Result::kError);
    frame_queue_.Close();
    LOGD("VideoDecoder thread exiting, result=%d", static_cast<int>(result_.load()));
}

void VideoDecoder::Stop() {
    thread_.request_stop();
    // 唤醒两种潜在阻塞：上游空队列 pop，以及下游满队列 push。
    // packet_queue_ 是借用指针，Stop 时上游 Demuxer 必须仍然存活。
    if (packet_queue_) packet_queue_->Close();
    frame_queue_.Close();
    if (thread_.joinable()) thread_.join();
}
} // namespace mp
