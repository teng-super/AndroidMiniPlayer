//
// Created by 张思腾 on 2026/12/2.
//

#include "bounded_pcm_buffer.h"

namespace mp {

    bool BoundedPcmBuffer::Write(
            const std::uint8_t* src,//外部 PCM 数据的起始地址
            std::size_t bytes,//本次需要写入多少字节
            double pts,//这批 PCM 第一个采样帧的媒体时间（很关键）
            std::uint64_t generation//	这批 PCM 属于哪一轮播放
    ) {
        // 1. 参数校验

        if ((!src && bytes) ||
                bytes % 4 ||
                !std::isfinite(pts)) {

            return false;
        }

        std::size_t done = 0;//本次写入多少

        std::unique_lock<std::mutex> lk(mu_);

        // 2. 可能需要分多次写入

        while (done < bytes) {

            // 等待可写空间、关闭或换代

            writable_.wait(lk, [&] {

                return closed_ ||
                        generation != generation_ ||
                        used_ < capacity_;
            });//返回1直接不等了往下走，0抛出锁如何等到唤醒或者满足

            if (closed_ ||
                    generation != generation_) {

                return false;
            }

            // 3. 本轮能写入多少字节

            const auto n = std::min(
                    bytes - done,//表示还有多少数据没有写完。
                    capacity_ - used_//还可以写入多少
            );

            // 4. 计算环形缓冲区写入位置

            const auto end =
                    (begin_ + used_) % capacity_;

            // 5. 能在物理尾部写多少字节
            //就是双端队列的后面那一快，多的要写道前面去
            const auto first = std::min(
                    n,
                    capacity_ - end
            );

            // 6. 保存本次 PCM 对应的时间戳

            spans_.push_back({
                n,
                pts + static_cast<double>(done / 4)/ rate_
            });

            //memcpy(目标地址, 源地址, 字节数);
            // 7. 第一段：写入物理尾部

            std::memcpy(
                    data_.data() + end,
                    src + done,
                    first
            );

            // 8. 第二段：绕回物理头部

            std::memcpy(
                    data_.data(),
                    src + done + first,
                    n - first
            );

            // 9. 更新状态

            used_ += n;

            done += n;
        }

        return true;
    }

    BoundedPcmBuffer::ReadResult BoundedPcmBuffer::Read(
            std::uint8_t* dst,//指向调用者提供的输出缓冲区
            std::size_t max_bytes//读取多少比特
    ) {

        if (!dst || max_bytes % 4) {
            return {};
        }

        std::lock_guard<std::mutex> lk(mu_);

        // 1. 计算本次能读取的数据量

        ReadResult result{

                std::min(max_bytes, used_),

                spans_.empty()
                        ? 0
                        : spans_.front().pts,

                generation_
        };

        if (!result.bytes) {

            return result;
        }

        // 2. 计算第一段连续数据

        const auto first = std::min(
                result.bytes,
                capacity_ - begin_
        );

        // 3. 读取物理尾部

        std::memcpy(
                dst,
                data_.data() + begin_,
                first
        );

        // 4. 读取绕回头部的剩余数据

        std::memcpy(
                dst + first,
                data_.data(),
                result.bytes - first
        );

        // 5. 更新环形缓冲区

        begin_ = (begin_ + result.bytes) % capacity_;

        used_ -= result.bytes;

        // 6. 同步消费 PTS 元数据

        auto consume = result.bytes;

        while (consume) {

            auto& span = spans_.front();

            const auto n = std::min(
                    consume,
                    span.bytes
            );

            span.bytes -= n;

            span.pts +=
                    static_cast<double>(n / 4) / rate_;

            consume -= n;

            if (!span.bytes) {

                spans_.pop_front();
            }
        }

        // 7. 唤醒等待空间的生产者

        writable_.notify_one();

        return result;
    }

    void BoundedPcmBuffer::Close() {

        std::lock_guard<std::mutex> lk(mu_);

        closed_ = true;

        writable_.notify_all();
    }

    void BoundedPcmBuffer::DiscardAfterJoin() {

        std::lock_guard<std::mutex> lk(mu_);

        if (!closed_) {

            throw std::logic_error(
                    "discard requires completed stop barrier"
            );
        }

        begin_ = 0;
        used_ = 0;
        spans_.clear();
    }

    void BoundedPcmBuffer::ResetAfterJoin(
            std::uint64_t next_generation
    ) {

        std::lock_guard<std::mutex> lk(mu_);

        if (!closed_ ||
                next_generation <= generation_) {

            throw std::logic_error(
                    "reset requires closed buffer and new generation"
            );
        }

        begin_ = 0;
        used_ = 0;
        spans_.clear();

        generation_ = next_generation;

        closed_ = false;

        writable_.notify_all();
    }

} // namespace mp