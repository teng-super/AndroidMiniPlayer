//
// Created by 张思腾 on 2026/11/13.
//
#include "player_core.h"
#include <chrono>  // 可中断的帧间隔等待
#include "core/include/ffmpeg_error.h"
#include "core/include/log.h"
#include "video_renderer.h"
#include "gl/gl_video_renderer.h"
#include <utility>
#include <algorithm>
#include <cmath>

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
    PlayerCore::PlayerCore(
            JavaListener listener,
            bool use_gl
    ) : listener_(listener) {

        if (use_gl) {

            renderer_ =
                    std::make_unique<GlVideoRenderer>();

        } else {

            renderer_ =
                    std::make_unique<VideoRenderer>();

        }
    }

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

    void PlayerCore::SetWindow(ANativeWindow* window) {

        // 接管 JNI 传来的 acquired 引用
        OwnedWindow incoming;

        if (window) {

            incoming = OwnedWindow(
                    window,
                    [](ANativeWindow* p) {
                        ANativeWindow_release(p);
                    }
            );
        }//用传进来的window（surface）和释放函数做一个删除器


        OwnedWindow old_window;
        uint64_t ticket = 0;

        {
            std::lock_guard<std::mutex> lock(window_mu_);

            // 1. 暂时保存旧窗口
            old_window = std::move(core_window_);

            // 2. PlayerCore 持有新窗口
            core_window_ = std::move(incoming);

            // 3. 为渲染器获取独立的一份窗口引用
            if (core_window_) {
                ANativeWindow_acquire(core_window_.get());
            }
            //将传入的 ANativeWindow 底层对象的引用计数（Reference Count）加 1。

            // 4. 发布窗口请求
            ticket = renderer_->QueueWindow( core_window_.get() );
            //Renderer 接管新增的引用，并将它放入自己的 WindowRef 中
        }

        // 5. 唤醒渲染线程
        control_pulse_.Notify();


        // 6. 等待窗口请求完成
        renderer_->WaitWindowApplied(ticket);


        // 7. 释放旧窗口引用
        old_window.reset();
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
        video_time_base_ = demuxer_.video_time_base();

        // ===== A4 音频模块初始化 =====

        has_audio_ = demuxer_.has_audio();

        // 1. 初始化音频解码器

        if (has_audio_) {
            if (!audio_decoder_.Open(
                    demuxer_.audio_codecpar(),
                    demuxer_.audio_time_base()
            )) {
                state_.store(State::kError);
                listener_.NotifyError(
                        -5,
                        "audio decoder open failed"
                );
                return false;
            }

            // 2. 初始化音频管线

            if (!audio_pipeline_.Open(
                    &audio_decoder_,
                    std::make_unique<AudioTrackOutput>(),
                    demuxer_.audio_time_base(),
                    0.0
            )) {
                state_.store(State::kError);
                listener_.NotifyError(
                        -6,
                        "audio pipeline open failed"
                );
                return false;
            }

            audio_clock_.Bind(&audio_pipeline_);

            LOGD("Audio pipeline prepared");
        } else {
            LOGD("Video-only playback");
        }

        AVRational fr = demuxer_.video_frame_rate();
        if (fr.num > 0 && fr.den > 0)//分子分母表示帧率
            frame_interval_us_ = static_cast<int64_t>(1000000.0 * fr.den / fr.num);
        LOGD("prepared: %dx%d pix_fmt=%d interval=%lld us",
                decoder_.width(), decoder_.height(),
                static_cast<int>(decoder_.pixelformat()),
                static_cast<long long>(frame_interval_us_));
        current_position_seconds_.store(0.0, std::memory_order_relaxed);//写入当前时间
        state_.store(State::kPrepared);
        listener_.NotifyPrepared(decoder_.width(), decoder_.height());
        return true;
    }

    bool PlayerCore::Start(bool start_paused) {

        if (state_.load() != State::kPrepared) {

            LOGE("Start: wrong state");

            return false;
        }

        return StartData(start_paused);

    }

    bool PlayerCore::StartData(bool start_paused) {

        stop_requested_.store(false);

        {
            std::lock_guard<std::mutex> lock(pause_mtx_);

            paused_.store(start_paused);
        }

        try {

            // 1. 启动音频管线
            if (has_audio_) {

                if (!audio_pipeline_.Start()) {
                    return FailData(
                            -7, "audio pipeline start failed"
                    );
                }

                if (!audio_decoder_.Start(demuxer_)) {
                    return FailData(
                            -8, "audio decoder start failed"
                    );
                }
            }

            // 2. 启动视频解码器
            if (!decoder_.Start(
                    &demuxer_.video_packet_queue()
            )) {
                return FailData(
                        -4, "video decoder start failed"
                );
            }

            // 3. 为新的 Render 线程发布窗口
            QueueCurrentWindow();

            // 4. 启动视频渲染线程
            render_thread_ = std::thread(
                    &PlayerCore::RenderLoop,
                    this
            );

            // 5. 最后启动解封装器
            if (!demuxer_.Start(has_audio_)) {
                return FailData(
                        -3, "demux thread start failed"
                );
            }

            // 6. 根据启动意图设置播放器状态
            state_.store(
                    start_paused
                            ? State::kPaused
                            : State::kPlaying
            );

        } catch (...) {

            return FailData(
                    -9, "player thread creation failed"
            );
        }

        return true;
    }

    void PlayerCore::RenderLoop() {

        using Clock = ControlPulse::Clock;

        bool first_frame_rendered = false;

        const auto interval = std::chrono::microseconds(
                frame_interval_us_ > 0 ? frame_interval_us_ : 1
        );

        // 空队列轮询间隔
        const auto poll_interval = std::chrono::milliseconds(5);

        // 1. 初始化渲染器
        renderer_->OnRenderThreadStart();

        // 下一帧允许播放的时间
        auto next_frame_time = Clock::now();

        // ★ 当前等待处理的视频帧
        AVFramePtr frame;

        while (!stop_requested_.load()) {

            // 2. 记录当前控制事件序号
            const auto before = control_pulse_.Snapshot();

            // 3. 优先处理窗口切换请求
            renderer_->ApplyPendingWindow();

            // 4. 检查停止状态
            if (stop_requested_.load()) {
                break;
            }

            // 5. 处理暂停
            if (paused_.load()) {

                next_frame_time = Clock::now();

                control_pulse_.WaitUntil(
                        before,
                        Clock::now() + poll_interval
                );

                continue;//假如暂停的时候息屏可以直接上去解绑了surface
            }

            // 5. 没有待处理帧，才获取新帧
            if (!frame) {

                auto opt = decoder_.frame_queue().try_pop();

                if (!opt) {

                    if (decoder_.frame_queue().ClosedAndEmpty()) {
                        break;
                    }

                    control_pulse_.WaitUntil(
                            before,
                            Clock::now() + poll_interval
                    );

                    continue;
                }

                frame.reset(*opt);
            }

            // 6. 获取视频时间戳
            int64_t ts = frame->best_effort_timestamp;

            if (ts == AV_NOPTS_VALUE) {
                ts = frame->pts;
            }

            // 判断视频时间戳是否有效
            bool valid_video_pts =
                    ts != AV_NOPTS_VALUE &&
                            video_time_base_.num > 0 &&
                            video_time_base_.den > 0;

            // 7. 获取音频主时钟
            auto audio_time = audio_clock_.GetSeconds();

            const bool audio_drained = has_audio_ && audio_pipeline_.Drained();
            if (audio_drained) audio_time.reset();

            const bool audio_clock_valid = audio_time.has_value() && std::isfinite(*audio_time);
            const double video_pts = valid_video_pts ? ts * av_q2d(video_time_base_) : 0.0;

            // 发布当前播放位置，没有音频的话就到下面渲染时候再说
            if (audio_clock_valid) {
                current_position_seconds_.store(*audio_time, std::memory_order_relaxed);
            }

            // 8. 音视频同步
            if (valid_video_pts && audio_clock_valid) {
                SyncDecision decision = sync_.Decide(video_pts, audio_time);

                if (decision.action == SyncAction::kDisplay) {
                    LOGD(
                            "AVSYNC: audio=%.3f video=%.3f diff=%.1fms",
                            *audio_time,
                            video_pts,
                            (video_pts - *audio_time) * 1000.0
                    );
                }//检查具体误差

                // 落后：丢弃当前帧
                if (decision.action == SyncAction::kDrop) {

                    LOGD("SYNC DROP: diff=%.3f",
                            *audio_time - video_pts);

                    frame.reset();

                    continue;
                }

                // 超前：保留当前帧，等待音频追上
                if (decision.action == SyncAction::kWait) {

                    double wait_seconds =
                            std::min(decision.wait_seconds, 0.02);

                    auto duration =
                            std::chrono::duration_cast<Clock::duration>(
                                    std::chrono::duration<double>(
                                            wait_seconds
                                    )
                            );

                    control_pulse_.WaitUntil(
                            before,
                            Clock::now() + duration
                    );

                    continue;
                }

                // Display：继续向下执行
            }

                // 9. 没有有效同步时钟，使用原来的播放节奏
            else {

                if (Clock::now() < next_frame_time) {

                    control_pulse_.WaitUntil(
                            before,
                            next_frame_time
                    );

                    continue;
                }
            }

            // 10. 渲染前再次检查控制状态
            if (stop_requested_.load()) {
                break;
            }

            if (paused_.load()) {
                continue;
            }


            // 11. 正式渲染
            const bool success = renderer_->RenderFrame(frame.get());

            // 没有有效音频时钟时，使用视频帧的PTS作为播放位置
            if (success && valid_video_pts && !audio_clock_valid) {
                current_position_seconds_.store(video_pts, std::memory_order_relaxed);
            }


            // 12. 首帧渲染日志
            if (success && !first_frame_rendered) {

                first_frame_rendered = true;

                LOGD(
                        "FIRST FRAME RENDERED: %dx%d pts=%lld",
                        frame->width,
                        frame->height,
                        static_cast<long long>(frame->pts)
                );
            }

            // 13. 当前帧处理结束
            frame.reset();

            // 为备用节奏控制记录下一帧时间
            next_frame_time = Clock::now() + interval;
        }

        // 释放可能尚未渲染的帧
        frame.reset();

        renderer_->OnRenderThreadExit();

        LOGD("PlayerCore::RenderLoop exiting");
    }

    void PlayerCore::Pause() {

        if (state_.load() != State::kPlaying) {
            return;
        }

        {
            std::lock_guard<std::mutex> lock(pause_mtx_);

            paused_.store(true);

            state_.store(State::kPaused);
        }

        control_pulse_.Notify();
    }

    void PlayerCore::Resume() {

        if (state_.load() != State::kPaused) {
            return;
        }

        {
            std::lock_guard<std::mutex> lock(pause_mtx_);

            paused_.store(false);

            state_.store(State::kPlaying);
        }

        control_pulse_.Notify();
    }

    void PlayerCore::RequestStopData() {

        stop_requested_.store(true);

        control_pulse_.Notify();

        // 所有模块先接收停止请求
        audio_pipeline_.RequestStop();

        audio_decoder_.RequestStop();

        decoder_.RequestStop();

        demuxer_.RequestStop();
    }

    void PlayerCore::JoinData() {

        audio_pipeline_.Join();

        audio_decoder_.Join();

        decoder_.Join();

        demuxer_.Join();

        if (render_thread_.joinable()) {
            render_thread_.join();
        }

        LOGD("All native data threads joined");
    }

    void PlayerCore::Stop() {

        RequestStopData();

        JoinData();

        paused_.store(false);

        state_.store(State::kStopped);
    }

    void PlayerCore::QueueCurrentWindow() {

        std::lock_guard<std::mutex> lock(window_mu_);

        if (core_window_) {
            ANativeWindow_acquire(core_window_.get());//引用计数加1防止被销毁
        }

        renderer_->QueueWindow(core_window_.get());

        control_pulse_.Notify();
    }

    int PlayerCore::AudioPull(
            uint8_t* dst,
            int maxBytes
    ) {

        auto* output = dynamic_cast<AudioTrackOutput*>(
                audio_pipeline_.output()
        );

        if (!output) {
            return -1;
        }

        return output->Pull(dst, maxBytes);
    }

    void PlayerCore::AudioSetPlayedFrames(int64_t frames) {

        auto* output = dynamic_cast<AudioTrackOutput*>(
                audio_pipeline_.output()
        );

        if (output) {
            output->SetPlayedFrames(frames);
        }
    }

    bool PlayerCore::FailData(
            int code,
            const char* message
    ) {
        Stop();

        state_.store(State::kError);

        listener_.NotifyError(code, message);

        return false;
    }

    bool PlayerCore::Seek(double target_seconds) {

        // 1. 检查当前状态
        const auto old_state = state_.load();

        if (old_state != State::kPlaying &&
                old_state != State::kPaused) {

            LOGE("Seek rejected: wrong state");

            return false;
        }

        // 2. 检查目标时间
        const double duration = demuxer_.DurationSeconds();

        if (!std::isfinite(target_seconds) ||
                target_seconds < 0.0 ||
                (duration > 0.0 && target_seconds > duration)) {

            LOGE("Seek rejected: invalid target");

            return false;
        }

        // 3. 保存用户原来的暂停意图
        const bool was_paused =
                old_state == State::kPaused;

        state_.store(State::kSeeking);

        LOGD("SEEK BEGIN: target=%.3f paused=%d",
                target_seconds, static_cast<int>(was_paused));

        try {

            // 4. 停止所有 Native 数据线程
            RequestStopData();

            JoinData();

            // =====================================
            // Seek Barrier：旧 Native 线程全部退出
            // =====================================

            // 5. FFmpeg 定位
            if (!demuxer_.SeekAfterJoin(target_seconds)) {

                return FailData(-20, "seek failed");
            }

            // 6. 清理并重置 PacketQueue
            if (!demuxer_.ResetAfterJoin()) {

                return FailData(-21, "demux reset failed");
            }

            // 7. 刷新视频解码器
            if (!decoder_.ResetAfterJoin()) {

                return FailData(-22, "video decoder reset failed");
            }

            // 8. 重置音频链路
            if (has_audio_) {

                if (!audio_decoder_.ResetAfterJoin()) {

                    return FailData(
                            -23, "audio decoder reset failed"
                    );
                }

                if (!audio_pipeline_.ResetAfterJoin(
                        target_seconds
                )) {

                    return FailData(
                            -24, "audio pipeline reset failed"
                    );
                }
            }

            // 更新新一轮播放的临时位置
            current_position_seconds_.store(target_seconds, std::memory_order_relaxed);

            // 9. 启动新一轮播放
            if (!StartData(was_paused)) {

                return false;
            }

        } catch (...) {

            return FailData(-25, "seek exception");
        }

        LOGD("SEEK END: target=%.3f", target_seconds);

        return true;
    }

    double PlayerCore::DurationSeconds() const {
        return demuxer_.DurationSeconds();
    }

    double PlayerCore::CurrentPositionSeconds() const {
        return current_position_seconds_.load(std::memory_order_relaxed);
    }

} // namespace mp
