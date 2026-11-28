#ifndef EZCORE_CONCURRENCY_THREAD_POOL_H
#define EZCORE_CONCURRENCY_THREAD_POOL_H

#include "EzCoreCommon.h"
#include <condition_variable>
#include <cstddef>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <queue>
#include <stdexcept>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

namespace EzCore::Concurrency
{

/**
 * Fixed-size portable C++20 worker thread pool with RAII shutdown and future-based task submission.
 */
class EZ_CORE_API ThreadPool
{
  public:
    /**
     * Constructs a pool with numThreads worker threads.
     * Passing 0 auto-detects std::thread::hardware_concurrency() (falling back to 1).
     */
    explicit ThreadPool(size_t numThreads = 0);

    /**
     * Signals all workers to finish queued work and joins every thread.
     */
    ~ThreadPool();

    ThreadPool(const ThreadPool &) = delete;
    ThreadPool &operator=(const ThreadPool &) = delete;
    ThreadPool(ThreadPool &&) = delete;
    ThreadPool &operator=(ThreadPool &&) = delete;

    /**
     * Returns the number of worker threads owned by this pool.
     */
    [[nodiscard]] size_t threadCount() const noexcept { return m_workers.size(); }

    /**
     * Enqueues a callable task and returns a std::future holding its result or exception.
     * Throws std::runtime_error if called after pool shutdown has begun.
     */
    template <typename F, typename... Args>
    auto submit(F &&f, Args &&...args) -> std::future<std::invoke_result_t<F, Args...>>
    {
        using ReturnType = std::invoke_result_t<F, Args...>;

        auto task = std::make_shared<std::packaged_task<ReturnType()>>(
                std::bind(std::forward<F>(f), std::forward<Args>(args)...));
        std::future<ReturnType> res = task->get_future();

        enqueueTask([task = std::move(task)]() { (*task)(); });
        return res;
    }

  private:
    void enqueueTask(std::function<void()> task);
    void workerLoop();

    std::vector<std::thread> m_workers;
    std::queue<std::function<void()>> m_tasks;
    std::mutex m_mutex;
    std::condition_variable m_cv;
    bool m_stopping{ false };
};

} // namespace EzCore::Concurrency

#endif // EZCORE_CONCURRENCY_THREAD_POOL_H
