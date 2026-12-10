#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>

#include <jni.h>

#include "demuxer.h"
#include "video_decoder.h"
#include <memory>
#include "i_video_renderer.h"
#include "control_pulse.h"
#include "audio_decoder.h"
#include "audio_pipeline.h"
#include "audiotrack_output.h"
#include "audio_clock.h"
#include "sync_controller.h"

namespace mp{
    struct JavaListener {
        JavaVM* vm = nullptr;
        jobject obj = nullptr;
        jmethodID on_prepared = nullptr;//视频准备好了
        jmethodID on_completed = nullptr;//视频播放完了
        jmethodID on_error = nullptr;//视频播放出错

        void NotifyPrepared(int w, int h);
        void NotifyCompleted();
        void NotifyError(int code, const std::string& msg);
        void Release(JNIEnv* env); // 删 global ref（必须在持有 env 的线程调）
    };//回调kotlin里面的函数，保存jid，目的是通过这几个函数让c++通知kotlin目前的视频状态

    class PlayerCore{
    public:
        enum class State { kIdle, kPrepared, kPlaying, kPaused, kSeeking,kStopped, kError };
        explicit PlayerCore(
                JavaListener listener,
                bool use_gl = false
        );
        ~PlayerCore(); // = Stop()，RAII 兜底
        PlayerCore(const PlayerCore&) = delete;
        PlayerCore& operator=(const PlayerCore&) = delete;
        bool Prepare(const std::string& path); // demuxer+decoder 就位，回调onPrepared

        bool Start(bool start_paused = false); // 三个线程全部跑起来
        void Pause(); // 渲染线程挂起 → 背压自动停住全流水线
        void Resume();
        void Stop(); // 停线程并 join（可重复调用）

        void SetWindow(ANativeWindow* window);
        void ReleaseListener(JNIEnv* env) { listener_.Release(env); }
        State state() const { return state_.load(); }
        void SetGrayscale(bool on) { renderer_->SetGrayscale(on); }//打开灰度滤镜
        int AudioSampleRate() const { return has_audio_ ? AudioPipeline::kSampleRate : 0; }//判断有没有音轨存在
        // 获取 PCM 数据，返回实际读取的字节数
        int AudioPull(uint8_t* dst, int maxBytes);
        // 更新设备报告的播放进度
        void AudioSetPlayedFrames(int64_t frames);
        //获得总时长
        double DurationSeconds() const;
        //执行seek（由demuxer来）
        bool Seek(double target_seconds);

        double CurrentPositionSeconds() const;


    private:
        void RenderLoop(); // ★ 桌面 main 消费循环的化身（第六章给实现）
        Demuxer demuxer_; // 桌面类，原样
        VideoDecoder decoder_; // 桌面类，原样
        AudioDecoder audio_decoder_;
        AudioPipeline audio_pipeline_;
        SyncController sync_;
        AudioClock audio_clock_;
        std::atomic<double> current_position_seconds_{0.0};

        std::unique_ptr<IVideoRenderer> renderer_;//抽象类，不能直接创建对象

        // PlayerCore 自己持有的窗口引用，防止之后又要让renderer向android申请
        using OwnedWindow = std::shared_ptr<ANativeWindow>;

        std::mutex window_mu_;

        OwnedWindow core_window_;

        //seek相关接口
        bool StartData(bool start_paused);
        void RequestStopData();
        void JoinData();
        void QueueCurrentWindow();
        bool FailData(int code, const char* message);

        /*触发 Seek (拖动进度条)
       │
       ▼
        1. RequestStopData() ──► 发送停止信号
               │
        2. JoinData()        ──► 等待 Demuxer/Decoder 线程彻底退出
               │
        3. [复位操作]        ──► 调用各个模块的 ResetAfterJoin()
               │
        4. QueueCurrentWindow()─► 重新绑定 Native 渲染窗口
               │
        5. StartData(...)    ──► 重新启动数据流水线 (若失败则调用 FailData)*/


// 统一的控制事件通知机制
        ControlPulse control_pulse_;

        JavaListener listener_;
        bool has_audio_ = false;
        std::thread render_thread_;
        std::atomic<State> state_{State::kIdle};
        std::atomic<bool> stop_requested_{false};
        std::mutex pause_mtx_;
        std::atomic<bool> paused_{false};
        int64_t frame_interval_us_ = 33333; // 粗放节奏，Prepare 时按真实帧率算
        AVRational video_time_base_{0, 1};
    };
}