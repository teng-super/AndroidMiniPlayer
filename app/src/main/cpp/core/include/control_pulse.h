//
// Created by 张思腾 on 2026/11/28.
//

#pragma once

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>

namespace mp {

    class ControlPulse {
    public:

        using Clock = std::chrono::steady_clock;

        // 获取当前控制事件序号
        uint64_t Snapshot() const {

            std::lock_guard<std::mutex> lock(mtx_);

            return seq_;
        }


        // 发布一次控制状态变化通知
        void Notify() {

            {
                std::lock_guard<std::mutex> lock(mtx_);

                ++seq_;
            }

            cv_.notify_all();
        }


        // 等待控制状态变化，或者到达指定时间
        void WaitUntil(
                uint64_t before,
                Clock::time_point deadline
        ) {

            std::unique_lock<std::mutex> lock(mtx_);

            cv_.wait_until(lock, deadline, [this, before] {

                return seq_ != before;

            });
        }

    private:

        mutable std::mutex mtx_;

        std::condition_variable cv_;

        uint64_t seq_ = 0;
    };

}
