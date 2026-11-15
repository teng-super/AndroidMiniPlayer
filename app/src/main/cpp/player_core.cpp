//
// Created by 张思腾 on 2026/11/13.
//
#include "player_core.h"
#include <unistd.h> // usleep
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
        guard.env()->CallVoidMethod(obj, on_prepared, w, h);
        if (guard.env()->ExceptionCheck()) guard.env()->ExceptionClear();//如果检查到错误，
    }

    void JavaListener::NotifyCompleted() {
        if (!vm || !obj || !on_completed) return;
        ScopedAttach guard(vm);
        JNIEnv* env = guard.env();
        if (!env) {
            LOGE("NotifyCompleted: failed to get JNIEnv");
            return;
        }
        guard.env()->CallVoidMethod(obj, on_completed);
        if (guard.env()->ExceptionCheck()) guard.env()->ExceptionClear();
    }

    void JavaListener::NotifyError(int code, const std::string& msg) {
        if (!vm || !obj) return;
        ScopedAttach guard(vm);
        JNIEnv* env = guard.env();
        if (!env) {
            LOGE("NotifyCompleted: failed to get JNIEnv");
            return;
        }
        jstring jmsg = guard.env()->NewStringUTF(msg.c_str());//这个会产生一个局部引用
        guard.env()->CallVoidMethod(obj, on_error, code, jmsg);
        if (guard.env()->ExceptionCheck()) guard.env()->ExceptionClear();
        guard.env()->DeleteLocalRef(jmsg);//删除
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
        Stop();
    }
    bool PlayerCore::Prepare(const std::string& path) {
        if (state_.load() != State::kIdle) return false;
        if (!demuxer_.Open(path)) {
            listener_.NotifyError(-1, "open failed");
            return false;
        }
        if (!decoder_.Open(demuxer_.video_codecpar())) { // 裁剪漏 decoder 在这暴露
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
        // ① 确认播放器已经完成准备
        if (state_.load() != State::kPrepared) {
            LOGE("Start: wrong state");
            return false;
        }

        // ② 清除停止标志
        stop_requested_ = false;
        paused_ = false;

        // ③ 启动解封装线程
        demuxer_.Start();

        // ④ 启动解码线程
        decoder_.Start(&demuxer_.video_packet_queue());

        // ⑤ 启动渲染线程
        render_thread_ = std::thread(&PlayerCore::RenderLoop,this);//创建一个线程，让它在当前 PlayerCore 对象上执行 RenderLoop()
        // 为什么要传 this？因为 RenderLoop() 是一个非静态成员函数。

        // ⑥ 更新播放器状态
        state_ = State::kPlaying;

        return true;
    }

    void PlayerCore::RenderLoop() {
        bool first_frame_rendered = false;
        while (!stop_requested_) {
            if (paused_.load()) {
                std::unique_lock<std::mutex> lock(pause_mtx_);
                pause_cv_.wait(lock,[this] {
                        return !paused_.load() || stop_requested_.load();
                    }
                );
                continue;
            }

            auto opt = decoder_.frame_queue().pop();
            if (!opt) {
                break;
            }

            AVFrame* frame = *opt;

            bool success = renderer_.RenderFrame(frame);

            if (success && !first_frame_rendered) {
                first_frame_rendered = true;

                LOGD(
                        "FIRST FRAME RENDERED: %dx%d pts=%lld",
                        frame->width,
                        frame->height,
                        static_cast<long long>(frame->pts)
                );
            }
            av_frame_free(&frame);

            usleep(static_cast<useconds_t>(frame_interval_us_));
        }
    }

    void PlayerCore::Pause() {
        if (state_.load() != State::kPlaying) {
            return;
        }

        paused_.store(true);
        state_.store(State::kPaused);
    }

    void PlayerCore::Resume() {
        if (state_.load() != State::kPaused) {
            return;
        }

        paused_.store(false);
        pause_cv_.notify_all();
        state_.store(State::kPlaying);
    }

}
