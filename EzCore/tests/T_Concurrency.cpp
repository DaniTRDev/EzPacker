#include <gtest/gtest.h>
#include "Concurrency/ThreadPool.h"
#include "Concurrency/ParallelFor.h"
#include <atomic>
#include <numeric>
#include <stdexcept>
#include <thread>
#include <vector>

using namespace EzCore::Concurrency;

TEST(ConcurrencyTest, ThreadPoolSubmitAndRaiiShutdown)
{
    std::atomic<int> counter{ 0 };
    {
        ThreadPool pool(4);
        EXPECT_EQ(pool.threadCount(), 4u);

        std::vector<std::future<int>> futures;
        for (int i = 1; i <= 32; ++i)
        {
            futures.push_back(pool.submit([&counter, i]()
            {
                counter.fetch_add(1, std::memory_order_relaxed);
                return i * 2;
            }));
        }

        int sum = 0;
        for (auto &f : futures)
        {
            sum += f.get();
        }
        EXPECT_EQ(sum, 32 * 33);
    }
    EXPECT_EQ(counter.load(), 32);
}

TEST(ConcurrencyTest, ThreadPoolAutoDetectThreadCount)
{
    ThreadPool pool(0);
    EXPECT_GE(pool.threadCount(), 1u);
}

TEST(ConcurrencyTest, ThreadPoolExceptionPropagation)
{
    ThreadPool pool(2);
    auto fut = pool.submit([]() -> int { throw std::runtime_error("boom"); });
    EXPECT_THROW(fut.get(), std::runtime_error);
}

TEST(ConcurrencyTest, ParallelForEdgeCases)
{
    // Empty and inverted ranges must be no-ops.
    int calls = 0;
    parallelFor(static_cast<ThreadPool *>(nullptr), 5, 5, [&](size_t) { ++calls; });
    parallelFor(static_cast<ThreadPool *>(nullptr), 10, 3, [&](size_t) { ++calls; });
    parallelFor(4, 0, 0, [&](size_t) { ++calls; });
    EXPECT_EQ(calls, 0);

    // Single-item range must run on the caller thread (serial fast-path).
    const auto callerTid = std::this_thread::get_id();
    std::thread::id execTid;
    parallelFor(4, 7, 8, [&](size_t idx)
    {
        EXPECT_EQ(idx, 7u);
        execTid = std::this_thread::get_id();
    });
    EXPECT_EQ(execTid, callerTid);
}

TEST(ConcurrencyTest, ParallelForSerialFastPath)
{
    const auto callerTid = std::this_thread::get_id();
    std::vector<int> values(16, 0);

    parallelFor(1, 0, values.size(), [&](size_t idx)
    {
        EXPECT_EQ(std::this_thread::get_id(), callerTid);
        values[idx] = static_cast<int>(idx + 1);
    });

    for (size_t i = 0; i < values.size(); ++i)
    {
        EXPECT_EQ(values[i], static_cast<int>(i + 1));
    }
}

TEST(ConcurrencyTest, ParallelForParallelExecution)
{
    constexpr size_t N = 256;
    std::vector<std::atomic<int>> hits(N);
    for (auto &h : hits)
    {
        h.store(0, std::memory_order_relaxed);
    }

    ThreadPool pool(4);
    parallelFor(&pool, 0, N, [&](size_t idx) { hits[idx].fetch_add(1, std::memory_order_relaxed); });

    for (size_t i = 0; i < N; ++i)
    {
        EXPECT_EQ(hits[i].load(), 1);
    }
}

TEST(ConcurrencyTest, ParallelForCancelsUnstartedWorkAndRethrows)
{
    constexpr size_t N = 200;
    std::atomic<size_t> started{ 0 };
    ThreadPool pool(4);

    EXPECT_THROW(parallelFor(&pool, 0, N, [&](size_t idx)
    {
        started.fetch_add(1, std::memory_order_relaxed);
        if (idx == 5)
        {
            throw std::runtime_error("worker failure");
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }),
                 std::runtime_error);

    // Unstarted iterations should have been cancelled after the exception.
    EXPECT_LT(started.load(), N);
}
