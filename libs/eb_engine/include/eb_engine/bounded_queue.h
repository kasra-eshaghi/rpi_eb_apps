#pragma once

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <utility>

namespace eb {

/// Thread-safe FIFO with a fixed capacity, for handing data from the camera thread to the
/// UI thread. push() never blocks: when the queue is full the OLDEST item is dropped, so a
/// slow consumer sees the newest data and the producer (OpenEB's callback) is never held up.
template <typename T>
class BoundedQueue {
public:
    explicit BoundedQueue(std::size_t capacity) : capacity_(capacity) {
        if (capacity_ == 0) {
            throw std::invalid_argument("BoundedQueue capacity must be at least 1");
        }
    }

    BoundedQueue(const BoundedQueue &)            = delete;
    BoundedQueue &operator=(const BoundedQueue &) = delete;

    /// Adds an item. Never blocks. Returns false if an older item had to be dropped.
    bool push(T item) {
        bool dropped_one = false;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (items_.size() == capacity_) {
                items_.pop_front();
                ++dropped_;
                dropped_one = true;
            }
            items_.push_back(std::move(item));
        }
        not_empty_.notify_one();
        return !dropped_one;
    }

    /// Takes the oldest item, or nothing if the queue is empty. Never blocks.
    std::optional<T> try_pop() {
        std::lock_guard<std::mutex> lock(mutex_);
        return pop_locked();
    }

    /// Takes the oldest item, waiting up to `timeout` for one to arrive.
    std::optional<T> pop_for(std::chrono::milliseconds timeout) {
        std::unique_lock<std::mutex> lock(mutex_);
        not_empty_.wait_for(lock, timeout, [this] { return !items_.empty(); });
        return pop_locked();
    }

    void clear() {
        std::lock_guard<std::mutex> lock(mutex_);
        items_.clear();
    }

    std::size_t size() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return items_.size();
    }

    std::size_t capacity() const {
        return capacity_;
    }

    /// Total number of items dropped because the queue was full.
    std::uint64_t dropped() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return dropped_;
    }

private:
    std::optional<T> pop_locked() {
        if (items_.empty()) {
            return std::nullopt;
        }
        std::optional<T> item(std::move(items_.front()));
        items_.pop_front();
        return item;
    }

    const std::size_t capacity_;
    mutable std::mutex mutex_;
    std::condition_variable not_empty_;
    std::deque<T> items_;
    std::uint64_t dropped_ = 0;
};

} // namespace eb
