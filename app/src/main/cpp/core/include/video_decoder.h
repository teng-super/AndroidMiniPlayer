#pragma once
#include <atomic>
#include <stop_token>
#include <thread>
#include "demuxer.h"
#include "ffmpeg_raii.h"
#include "bounded_blocking_queue.h"

namespace mp {
using FrameQueue = BoundedBlockingQueue<AVFrame*>;

class VideoDecoder {
public:
    enum class Result { kNotStarted, kEof, kError, kStopped };

    VideoDecoder() = default;
    ~VideoDecoder();
    VideoDecoder(const VideoDecoder&) = delete;
    VideoDecoder& operator=(const VideoDecoder&) = delete;

    bool Open(AVCodecParameters* codecpar);
    void Start(PacketQueue* packet_queue);
    void Stop();
    FrameQueue& frame_queue() { return frame_queue_; }
    Result result() const { return result_.load(); }
    int width() const { return video_ctx_ ? video_ctx_->width : 0; }
    int height() const { return video_ctx_ ? video_ctx_->height : 0; }
    AVPixelFormat pixelformat() const {
        return video_ctx_ ? video_ctx_->pix_fmt : AV_PIX_FMT_NONE;
    }
    void SetTimeBase(double sec) { time_base_sec_ = sec; }

private:
    enum class DrainStatus { kNeedInput, kEof, kError, kStopped };
    void Run(std::stop_token st);
    DrainStatus DrainFrames(std::stop_token st);

    AVCodecContextPtr video_ctx_;
    FrameQueue frame_queue_{4};
    PacketQueue* packet_queue_ = nullptr; // borrowed; Demuxer must outlive decoder worker
    std::jthread thread_;
    std::atomic<Result> result_{Result::kNotStarted};
    double time_base_sec_ = 0.0;
};
} // namespace mp
