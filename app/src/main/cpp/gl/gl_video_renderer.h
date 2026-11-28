//
// Created by 张思腾 on 2026/11/28.
//
#pragma once

#include <atomic>
#include <cstdint>
#include <condition_variable>

#include <mutex>
#include <memory>
#include <optional>

#include "i_video_renderer.h"
#include "egl_core.h"
#include "yuv_program.h"

namespace mp {

    class GlVideoRenderer : public IVideoRenderer {

    public:

        GlVideoRenderer() = default;

        ~GlVideoRenderer() override;


        // ========== 任意线程可调用 ==========

        // 发布窗口请求，返回请求编号
        uint64_t QueueWindow(
                ANativeWindow* window
        ) override;

        // 等待指定请求完成
        void WaitWindowApplied(
                uint64_t ticket
        ) override;

        // 判断是否还有待处理请求
        bool HasPendingWindow() const override;

        // 设置灰度滤镜
        void SetGrayscale(bool on) override {
            grayscale_.store(on);
        }


        // ========== 仅渲染线程调用 ==========

        void OnRenderThreadStart() override;

        void ApplyPendingWindow() override;

        bool RenderFrame(
                const AVFrame* frame
        ) override;

        void OnRenderThreadExit() override;


    private:

        // ========== 渲染模块 ==========

        EglCore egl_;

        YuvProgram program_;

        std::atomic<bool> grayscale_{false};


        // ========== 窗口资源管理 ==========

        struct WindowDeleter {

            void operator()(ANativeWindow* window) const {

                if (window) {
                    ANativeWindow_release(window);
                }
            }
        };

        using WindowRef =
                std::unique_ptr<ANativeWindow, WindowDeleter>;


        // ========== 窗口请求 ==========

        struct Request {

            uint64_t id;

            WindowRef window;
        };


        // ========== 线程同步 ==========

        mutable std::mutex mtx_;

        std::condition_variable applied_cv_;


        // 已发布的最新请求编号
        uint64_t issued_ = 0;

        // 已完成的请求编号
        uint64_t completed_ = 0;

        // 尚未取走的请求
        std::optional<Request> pending_;

        // 渲染线程是否处于活动生命周期内
        bool active_ = false;//还没开始用于开始，结束之后用于结束
        //具体见cpp48行处

    };

}