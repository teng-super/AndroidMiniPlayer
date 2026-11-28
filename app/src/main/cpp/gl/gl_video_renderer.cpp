//
// Created by 张思腾 on 2026/11/28.
//
#include "gl_video_renderer.h"
#include "log.h"
#include <utility>
#include <exception>


namespace mp {

    GlVideoRenderer::~GlVideoRenderer() = default;

    uint64_t GlVideoRenderer::QueueWindow(
            ANativeWindow* window
    ) {

        std::lock_guard<std::mutex> lock(mtx_);

        // 生成新的请求编号
        ++issued_;

        // 将新请求存入邮箱
        pending_ = Request{
                issued_,
                WindowRef(window)
        };

        // 返回本次请求的编号
        return issued_;
    }

    bool GlVideoRenderer::HasPendingWindow() const {

        std::lock_guard<std::mutex> lock(mtx_);

        return pending_.has_value();//读取optional的函数，表示还没取走的请求
    }

    void GlVideoRenderer::WaitWindowApplied(uint64_t ticket) {

        std::unique_lock<std::mutex> lock(mtx_);

        applied_cv_.wait(lock, [this, ticket] {

            return !active_ || completed_ >= ticket;

        });
    }

    void GlVideoRenderer::OnRenderThreadStart() {

        // 1. 宣告渲染线程进入活动生命周期
        {
            std::lock_guard<std::mutex> lock(mtx_);

            active_ = true;
        }

        // 2. 初始化 EGL 环境
        if (!egl_.Init()) {

            LOGE("[GlRenderer] EGL init failed");
        }

        // 3. 处理线程启动之前收到的窗口请求
        ApplyPendingWindow();
    }

    void GlVideoRenderer::ApplyPendingWindow() {

        // =====================================
        // 1. Take：从邮箱中取走请求
        // =====================================

        std::optional<Request> request;

        {
            std::lock_guard<std::mutex> lock(mtx_);

            if (!pending_.has_value()) {
                return;
            }

            request = std::move(pending_);

            pending_.reset();
        }


        // =====================================
        // 2. Apply：执行窗口交接
        // =====================================

        // 趁旧 Context 仍然 current，释放 GL 资源
        program_.Release();

        // 销毁旧 EGLSurface
        if (!egl_.DestroyWindowSurface()) {

            LOGE("[GlRenderer] destroy surface failed");

            // 尚未安全解绑，不能确认请求完成。
            // 如果没有更新的请求，将本次请求放回邮箱。
            std::lock_guard<std::mutex> lock(mtx_);

            if (!pending_.has_value()) {
                pending_ = std::move(request);
            }

            return;
        }


        // 如果请求携带新窗口，就进行绑定
        if (request->window) {

            if (!egl_.CreateWindowSurface(
                    request->window.get())) {

                LOGE("[GlRenderer] create surface failed");

            } else {

                // 此时 Context 已经 current
                if (!program_.Init()) {

                    LOGE("[GlRenderer] YuvProgram init failed");
                }
            }
        }


        // 释放本次请求持有的窗口引用
        request->window.reset();


        // =====================================
        // 3. Ack：确认请求已处理
        // =====================================

        {
            std::lock_guard<std::mutex> lock(mtx_);

            completed_ = request->id;
        }

        applied_cv_.notify_all();
    }

    bool GlVideoRenderer::RenderFrame(const AVFrame* frame) {

        // 1. 优先处理窗口变更请求
        ApplyPendingWindow();

        // 2. 检查渲染环境是否准备就绪
        if (!egl_.has_surface() || !program_.ready()) {
            return false;
        }

        // 3. 同步灰度滤镜状态
        program_.SetGrayscale(grayscale_.load());

        // 4. 获取绘制目标的尺寸
        int width = egl_.surface_width();
        int height = egl_.surface_height();

        // 5. 绘制视频帧
        if (!program_.Draw(frame, width, height)) {
            return false;
        }

        // 6. 提交绘制结果
        return egl_.SwapBuffers();
    }

    void GlVideoRenderer::OnRenderThreadExit() {

        // 1. 在 Context 仍然 current 时释放 GL 资源
        program_.Release();

        // 2. 释放整个 EGL 环境
        if (!egl_.Release()) {

            LOGE("[GlRenderer] EGL cleanup failed");

            // 教学阶段采用 fail-fast 策略。
            // 不允许在清理失败时假报窗口已安全释放。
            std::terminate();//强制崩溃
        }

        // 3. 更新共享状态
        {
            std::lock_guard<std::mutex> lock(mtx_);

            // 清理尚未处理的窗口请求
            pending_.reset();

            // 结束当前生命周期内的请求等待
            completed_ = issued_;

            // 此时渲染线程不再访问窗口
            active_ = false;
        }

        // 4. 唤醒所有等待线程
        applied_cv_.notify_all();
    }

}
