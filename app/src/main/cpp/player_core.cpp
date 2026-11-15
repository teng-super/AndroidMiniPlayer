//
// Created by 张思腾 on 2026/11/13.
//
#include "player_core.h"
#include <chrono>  // 可中断的帧间隔等待
#include "core/include/ffmpeg_error.h"
#include "core/include/log.h"
namespace mp {
    namespace {
        class ScopedAttach {
        public:
            explicit ScopedAttach(JavaVM *vm) : vm_(vm) {
                if (!vm_) return;
                jint status = vm_->GetEnv(reinterpret_cast<void **>(&env_), JNI_VERSION_1_6);

                if (status == JNI_EDETACHED) {
                    if (vm_->AttachCurrentThread(&env_, nullptr) == JNI_OK) {
                        attached_ = true;
                    } else {
                        env_ = nullptr;
                    }
                } else if (status != JNI_OK) {
                    env_ = nullptr;
                }
            }
            ~ScopedAttach() {
                if (attached_ && vm_) {
                    vm_->DetachCurrentThread();
                }
            }
            JNIEnv *env() const {
                return env_;
            }
        private:
            JavaVM *vm_ = nullptr;
            JNIEnv *env_ = nullptr;
            bool attached_ = false;
        };
    }// namespace

    void JavaListener::NotifyPrepared(int w, int h) {//播放准备
        if (!vm || !obj || !on_prepared) return;
        ScopedAttach guard(vm);
        JNIEnv* env = guard.env();
        if (!env) {
            LOGE("NotifyPrepared: AttachCurrentThread failed");
            return;
        }
        env->CallVoidMethod(obj, on_prepared, w, h);
        if (env->ExceptionCheck()) {
            LOGE("NotifyPrepared: Java callback threw an exception");
            env->ExceptionDescribe();
            env->ExceptionClear();
        }
    }

    void JavaListener::NotifyCompleted() {
        if (!vm || !obj || !on_completed) return;
        ScopedAttach guard(vm);
        JNIEnv* env = guard.env();
        if (!env) {
            LOGE("NotifyCompleted: failed to get JNIEnv");
            return;
        }
        env->CallVoidMethod(obj, on_completed);
        if (env->ExceptionCheck()) {
            LOGE("NotifyCompleted: Java callback threw an exception");
            env->ExceptionDescribe();
            env->ExceptionClear();
        }
    }

    void JavaListener::NotifyError(int code, const std::string& msg) {
        if (!vm || !obj || !on_error) {
            LOGE("NotifyError: invalid callback target");
            return;
        }
        ScopedAttach guard(vm);
        JNIEnv* env = guard.env();
        if (!env) {
            LOGE("NotifyError: failed to get JNIEnv");
            return;
        }
        jstring jmsg = env->NewStringUTF(msg.c_str());
        if (!jmsg) {
            LOGE("NotifyError: NewStringUTF failed");
            if (env->ExceptionCheck()) {
                env->ExceptionDescribe();
                env->ExceptionClear();
            }
            return;
        }

        env->CallVoidMethod(obj, on_error, code, jmsg);
        if (env->ExceptionCheck()) {
            LOGE("NotifyError: Java callback threw an exception");
            env->ExceptionDescribe();
            env->ExceptionClear();
        }
        env->DeleteLocalRef(jmsg);
    }

    void JavaListener::Release(JNIEnv* env) {
        if (!env) {
            LOGE("JavaListener::Release: env is null");
            return;
        }
        if (obj) {
            env->DeleteGlobalRef(obj);
            obj = nullptr;
        }
        on_prepared = nullptr;
        on_completed = nullptr;
        on_error = nullptr;
    }

//=======play_core========
    PlayerCore::~PlayerCore() {
        Stop();  // 等待所有可能使用 listener_ 的工作线程退出
        if (listener_.obj) {
            ScopedAttach attach(listener_.vm);
            if (attach.env()) {
                listener_.Release(attach.env());
            } else {
                LOGE("~PlayerCore: cannot release JNI global reference");
            }
        }
    }
    bool PlayerCore::Prepare(const std::string& path) {
        if (state_.load() != State::kIdle) return false;
        if (!demuxer_.Open(path)) {
            state_.store(State::kError);
            listener_.NotifyError(-1, "open failed");
            return false;
        }
        if (!decoder_.Open(demuxer_.video_codecpar())) {
            state_.store(State::kError);
            listener_.NotifyError(-2, "decoder open failed");
            return false;
        }
        AVRational fr = demuxer_.video_frame_rate();
        if (fr.num > 0 && fr.den > 0)//分子分母表示帧率
            frame_interval_us_ = static_cast<int64_t>(1000000.0 * fr.den / fr.num);
        LOGD("prepared: %dx%d pix_fmt=%d interval=%lld us",
                decoder_.width(), decoder_.height(),
                static_cast<int>(decoder_.pixelformat()),
                static_cast<long long>(frame_interval_us_));
        state_.store(State::kPrepared);
        listener_.NotifyPrepared(decoder_.width(), decoder_.height());
        return true;
    }

