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

    void VideoDecoder::Start(PacketQueue* packet_queue) {

        if (!video_ctx_ || !packet_queue) {
            LOGE("VideoDecoder not prepared");
            return;
        }

        if (thread_.joinable() || frame_queue_.Closed()) {
            LOGE("VideoDecoder cannot start");
            return;
        }

        packet_queue_ = packet_queue;

        thread_ = std::jthread(
                [this](std::stop_token st) {
                    Run(st);
                }
        );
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

    void VideoDecoder::Stop() {

        thread_.request_stop();

        frame_queue_.Close();

        if (thread_.joinable()) {
            thread_.join();
        }
    }

}