#include<jni.h>
#include <cstdio>
#include "core/include/log.h"
#include "core/include/ffmpeg_error.h"
#include <android/native_window_jni.h>
#include <string>
#include "player_core.h"
#include <memory>
#include <mutex>
#include <unordered_map>
#include <limits>

extern "C" {
#include <libavutil/avutil.h>
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libswscale/swscale.h>
#include <libswresample/swresample.h>
}

extern "C"
JNIEXPORT jstring JNICALL
Java_com_example_androidminiplayer_MainActivity_nativeFFmpegBanner(
        JNIEnv* env,
        jobject thiz
) {
    char buffer[256];

    std::snprintf(
            buffer,
            sizeof(buffer),
            "FFmpeg %s | format=%u codec=%u util=%u scale=%u resample=%u",
            av_version_info(),
            avformat_version(),
            avcodec_version(),
            avutil_version(),
            swscale_version(),
            swresample_version()
    );

    LOGD("FFmpeg JNI banner invoked: %s", av_version_info());
    return env->NewStringUTF(buffer);
}
namespace {

    JavaVM* g_vm = nullptr;
    std::mutex g_core_mu;

    std::unordered_map< jlong,std::shared_ptr<mp::PlayerCore> > g_cores;

    jlong g_next_handle = 1;
    std::shared_ptr<mp::PlayerCore> ToCore(jlong handle) {

        std::lock_guard<std::mutex> lock(g_core_mu);

        auto it = g_cores.find(handle);
        if (it == g_cores.end()) {
            return nullptr;
        }

        return it->second;//哈希表的值，让引用计数加一
    }

    // ② 取出并注销播放器（新增在这里）
    std::shared_ptr<mp::PlayerCore> TakeCore(jlong handle) {

        std::lock_guard<std::mutex> lock(g_core_mu);

        auto it = g_cores.find(handle);
        if (it == g_cores.end()) {
            return nullptr;
        }
        auto core = it->second;
        g_cores.erase(it);

        return core;
    }

    jlong NativeCreate(
            JNIEnv* env,
            jobject /*thiz*/,
            jobject jlistener,
            jboolean use_gl
    ){

        // ① 获取 Listener 对象的运行时类
        jclass cls = env->GetObjectClass(jlistener);
        if (!cls) {
            return 0;
        }
        // ② 查找 Kotlin 回调方法
        jmethodID onPrepared = env->GetMethodID(
                cls,
                "onPrepared",
                "(II)V"
        );
        jmethodID onCompleted = env->GetMethodID(
                cls,
                "onCompleted",
                "()V"
        );
        jmethodID onError = env->GetMethodID(
                cls,
                "onError",
                "(ILjava/lang/String;)V"
        );

        env->DeleteLocalRef(cls);

        if (!onPrepared || !onCompleted || !onError) {
            LOGE("NativeCreate: listener method missing");
            return 0;
        }

        // ③ 创建跨线程使用的全局引用
        jobject globalListener = env->NewGlobalRef(jlistener);
        //需要长期保存甚至跨线程

        if (!globalListener) {
            LOGE("NativeCreate: NewGlobalRef failed");
            return 0;
        }

        // ④ 组装 JavaListener
        mp::JavaListener listener;

        listener.vm = g_vm;
        listener.obj = globalListener;
        listener.on_prepared = onPrepared;
        listener.on_completed = onCompleted;
        listener.on_error = onError;

        std::shared_ptr<mp::PlayerCore> core;

        try {

            core = std::make_shared<mp::PlayerCore>(
                    listener,
                    use_gl == JNI_TRUE
            );

        }
        catch (...) {

            env->DeleteGlobalRef(globalListener);

            LOGE("PlayerCore creation failed");

            return 0;
        }

        try {

            std::lock_guard<std::mutex> lock(g_core_mu);

            if (g_next_handle ==
                    std::numeric_limits<jlong>::max()) {
                return 0;
            }

            const jlong handle = g_next_handle++;

            g_cores.emplace(handle, core);//哈希表内插值

            return handle;

        } catch (...) {

            LOGE("PlayerCore registration failed");

            return 0;
        }

    }

    jboolean NativePrepare(JNIEnv* env,jobject,jlong handle,jstring jpath) {
        auto core = ToCore(handle);

        if (!core || !jpath) {
            return JNI_FALSE;
        }

        const char* path = env->GetStringUTFChars(jpath,nullptr);

        if (!path) {
            return JNI_FALSE;
        }

        bool ok = core->Prepare(path);

        env->ReleaseStringUTFChars(jpath, path);

        return ok ? JNI_TRUE : JNI_FALSE;
    }

    jboolean NativeStart(JNIEnv*,jobject , jlong handle ,  jboolean start_paused) {
        auto core = ToCore(handle);

        return (core && core->Start(start_paused == JNI_TRUE))
                ? JNI_TRUE
                : JNI_FALSE;
    }

    jboolean NativeSeek( JNIEnv* , jobject , jlong handle , jdouble target_seconds) {
        auto core = ToCore(handle);

        if (!core) {
            return JNI_FALSE;
        }

        return core->Seek(target_seconds)
                ? JNI_TRUE
                : JNI_FALSE;
    }

    jdouble NativeDuration(JNIEnv* , jobject , jlong handle) {
        auto core = ToCore(handle);

        if (!core) {
            return 0.0;
        }

        return core->DurationSeconds();
    }

    void NativePause(JNIEnv*, jobject, jlong handle) {
        if (auto core = ToCore(handle)) {
            core->Pause();
        }
    }

    void NativeResume(JNIEnv*, jobject, jlong handle) {
        if (auto core = ToCore(handle)) {
            core->Resume();
        }
    }

