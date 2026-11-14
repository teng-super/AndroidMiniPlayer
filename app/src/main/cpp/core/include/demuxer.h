#pragma once
#include <atomic>
#include <stop_token>
#include <string>
#include <thread>
#include "ffmpeg_raii.h"
#include "bounded_blocking_queue.h"

namespace mp {
using PacketQueue = BoundedBlockingQueue<AVPacket*>;

class Demuxer {
public:
    enum class Result { kNotStarted, kEof, kError, kStopped };

    Demuxer() = default;
    ~Demuxer();
    Demuxer(const Demuxer&) = delete;
    Demuxer& operator=(const Demuxer&) = delete;

    bool Open(const std::string& path);
    void Start();
    void Stop();
    bool has_video() const { return video_stream_idx_ >= 0; }
    int video_stream_index() const { return video_stream_idx_; }
    AVCodecParameters* video_codecpar() const;
    AVRational video_time_base() const;
    AVRational video_frame_rate() const;
    PacketQueue& video_packet_queue() { return video_packet_queue_; }
    Result result() const { return result_.load(); }

private:
    void Run(std::stop_token st);
    AVFormatContextPtr fmt_ctx_;
    int video_stream_idx_ = -1;
    PacketQueue video_packet_queue_{200};
    std::jthread thread_;
    std::atomic<Result> result_{Result::kNotStarted};
};
} // namespace mp