    bool PlayerCore::Start() {
        if (state_.load() != State::kPrepared) {
            LOGE("Start: wrong state");
            return false;
        }

        // 这是一次性播放的 A2 基线：队列 Close 后不能直接重启。
        stop_requested_.store(false);
        {
            std::lock_guard<std::mutex> lock(pause_mtx_);
            paused_.store(false);
        }

        if (!demuxer_.Start()) {
            state_.store(State::kError);
            listener_.NotifyError(-3, "demux thread start failed");
            return false;
        }
        if (!decoder_.Start(&demuxer_.video_packet_queue())) {
            demuxer_.Stop();
            state_.store(State::kError);
            listener_.NotifyError(-4, "decode thread start failed");
            return false;
        }

        // 三条线程共享 PlayerCore 成员，析构前必须全部 join。
        state_.store(State::kPlaying);
        render_thread_ = std::thread(&PlayerCore::RenderLoop, this);
        return true;
    }

    void PlayerCore::RenderLoop() {
        bool first_frame_rendered = false;
        const auto interval = std::chrono::microseconds(
                frame_interval_us_ > 0 ? frame_interval_us_ : 1);

        while (!stop_requested_.load()) {
            // wait 的判断与 Pause/Resume/Stop 的状态更新使用同一把锁，
            // 避免检查 paused_ 与进入等待之间丢失唤醒。
            {
                std::unique_lock<std::mutex> lock(pause_mtx_);
                pause_cv_.wait(lock, [this] {
                    return !paused_.load() || stop_requested_.load();
                });
            }
            if (stop_requested_.load()) break;

            auto opt = decoder_.frame_queue().pop();
            if (!opt) {
                // 可能是自然 EOF、解码失败或 Stop 导致队列关闭。
                // 暂时不在此处误报 NotifyCompleted；下一步结合终止状态判断。
                break;
            }

            AVFramePtr frame(*opt); // pop() 返回的裸指针在此交给 RAII 管理
            if (stop_requested_.load()) break;
            const bool success = renderer_.RenderFrame(frame.get());
            if (success && !first_frame_rendered) {
                first_frame_rendered = true;
                LOGD("FIRST FRAME RENDERED: %dx%d pts=%lld",
                     frame->width, frame->height,
                     static_cast<long long>(frame->pts));
            }

            // 保留 A2 的粗略帧间隔；与 usleep 不同，Pause/Stop 能唤醒它。
            std::unique_lock<std::mutex> lock(pause_mtx_);
            pause_cv_.wait_for(lock, interval, [this] {
                return paused_.load() || stop_requested_.load();
            });
        }
        LOGD("PlayerCore::RenderLoop exiting");
    }

    void PlayerCore::Pause() {
        if (state_.load() != State::kPlaying) return;
        {
            std::lock_guard<std::mutex> lock(pause_mtx_);
            paused_.store(true);
            state_.store(State::kPaused);
        }
        pause_cv_.notify_all();
    }

    void PlayerCore::Resume() {
        if (state_.load() != State::kPaused) return;
        {
            std::lock_guard<std::mutex> lock(pause_mtx_);
            paused_.store(false);
            state_.store(State::kPlaying);
        }
        pause_cv_.notify_all();
    }

    void PlayerCore::Stop() {
        // 先发出取消信号并唤醒暂停线程，再关闭上下游队列。
        stop_requested_.store(true);
        {
            std::lock_guard<std::mutex> lock(pause_mtx_);
            paused_.store(false);
        }
        pause_cv_.notify_all();

        // VideoDecoder::Stop 会关闭借用的 PacketQueue 和自己的 FrameQueue，
        // 分别唤醒阻塞的 demux push、decoder pop/push、render pop。
        // Demuxer 在 Decoder 停止期间必须仍然存活。
        decoder_.Stop();
        demuxer_.Stop();

        if (render_thread_.joinable()) {
            render_thread_.join();
        }
        state_.store(State::kStopped);
    }

} // namespace mp
