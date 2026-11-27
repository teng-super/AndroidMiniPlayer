//
// Created by 张思腾 on 2026/11/27.
//

#pragma once

#include <cstdint>
#include <android/native_window.h>

extern "C" {
#include <libavutil/frame.h>
}

namespace mp {

    // 视频渲染器的公共接口
    // CPU 渲染器与 GPU 渲染器都需要实现这些函数
    class IVideoRenderer {
    public:

        // 虚析构函数：
        // 通过基类指针销毁子类时，
        // 保证正确调用子类的析构函数。
        virtual ~IVideoRenderer() = default;


        // =====================================
        // 任意线程可以调用的接口
        // =====================================

        // 发布窗口切换请求，并接管传入的窗口引用。
        // nullptr 表示解除当前窗口绑定。
        // 返回请求编号。
        virtual uint64_t QueueWindow(// 告诉别人要干什么
                ANativeWindow* window
        ) = 0;

        // 等待指定编号的窗口请求处理完成。
        virtual void WaitWindowApplied(
                uint64_t ticket
        ) = 0;

        // 是否存在尚未被取走的窗口请求。
        virtual bool HasPendingWindow() const = 0;

        // 是否开启灰度滤镜。
        virtual void SetGrayscale(bool on) = 0;


        // =====================================
        // 只能由渲染线程调用的接口
        // =====================================

        // 渲染线程启动时调用。
        virtual void OnRenderThreadStart() = 0;//纯虚函数

        // 处理尚未执行的窗口切换请求。
        virtual void ApplyPendingWindow() = 0;//真正去干

        // 渲染一帧视频。
        virtual bool RenderFrame(
                const AVFrame* frame
        ) = 0;

        // 渲染线程退出前调用。
        virtual void OnRenderThreadExit() = 0;
    };

}