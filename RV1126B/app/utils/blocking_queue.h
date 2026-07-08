#ifndef _BLOCKING_QUEUE_H_
#define _BLOCKING_QUEUE_H_
#include <queue>
#include <mutex>
#include <condition_variable>
#include <optional>


template<typename T>
class BlockingQueue {
public:
    void push(const T& item) {
        {
            std::lock_guard<std::mutex> lock(mtx_);
            queue_.push(item);
        }
        cv_.notify_one();  // 通知等待的线程
    }
    
    T pop() {  // 阻塞直到有消息
        std::unique_lock<std::mutex> lock(mtx_);
        cv_.wait(lock, [this] { return !queue_.empty(); });
        T item = queue_.front();
        queue_.pop();
        return item;
    }

    std::optional<T> pop_for(std::chrono::milliseconds timeout) {
        std::unique_lock<std::mutex> lock(mtx_);
        if (cv_.wait_for(lock, timeout, [this] { return !queue_.empty(); })) {
            T item = queue_.front();
            queue_.pop();
            return item;
        }
        return std::nullopt;
    }
    
private:
    std::queue<T> queue_;
    std::mutex mtx_;
    std::condition_variable cv_;
};

#endif