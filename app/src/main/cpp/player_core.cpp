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
        if (!vm || !obj) return;
        ScopedAttach guard(vm);
        guard.env()->CallVoidMethod(obj, on_prepared, w, h);
        if (guard.env()->ExceptionCheck()) guard.env()->ExceptionClear();//如果检查到错误，
    }

    void JavaListener::NotifyCompleted() {
        if (!vm || !obj) return;
        ScopedAttach guard(vm);
        guard.env()->CallVoidMethod(obj, on_completed);
        if (guard.env()->ExceptionCheck()) guard.env()->ExceptionClear();
    }

    void JavaListener::NotifyError(int code, const std::string& msg) {
        if (!vm || !obj) return;
        ScopedAttach guard(vm);
        jstring jmsg = guard.env()->NewStringUTF(msg.c_str());//这个会产生一个局部引用
        guard.env()->CallVoidMethod(obj, on_error, code, jmsg);
        if (guard.env()->ExceptionCheck()) guard.env()->ExceptionClear();
        guard.env()->DeleteLocalRef(jmsg);//删除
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
                static_cast<int>(decoder_.pixel_format()),
                static_cast<long long>(frame_interval_us_));
        state_.store(State::kPrepared);
        listener_.NotifyPrepared(decoder_.width(), decoder_.height());
        return true;
    }

}
