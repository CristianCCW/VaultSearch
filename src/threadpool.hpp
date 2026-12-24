// Fixed-size pool. The calling thread takes part in its own parallelFor, so nested or
// concurrent calls always make progress, even when every worker is busy.
#pragma once
#include <atomic>
#include <condition_variable>
#include <deque>
#include <exception>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace vs {

class ThreadPool {
public:
    // `threads` counts the caller, so ThreadPool(1) starts no workers.
    explicit ThreadPool(unsigned threads) {
        for (unsigned i = 1; i < threads; ++i) workers_.emplace_back([this] { work(); });
    }
    ~ThreadPool() {
        {
            std::lock_guard lk(m_);
            stop_ = true;
        }
        cv_.notify_all();
        for (auto& t : workers_) t.join();
    }
    ThreadPool(const ThreadPool&) = delete;
    ThreadPool& operator=(const ThreadPool&) = delete;

    unsigned threads() const { return static_cast<unsigned>(workers_.size()) + 1; }

    // Runs fn(0..n-1). Rethrows the first exception after all started items finish.
    void parallelFor(size_t n, const std::function<void(size_t)>& fn) {
        if (n == 0) return;
        if (n == 1 || workers_.empty()) {
            for (size_t i = 0; i < n; ++i) fn(i);
            return;
        }
        auto job = std::make_shared<Job>();
        job->n = n;
        job->fn = &fn;
        size_t helpers = std::min(n - 1, workers_.size());
        {
            std::lock_guard lk(m_);
            for (size_t i = 0; i < helpers; ++i) queue_.push_back(job);
        }
        helpers == 1 ? cv_.notify_one() : cv_.notify_all();
        run(*job);
        std::unique_lock lk(job->m);
        job->cv.wait(lk, [&] { return job->done == job->n; });
        // Taken out of the job, so that no worker still holds the exception while the caller reads it.
        if (std::exception_ptr error = std::move(job->error)) std::rethrow_exception(std::move(error));
    }

private:
    struct Job {
        size_t n = 0;
        const std::function<void(size_t)>* fn = nullptr;  // only used while items remain
        std::atomic<size_t> next{0};
        std::atomic<bool> failed{false};
        std::mutex m;
        std::condition_variable cv;
        size_t done = 0;
        std::exception_ptr error;
    };

    static void run(Job& j) {
        size_t finished = 0;
        std::exception_ptr err;
        for (size_t i; (i = j.next.fetch_add(1)) < j.n; ++finished) {
            if (j.failed.load(std::memory_order_relaxed)) continue;
            try {
                (*j.fn)(i);
            } catch (...) {
                err = std::current_exception();
                j.failed = true;
            }
        }
        if (!finished) return;
        std::lock_guard lk(j.m);
        j.done += finished;
        if (err && !j.error) j.error = std::move(err);
        if (j.done == j.n) j.cv.notify_all();
    }

    void work() {
        for (;;) {
            std::shared_ptr<Job> job;
            {
                std::unique_lock lk(m_);
                cv_.wait(lk, [&] { return stop_ || !queue_.empty(); });
                if (queue_.empty()) return;
                job = std::move(queue_.front());
                queue_.pop_front();
            }
            run(*job);
        }
    }

    std::vector<std::thread> workers_;
    std::deque<std::shared_ptr<Job>> queue_;
    std::mutex m_;
    std::condition_variable cv_;
    bool stop_ = false;
};

}  // namespace vs