    void NativeStop(JNIEnv*, jobject, jlong handle) {
        if (auto core = ToCore(handle)) {
            core->Stop();
        }
    }
    void NativeSetSurface(
            JNIEnv* env,
            jobject,
            jlong handle,
            jobject jsurface
    ) {
        auto core = ToCore(handle);

        if (!core) {
            return;
        }

        ANativeWindow* window = jsurface
                ? ANativeWindow_fromSurface(env, jsurface)
                : nullptr;

        core->SetWindow(window);
    }

void NativeSetGrayscale(
        JNIEnv* env,
        jobject thiz,
        jlong handle,
        jboolean on
) {

    auto core = ToCore(handle);

    if (core) {

        core->SetGrayscale(on == JNI_TRUE);
    }
}

    void NativeRelease(JNIEnv* env,jobject,jlong handle) {
        auto core = TakeCore(handle);

        if (!core) {
            return;
        }

        // 停止并等待工作线程退出
        core->Stop();
        // 解绑 Android 窗口
        core->SetWindow(nullptr);
        // 删除 JNI 全局引用
        core->ReleaseListener(env);

    }

    jint NativeAudioSampleRate(JNIEnv* env , jobject , jlong handle) {
        auto core = ToCore(handle);

        if (!core) {
            return 0;
        }

        return core->AudioSampleRate();
    }

    jint NativeAudioPull(
            JNIEnv* env , jobject,
            jlong handle , jobject buffer , jint maxBytes
    ) {

        auto core = ToCore(handle);//查表返回shared_ptr的引用

        if (!core || !buffer || maxBytes < 0 || maxBytes % 4 != 0) {
            return -1;
        }

        // 获取 DirectByteBuffer 的容量
        jlong capacity = env->GetDirectBufferCapacity(buffer);

        if (capacity < 0 || maxBytes > capacity) {
            return -1;
        }

        // 获取 DirectByteBuffer 的内存地址
        auto* dst = static_cast<uint8_t*>( env->GetDirectBufferAddress(buffer) );

        if (!dst) {
            return -1;
        }

        return core->AudioPull(dst, maxBytes);
    }

    void NativeAudioSetPlayedFrames( JNIEnv* env , jobject,jlong handle,jlong frames) {

        auto core = ToCore(handle);

        if (!core || frames < 0) {
            return;
        }

        core->AudioSetPlayedFrames(
                static_cast<int64_t>(frames)
        );
    }

    jdouble NativeCurrentPosition(JNIEnv*, jobject, jlong handle) {
        auto core = ToCore(handle);
        if (!core) return 0.0;
        return core->CurrentPositionSeconds();
    }

    //重中之重，动态注册表（但是原理比较简单）
    const JNINativeMethod kMethods[] = {
            {
                    "nativeCreate",
                    "(Lcom/example/androidminiplayer/MiniPlayer$Listener;Z)J",
                    (void *) NativeCreate
            },
            {
                    "nativePrepare",
                    "(JLjava/lang/String;)Z",
                    (void *) NativePrepare
            },
            {
                    "nativeStart",
                    "(JZ)Z",
                    (void *) NativeStart
            },
            {
                    "nativePause",
                    "(J)V",
                    (void *) NativePause
            },
            {
                    "nativeResume",
                    "(J)V",
                    (void *) NativeResume
            },
            {
                    "nativeStop",
                    "(J)V",
                    (void *) NativeStop
            },
            {
                    "nativeSetSurface",
                    "(JLandroid/view/Surface;)V",
                    (void *) NativeSetSurface
            },
            {
                    "nativeSetGrayscale",
                    "(JZ)V",
                    (void *) NativeSetGrayscale
            },
            {
                    "nativeRelease",
                    "(J)V",
                    (void *) NativeRelease
            },
            {
                "nativeAudioSampleRate",
                        "(J)I",
                        (void *) NativeAudioSampleRate
            },
            {
                "nativeAudioPull",
                        "(JLjava/nio/ByteBuffer;I)I",
                        (void *) NativeAudioPull
            },
            {
                "nativeAudioSetPlayedFrames",
                        "(JJ)V",
                        (void *) NativeAudioSetPlayedFrames
            },
            {
                "nativeSeek",
                        "(JD)Z",
                        (void*) NativeSeek
            },
            {
                "nativeDuration",
                        "(J)D",
                        (void*) NativeDuration
            },
            {
                    "nativeCurrentPosition",
                    "(J)D",
                    (void*) NativeCurrentPosition
            },
    };
} // namespace

//当 JVM 执行：System.loadLibrary("player")
//时，系统加载的是：libplayer.so，加载过程中会调用：JNI_OnLoad()
extern "C"
JNIEXPORT jint JNICALL
JNI_OnLoad(JavaVM* vm, void*) {
    g_vm = vm;
    JNIEnv* env = nullptr;//指向JNI函数函数表的指针

    if (vm->GetEnv(
            reinterpret_cast<void**>(&env),
            JNI_VERSION_1_6
    ) != JNI_OK) {
        return JNI_ERR;
    }

    jclass cls = env->FindClass(
            "com/example/androidminiplayer/MiniPlayer"
    );

    if (!cls) {
        return JNI_ERR;
    }

    const jint count = static_cast<jint>(
            sizeof(kMethods) / sizeof(kMethods[0])
    );

    if (env->RegisterNatives(
            cls,
            kMethods,
            count
    ) != JNI_OK) {

        env->DeleteLocalRef(cls);
        return JNI_ERR;
    }

    env->DeleteLocalRef(cls);

    LOGD("MiniPlayer JNI registered successfully");

    return JNI_VERSION_1_6;
}
