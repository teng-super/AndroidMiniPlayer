//
// Created by 张思腾 on 2026/12/2.
//

#pragma once

#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <mutex>
#include <stdexcept>
#include <vector>

namespace mp {

    class BoundedPcmBuffer {
    public:

        struct ReadResult {

            std::size_t bytes = 0;

            double pts = 0;//这一批数据的首个数据的时间戳

            std::uint64_t generation = 0;
        };

        BoundedPcmBuffer(
                std::size_t capacity_frames,
                int rate
        )
                : rate_(rate),
                  capacity_(CheckedCapacity(capacity_frames)),
                  data_(capacity_) {

            if (rate <= 0) {

                throw std::invalid_argument(
                        "sample rate must be positive"
                );
            }
        }

        BoundedPcmBuffer(const BoundedPcmBuffer&) = delete;

        BoundedPcmBuffer& operator=(
                const BoundedPcmBuffer&
        ) = delete;

        bool Write(
                const std::uint8_t* src,
                std::size_t bytes,
                double pts,
                std::uint64_t generation
        );

        ReadResult Read(
                std::uint8_t* dst,
                std::size_t max_bytes
        );

        void Close();

        void DiscardAfterJoin();

        void ResetAfterJoin(
                std::uint64_t next_generation
        );

        std::uint64_t generation() const {

            std::lock_guard<std::mutex> lk(mu_);

            return generation_;
        }

        std::size_t frames() const {

            std::lock_guard<std::mutex> lk(mu_);

            return used_ / 4;
        }

    private:

        static std::size_t CheckedCapacity(
                std::size_t frames
        ) {

            if (!frames || frames > 1024 * 1024) {

                throw std::invalid_argument(
                        "invalid PCM capacity"
                );
            }

            return frames * 4;
        }

        struct Span {

            std::size_t bytes;//这一段有几个比特数据

            double pts;//第一个比特对应的pts是多少
        };

        int rate_;//采样率

        std::size_t capacity_;

        std::size_t begin_ = 0;

        std::size_t used_ = 0;

        std::vector<std::uint8_t> data_;//实际用于存储 PCM 的数组

        std::deque<Span> spans_;

        mutable std::mutex mu_;

        std::condition_variable writable_;

        bool closed_ = false;

        std::uint64_t generation_ = 1;
    };

} // namespace mp
