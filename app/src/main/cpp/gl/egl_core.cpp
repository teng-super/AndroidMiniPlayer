//
// Created by 张思腾 on 2026/11/27.
//

#include "egl_core.h"
#include "log.h"
#include <log.h>

namespace mp{
    bool EglCore::Init() {
        display_ = eglGetDisplay(EGL_DEFAULT_DISPLAY);//获取默认的 EGL 显示连接。

        if (display_ == EGL_NO_DISPLAY) {
            LOGE("eglGetDisplay failed");
            return false;
        }

        if (!eglInitialize(display_, nullptr, nullptr)) {//初始化这个显示连接，使其能够用于后续 EGL 操作。
            LOGE("eglInitialize failed");
            return false;
        }

        // 2. 描述需要的 EGL 配置
        // 数组采用键值对形式，EGL_NONE 表示结束
        const EGLint config_attribs[] = {

                EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,

                EGL_SURFACE_TYPE, EGL_WINDOW_BIT,

                EGL_RED_SIZE,   8,
                EGL_GREEN_SIZE, 8,
                EGL_BLUE_SIZE,  8,
                EGL_ALPHA_SIZE, 8,

                EGL_NONE
        };

        EGLint num = 0;

        if (!eglChooseConfig(
                display_,//在此display中选择
                config_attribs,
                &config_,
                1,// 最多接收一个配置
                &num
        ) || num < 1) {//选择参数传入配置

            LOGE("eglChooseConfig failed");
            return false;
        }

        const EGLint ctx_attribs[] = {
                EGL_CONTEXT_CLIENT_VERSION, 2,
                EGL_NONE
        };//指定EGL版本号为2

        context_ = eglCreateContext(
                display_,
                config_,
                EGL_NO_CONTEXT,
                ctx_attribs
        );

        if (context_ == EGL_NO_CONTEXT) {

            LOGE("eglCreateContext failed");

            Release();

            return false;
        }

        LOGD("[EglCore] init ok");

    }

    bool EglCore::CreateWindowSurface(ANativeWindow* win) {

        // 确保 EGL 环境已经初始化，窗口有效
        if (display_ == EGL_NO_DISPLAY ||
                context_ == EGL_NO_CONTEXT ||
                win == nullptr) {
            return false;
        }

        // 如果存在旧的 EGLSurface，先进行清理
        if (!DestroyWindowSurface()) {
            return false;
        }

        // 1. 根据 Android 窗口创建 EGLSurface
        surface_ = eglCreateWindowSurface(
                display_,
                config_,
                win,
                nullptr
        );

        if (surface_ == EGL_NO_SURFACE) {
            LOGE("eglCreateWindowSurface failed: 0x%x",
                    eglGetError());

            return false;
        }

        // 2. 建立当前线程的 EGL 绑定关系
        if (!eglMakeCurrent(
                display_,
                surface_,  // 默认绘制目标
                surface_,  // 默认读取目标
                context_   // 当前 GL 工作环境
        )) {

            LOGE("eglMakeCurrent failed: 0x%x",
                    eglGetError());

            DestroyWindowSurface();

            return false;
        }

        return true;
    }

    bool EglCore::DestroyWindowSurface() {

        // 没有 Surface，无需清理
        if (surface_ == EGL_NO_SURFACE) {
            return true;
        }

        // 1. 解除当前线程的 EGL 绑定
        if (!eglMakeCurrent(
                display_,
                EGL_NO_SURFACE,
                EGL_NO_SURFACE,
                EGL_NO_CONTEXT
        )) {

            LOGE("EGL unbind failed: 0x%x", eglGetError());

            return false;
        }

        // 2. 销毁 EGLSurface
        if (!eglDestroySurface(display_, surface_)) {

            LOGE("eglDestroySurface failed: 0x%x", eglGetError());

            return false;
        }

        // 3. 清空成员变量中的句柄
        surface_ = EGL_NO_SURFACE;

        return true;
    }

    bool EglCore::SwapBuffers() {

        if (surface_ == EGL_NO_SURFACE) {
            return false;
        }

        if (!eglSwapBuffers(display_, surface_)) {

            LOGE("eglSwapBuffers failed: 0x%x", eglGetError());

            return false;
        }

        return true;
    }

    int EglCore::surface_width() const {

        EGLint width = 0;

        if (surface_ != EGL_NO_SURFACE) {

            eglQuerySurface(
                    display_,
                    surface_,
                    EGL_WIDTH,
                    &width
            );
        }

        return width;
    }

    int EglCore::surface_height() const {

        EGLint height = 0;

        if (surface_ != EGL_NO_SURFACE) {

            eglQuerySurface(//查询对应数据的函数
                    display_,
                    surface_,
                    EGL_HEIGHT,
                    &height
            );
        }

        return height;
    }

    void EglCore::Release() {

        // 防止重复释放
        if (display_ == EGL_NO_DISPLAY) {
            return;
        }

        // 1. 解绑并销毁 EGLSurface
        if (!DestroyWindowSurface()) {
            return;
        }

        // 2. 销毁 EGLContext
        if (context_ != EGL_NO_CONTEXT) {

            if (!eglDestroyContext(display_, context_)) {

                LOGE("eglDestroyContext failed: 0x%x",
                        eglGetError());

                return;
            }

            context_ = EGL_NO_CONTEXT;
        }

        // 3. 终止 EGL 显示连接
        if (!eglTerminate(display_)) {

            LOGE("eglTerminate failed: 0x%x", eglGetError());

            return;
        }

        display_ = EGL_NO_DISPLAY;

        // Config 不需要单独销毁
        config_ = nullptr;

        LOGD("[EglCore] released");
    }

}