#pragma once
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <stop_token>
#include <string>
#include <thread>
#include <jni.h>
#include "demuxer.h"
#include "video_decoder.h"
#include "video_renderer.h"

namespace mp {
struct JavaListener {
    JavaVM* vm = nullptr;
    jobject obj = nullptr; // global reference, created by JNI owner
    jmethodID on_prepared = nullptr;
    jmethodID on_completed = nullptr;
    jmethodID on_error = nullptr;
    void NotifyPrepared(int w, int h);
    void NotifyCompleted();
    void NotifyError(int code, const std::string& msg);
    void Release(JNIEnv* env);
};

class PlayerCore {
public:
    enum class State { kIdle, kPrepared, kPlaying, kPaused, kStopped, kFailed };
    explicit PlayerCore(JavaListener listener) : listener_(listener) {}
    ~PlayerCore();
    PlayerCore(const PlayerCore&) = delete;
    PlayerCore& operator=(const PlayerCore&) = delete;

    bool Prepare(const std::string& path);
    bool Start();
    void Pause();
    void Resume();
    void Stop();

    // 接管 JNI 传入的 acquired ANativeWindow 引用
    void SetWindow(ANativeWindow* window) { renderer_.SetWindow(window); }
    void ReleaseListener(JNIEnv* env) { listener_.Release(env); }
    State state() const { return state_.load(); }

private:
    // 控制方法必须由同一个上层执行器串行调用；SetWindow 可来自 Surface 回调。
    void RenderLoop(std::stop_token st);
    Demuxer demuxer_;
    VideoDecoder decoder_;
    VideoRenderer renderer_;
    JavaListener listener_;

    std::jthread render_thread_;
    std::atomic<State> state_{State::kIdle};
    std::atomic<bool> stop_requested_{false};
    std::mutex pause_mtx_;
    std::condition_variable pause_cv_;
    std::atomic<bool> paused_{false};
    int64_t frame_interval_us_ = 33333; // A2 阶段固定帧间隔，A4 再做 A/V sync
};
} // namespace mp
