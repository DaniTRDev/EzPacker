#ifndef EZCORE_CONCURRENCY_PARALLEL_FOR_H
#define EZCORE_CONCURRENCY_PARALLEL_FOR_H

#include "Concurrency/ThreadPool.h"
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <exception>
#include <future>
#include <mutex>
#include <thread>
#include <vector>

namespace EzCore::Concurrency
{

/**
 * Executes fn(i) for every i in [begin, end) using the supplied ThreadPool.
 *
 * Uses a zero-overhead serial fast-path when end <= begin, (end - begin) <= 1,
 * pool == nullptr, or pool->threadCount() <= 1.
 *
 * Exception safety: if any invocation throws, unstarted iterations are cancelled,
 * all in-flight tasks are joined before returning, and the first captured exception
 * is rethrown on the calling thread.
 */
template <typename Fn>
void parallelFor(ThreadPool *pool, size_t begin, size_t end, Fn &&fn)
{
    if (end <= begin)
    {
        return;
    }

    const size_t total = end - begin;
    if (total == 1 || !pool || pool->threadCount() <= 1)
    {
        for (size_t i = begin; i < end; ++i)
        {
            fn(i);
        }
        return;
    }

    const size_t numWorkers = std::min(total, pool->threadCount());
    std::atomic<size_t> nextIdx{ begin };
    std::atomic<bool> cancelled{ false };
    std::mutex errMutex;
    std::exception_ptr firstException{ nullptr };

    auto workerFn = [&]()
    {
        while (!cancelled.load(std::memory_order_acquire))
        {
            const size_t idx = nextIdx.fetch_add(1, std::memory_order_relaxed);
            if (idx >= end)
            {
                break;
            }
            try
            {
                fn(idx);
            }
            catch (...)
            {
                cancelled.store(true, std::memory_order_release);
                std::lock_guard<std::mutex> lock(errMutex);
                if (!firstException)
                {
                    firstException = std::current_exception();
                }
                break;
            }
        }
    };

    std::vector<std::future<void>> futures;
    futures.reserve(numWorkers - 1);
    for (size_t w = 0; w < numWorkers - 1; ++w)
    {
        futures.push_back(pool->submit(workerFn));
    }

    // Calling thread participates as a worker so all numWorkers slots do useful work.
    workerFn();

    for (auto &f : futures)
    {
        f.get();
    }

    if (firstException)
    {
        std::rethrow_exception(firstException);
    }
}

/**
 * Convenience overload that uses a serial fast-path when jobs == 1 (or auto-detected
 * hardware concurrency is <= 1 when jobs == 0), otherwise creates a temporary ThreadPool(jobs).
 */
template <typename Fn>
void parallelFor(size_t jobs, size_t begin, size_t end, Fn &&fn)
{
    if (end <= begin)
    {
        return;
    }

    const size_t total = end - begin;
    if (total == 1 || jobs == 1)
    {
        parallelFor(static_cast<ThreadPool *>(nullptr), begin, end, std::forward<Fn>(fn));
        return;
    }

    size_t resolvedJobs = jobs;
    if (resolvedJobs == 0)
    {
        resolvedJobs = static_cast<size_t>(std::thread::hardware_concurrency());
        if (resolvedJobs <= 1)
        {
            parallelFor(static_cast<ThreadPool *>(nullptr), begin, end, std::forward<Fn>(fn));
            return;
        }
    }

    ThreadPool pool(resolvedJobs);
    parallelFor(&pool, begin, end, std::forward<Fn>(fn));
}

} // namespace EzCore::Concurrency

#endif // EZCORE_CONCURRENCY_PARALLEL_FOR_H
