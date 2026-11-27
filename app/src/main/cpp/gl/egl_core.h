//
// Created by 张思腾 on 2026/11/27.
//

#pragma once

#include <EGL/egl.h>
#include <android/native_window.h>

namespace mp {

    // EGL 环境的封装类
    // 所有 EGL 操作统一由渲染线程执行
    class EglCore {
    public:

        EglCore() = default;

        // RAII：对象销毁时释放资源
        ~EglCore() {
            Release();
        }

        // 禁止复制，避免多个对象管理同一套 EGL 资源
        EglCore(const EglCore&) = delete;
        EglCore& operator=(const EglCore&) = delete;

        // 初始化 Display、Config、Context
        bool Init();

        // 创建 EGLSurface，并建立当前线程的绑定关系
        bool CreateWindowSurface(ANativeWindow* win);

        // 销毁 EGLSurface，但保留 Context
        bool DestroyWindowSurface();

        // 提交绘制完成的一帧
        bool SwapBuffers();

        // 释放全部 EGL 资源
        void Release();

        // 判断当前是否持有 EGLSurface
        bool has_surface() const {
            return surface_ != EGL_NO_SURFACE;
        }

        // 查询 EGLSurface 的宽高
        int surface_width() const;
        int surface_height() const;

    private:

        EGLDisplay display_ = EGL_NO_DISPLAY;

        EGLConfig config_ = nullptr;

        EGLContext context_ = EGL_NO_CONTEXT;

        EGLSurface surface_ = EGL_NO_SURFACE;
    };

}
