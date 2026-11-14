#include "player_core.h"
#include "log.h"
#include "ffmpeg_error.h"
#include <chrono>

namespace mp {
namespace {
class ScopedAttach {
public:
    explicit ScopedAttach(JavaVM* vm) : vm_(vm) {
        if (!vm_) return;
        const jint status = vm_->GetEnv(reinterpret_cast<void**>(&env_), JNI_VERSION_1_6);
        if (status == JNI_EDETACHED) {
            env_ = nullptr;
            if (vm_->AttachCurrentThread(&env_, nullptr) == JNI_OK) attached_ = true;
            else env_ = nullptr;
        } else if (status != JNI_OK) {
            env_ = nullptr;
        }
    }
    ~ScopedAttach() { if (attached_ && vm_) vm_->DetachCurrentThread(); }
    JNIEnv* env() const { return env_; }
private:
    JavaVM* vm_ = nullptr;
    JNIEnv* env_ = nullptr;
    bool attached_ = false;
};

void CheckCallbackException(JNIEnv* env) {
    if (env && env->ExceptionCheck()) {
        LOGE("JavaListener callback threw an exception");
        env->ExceptionDescribe(); // A2 教学基线：后台 native 回调异常在这里记录并消费
        env->ExceptionClear();
    }
}
} // namespace

void JavaListener::NotifyPrepared(int w, int h) {
    if (!obj || !on_prepared || !vm) return;
    ScopedAttach attach(vm);
    if (!attach.env()) { LOGE("AttachCurrentThread failed"); return; }
    attach.env()->CallVoidMethod(obj, on_prepared, w, h);
    CheckCallbackException(attach.env());
}
void JavaListener::NotifyCompleted() {
    if (!obj || !on_completed || !vm) return;
    ScopedAttach attach(vm);
    if (!attach.env()) { LOGE("AttachCurrentThread failed"); return; }
    attach.env()->CallVoidMethod(obj, on_completed);
    CheckCallbackException(attach.env());
}
void JavaListener::NotifyError(int code, const std::string& msg) {
    if (!obj || !on_error || !vm) return;
    ScopedAttach attach(vm);
    JNIEnv* env = attach.env();
    if (!env) { LOGE("AttachCurrentThread failed"); return; }
    jstring message = env->NewStringUTF(msg.c_str());
    if (!message) { CheckCallbackException(env); return; }
    env->CallVoidMethod(obj, on_error, code, message);
    CheckCallbackException(env);
    env->DeleteLocalRef(message);
}
void JavaListener::Release(JNIEnv* env) {
    if (obj && env) {
        env->DeleteGlobalRef(obj);
        obj = nullptr;
    }
}

PlayerCore::~PlayerCore() { Stop(); }

bool PlayerCore::Prepare(const std::string& path) {
    if (state_.load() != State::kIdle) {
        LOGE("Prepare: wrong state"); return false;
    }
    if (!demuxer_.Open(path)) {
        state_.store(State::kFailed);
        listener_.NotifyError(-1, "open failed: " + path);
        return false;
    }
    if (!decoder_.Open(demuxer_.video_codecpar())) {
        state_.store(State::kFailed);
        listener_.NotifyError(-2, "decoder open failed");
        return false;
    }
    AVRational fr = demuxer_.video_frame_rate();
    if (fr.num > 0 && fr.den > 0)
        frame_interval_us_ = static_cast<int64_t>(1000000.0 * fr.den / fr.num);
    LOGD("prepared: %dx%d pix_fmt=%d interval=%lld us",
         decoder_.width(), decoder_.height(), static_cast<int>(decoder_.pixelformat()),
         static_cast<long long>(frame_interval_us_));
    state_.store(State::kPrepared);
    listener_.NotifyPrepared(decoder_.width(), decoder_.height());
    return true;
}

bool PlayerCore::Start() {
    if (state_.load() != State::kPrepared) {
        LOGE("Start: wrong state"); return false;
    }
    stop_requested_.store(false);
    paused_.store(false);
    demuxer_.Start();
    decoder_.Start(&demuxer_.video_packet_queue());
    render_thread_ = std::jthread([this](std::stop_token st) { RenderLoop(st); });
    state_.store(State::kPlaying);
    return true;
}

void PlayerCore::RenderLoop(std::stop_token st) {
    bool rendered_first = false;
    while (!st.stop_requested() && !stop_requested_.load()) {
        if (paused_.load()) {
            std::unique_lock<std::mutex> lock(pause_mtx_);
            pause_cv_.wait(lock, [this, &st] {
                return !paused_.load() || stop_requested_.load() || st.stop_requested();
            });
            continue;
        }

        auto opt = decoder_.frame_queue().pop();
        if (!opt) break;
        AVFramePtr frame(*opt);
        if (renderer_.RenderFrame(frame.get()) && !rendered_first) {
            rendered_first = true;
            LOGD("FIRST FRAME RENDERED: %dx%d pts=%lld",
                 frame->width, frame->height, static_cast<long long>(frame->pts));
        }

        // A2 只做粗略节奏；wait_for 可被 Stop 唤醒，避免长时间卡在 sleep。
        std::unique_lock<std::mutex> lock(pause_mtx_);
        pause_cv_.wait_for(lock, std::chrono::microseconds(frame_interval_us_),
                           [this, &st] {
            return paused_.load() || stop_requested_.load() || st.stop_requested();
        });
    }

    if (!st.stop_requested() && !stop_requested_.load()) {
        if (demuxer_.result() == Demuxer::Result::kEof &&
            decoder_.result() == VideoDecoder::Result::kEof) {
            state_.store(State::kStopped);
            listener_.NotifyCompleted();
        } else {
            state_.store(State::kFailed);
            listener_.NotifyError(-3, "demux/decode failed before EOF");
        }
    }
    LOGD("PlayerCore render thread exiting");
}

void PlayerCore::Pause() {
    if (state_.load() != State::kPlaying) return;
    paused_.store(true);
    state_.store(State::kPaused);
}
void PlayerCore::Resume() {
    if (state_.load() != State::kPaused) return;
    {
        std::lock_guard<std::mutex> lock(pause_mtx_);
        paused_.store(false);
    }
    pause_cv_.notify_all();
    state_.store(State::kPlaying);
}

void PlayerCore::Stop() {
    stop_requested_.store(true);
    render_thread_.request_stop();
    {
        std::lock_guard<std::mutex> lock(pause_mtx_);
        paused_.store(false);
    }
    pause_cv_.notify_all();

    // Stop() 是取消而非自然 EOF：叫醒 packet/frame 阻塞等待后才能 join。
    // 先关闭 decoder 的上下游队列，唤醒可能阻塞在 PacketQueue::push
    // 或 FrameQueue::push/pop 的工作线程；切勿先 join Demuxer，
    // 否则“满 packet 队列 + 满 frame 队列 + 暂停”可能死锁。
    decoder_.Stop(); // Close packet/frame queues and join decoder
    demuxer_.Stop(); // demux push 已被唤醒，再 join demux
    if (render_thread_.joinable()) render_thread_.join();
    state_.store(State::kStopped);
}
} // namespace mp
