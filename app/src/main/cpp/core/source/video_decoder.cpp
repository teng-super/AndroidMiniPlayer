//
// Created by 张思腾 on 2026/11/13.
//
#include "video_decoder.h"
#include "log.h"
#include "ffmpeg_error.h"

#include <cerrno>

namespace mp {

    VideoDecoder::~VideoDecoder() {
        Stop();
        frame_queue_.Clear([](AVFrame *frame) {
            av_frame_free(&frame);
        });
    }

    bool VideoDecoder::Open(AVCodecParameters *codecpar) {

        if (!codecpar || video_ctx_) {
            LOGE("VideoDecoder: invalid Open");
            return false;
        }

        // 1. 根据编码格式查找解码器
        const AVCodec *codec =
                avcodec_find_decoder(codecpar->codec_id);

        if (!codec) {
            LOGE("Decoder not found, codec_id=%d",
                    static_cast<int>(codecpar->codec_id));
            return false;
        }

        // 2. 创建解码上下文
        video_ctx_.reset(
                avcodec_alloc_context3(codec)
        );

        if (!video_ctx_) {
            LOGE("avcodec_alloc_context3 failed");
            return false;
        }

        // 3. 把编码参数复制到解码上下文
        int ret = avcodec_parameters_to_context(
                video_ctx_.get(),
                codecpar
        );

        if (ret < 0) {
            LOGE("parameters_to_context failed: %d", ret);
            video_ctx_.reset();
            return false;
        }

        // 4. 打开解码器
        ret = avcodec_open2(
                video_ctx_.get(),
                codec,
                nullptr
        );

        if (ret < 0) {
            LOGE("avcodec_open2 failed: %d", ret);
            video_ctx_.reset();
            return false;
        }

        LOGD("VideoDecoder opened successfully");

        return true;
    }

    bool VideoDecoder::Start(PacketQueue* packet_queue) {
        if (!video_ctx_ || !packet_queue) {
            LOGE("VideoDecoder not prepared");
            return false;
        }
        if (thread_.joinable() || frame_queue_.Closed()) {
            LOGE("VideoDecoder cannot start");
            return false;
        }
        packet_queue_ = packet_queue;
        thread_ = std::jthread([this](std::stop_token st) {
            Run(st);
        });
        return true;
    }

    void VideoDecoder::Run(std::stop_token st) {
        // 1. 确认解码上下文和上游队列有效
        if (!video_ctx_ || !packet_queue_) {
            LOGE("VideoDecoder: invalid context or packet queue");
            frame_queue_.Close();
            return;
        }
        // 2. 发送一个 Packet，必要时处理 EAGAIN 并重试
        auto sendPacket = [&](const AVPacket* pkt) -> bool {

            while (!st.stop_requested()) {
                int ret = avcodec_send_packet(
                        video_ctx_.get(),
                        pkt
                );

                if (ret == AVERROR(EAGAIN)) {
                    // 当前 Packet 还没有被接收！
                    // 先取走解码器内部已有的 Frame
                    if (!DrainFrames(st)) {
                        return false;
                    }
                    // 重新提交同一个 Packet
                    continue;
                }
                if (ret < 0) {
                    LOGE("send_packet failed: %s",
                            AvErr(ret).c_str());
                    return false;
                }
                // 发送成功
                return true;
            }
            return false;
        };
        // 3. 正式解码循环
        while (!st.stop_requested()) {

            // 从 Demuxer 的 PacketQueue 取出压缩包
            auto opt = packet_queue_->pop();
            if (!opt) {
                // 没有更多 Packet
                if (!st.stop_requested()) {
                    // 告诉解码器输入结束，排出内部缓存的剩余帧
                    if (sendPacket(nullptr)) {
                        DrainFrames(st);
                    }
                }
                break;
            }

            // 接管这个 AVPacket 的所有权
            AVPacketPtr pkt(*opt);
            // 将 Packet 交给解码器
            if (!sendPacket(pkt.get())) {
                break;
            }
            // 取出当前能够解码出来的 Frame
            if (!DrainFrames(st)) {
                break;
            }
        }

        // 4. 告诉下游：不会再产生新的视频帧
        frame_queue_.Close();
        LOGD("VideoDecoder thread exiting");
    }

    bool VideoDecoder::DrainFrames(std::stop_token st) {
        while (!st.stop_requested()) {
            // 1. 创建 AVFrame
            auto frame = MakeFrame();

            if (!frame) {
                LOGE("av_frame_alloc failed");
                return false;
            }

            // 2. 尝试接收解码结果
            int ret = avcodec_receive_frame(
                    video_ctx_.get(),
                    frame.get()
            );

            if (ret == AVERROR(EAGAIN)) {
                return true;
            }

            if (ret == AVERROR_EOF) {
                return false;
            }

            if (ret < 0) {
                LOGE("receive_frame failed: %d", ret);
                return false;
            }

            // 3. 将帧交给 FrameQueue
            AVFrame* raw = frame.release();

            if (!frame_queue_.push(raw)) {
                av_frame_free(&raw);
                return false;
            }
        }

        return false;
    }

    void VideoDecoder::RequestStop() {

        thread_.request_stop();

        if (packet_queue_) {

            packet_queue_->Close();
        }

        frame_queue_.Close();
    }

    void VideoDecoder::Join() {

        if (thread_.joinable()) {

            thread_.join();
        }
    }

    void VideoDecoder::Stop() {

        RequestStop();

        Join();
    }

    bool VideoDecoder::ResetAfterJoin() {

        if (!video_ctx_ ||
                thread_.joinable() ||
                !frame_queue_.Closed()) {
            return false;
        }

        frame_queue_.Clear([](AVFrame* frame) {
            av_frame_free(&frame);
        });

        avcodec_flush_buffers(video_ctx_.get());

        return frame_queue_.ResetAfterJoin();
    }

}