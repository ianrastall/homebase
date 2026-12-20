#pragma once

#include <algorithm>
#include <deque>
#include <functional>
#include <future>
#include <thread>

namespace chesscore::detail {

inline unsigned worker_count() noexcept
{
    return std::clamp(std::thread::hardware_concurrency(), 1u, 16u);
}

// Runs batch jobs on worker threads and consumes their results in submission order.
// Request a stop before destroying it while jobs are pending: the destructor waits for them.
template<typename Result>
class OrderedJobs {
public:
    explicit OrderedJobs(std::function<void(Result&&)> consume) : consume_(std::move(consume)) {}

    template<typename Job>
    void submit(Job&& job)
    {
        pending_.push_back(std::async(std::launch::async, std::forward<Job>(job)));
        if (pending_.size() >= limit_) {
            consume_oldest();
        }
    }

    void finish()
    {
        while (!pending_.empty()) {
            consume_oldest();
        }
    }

private:
    void consume_oldest()
    {
        auto result = pending_.front().get();
        pending_.pop_front();
        consume_(std::move(result));
    }

    std::function<void(Result&&)> consume_;
    std::deque<std::future<Result>> pending_;
    std::size_t limit_ = worker_count();
};

}
