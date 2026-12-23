// Issue #563: Jobs::WorkerPool (docs/entities.html#jobs). A loop's result must not depend on how many workers ran it.

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include <math/FloatEnvironment.hpp>

#include "engine/jobs/WorkerPool.hpp"

using namespace N2Engine;
using Jobs::JobRange;
using Jobs::WorkerPool;

namespace
{
    // Wakes the workers for the shortest loop, so these loops are shared out
    constexpr std::chrono::nanoseconds kAtOnce{0};

    class WorkerPoolTest : public ::testing::TestWithParam<unsigned>
    {
    };
}

TEST_P(WorkerPoolTest, EveryItemRunsOnceInTheSamePieces)
{
    WorkerPool pool(GetParam(), kAtOnce);
    for (const std::size_t count : {std::size_t{0}, std::size_t{1}, std::size_t{7}, std::size_t{64}, std::size_t{1000}})
    {
        for (const std::size_t chunkSize : {std::size_t{0}, std::size_t{1}, std::size_t{7}, std::size_t{5000}})
        {
            const std::size_t size = chunkSize == 0 ? 1 : chunkSize;
            const std::size_t chunks = (count + size - 1) / size;
            std::vector<int> runs(count, 0);
            std::vector<JobRange> pieces(chunks);
            pool.ParallelFor(count, chunkSize, [&](const JobRange &range) {
                pieces.at(range.chunk) = range;
                for (std::size_t i = range.begin; i < range.end; ++i)
                {
                    ++runs[i];
                }
            });
            EXPECT_EQ(runs, std::vector<int>(count, 1)) << count << " by " << chunkSize;
            for (std::size_t i = 0; i < chunks; ++i)
            {
                EXPECT_EQ(pieces[i].begin, i * size);
                EXPECT_EQ(pieces[i].end, std::min(count, (i + 1) * size));
                EXPECT_LE(pieces[i].worker, pool.WorkerCount());
            }
        }
    }
}

TEST_P(WorkerPoolTest, ManySmallLoopsInARowAllFinish)
{
    WorkerPool pool(GetParam(), kAtOnce);
    std::vector<std::uint64_t> values(16, 0);
    for (int loop = 0; loop < 5000; ++loop)
    {
        pool.ParallelFor(values.size(), 1, [&](const JobRange &range) { ++values[range.begin]; });
    }
    EXPECT_EQ(values, std::vector<std::uint64_t>(16, 5000));
}

TEST_P(WorkerPoolTest, TheLowestPieceThatThrewIsReportedAndTheOthersStillRun)
{
    WorkerPool pool(GetParam(), kAtOnce);
    for (int round = 0; round < 50; ++round)
    {
        std::vector<int> runs(100, 0);
        std::string message;
        try
        {
            pool.ParallelFor(runs.size(), 1, [&](const JobRange &range) {
                ++runs[range.begin];
                if (range.chunk % 10 == 3)
                {
                    throw std::runtime_error("piece " + std::to_string(range.chunk));
                }
            });
        }
        catch (const std::runtime_error &error)
        {
            message = error.what();
        }
        EXPECT_EQ(message, "piece 3");
        EXPECT_EQ(runs, std::vector<int>(100, 1));
    }
    // And the pool still works
    std::atomic<int> after{0};
    pool.ParallelFor(10, 1, [&](const JobRange &) { ++after; });
    EXPECT_EQ(after, 10);
}

TEST_P(WorkerPoolTest, ALoopInsideAPieceRunsOnThatThread)
{
    WorkerPool pool(GetParam(), kAtOnce);
    WorkerPool other(2, kAtOnce);
    std::vector<int> cells(20 * 20, 0);
    std::atomic<int> strays{0};
    pool.ParallelFor(20, 1, [&](const JobRange &outer) {
        const auto thread = std::this_thread::get_id();
        WorkerPool &inner = outer.chunk % 2 == 0 ? pool : other;
        inner.ParallelFor(20, 1, [&](const JobRange &range) {
            strays += std::this_thread::get_id() != thread || range.worker != outer.worker ? 1 : 0;
            ++cells[outer.chunk * 20 + range.chunk];
        });
    });
    EXPECT_EQ(strays, 0);
    EXPECT_EQ(cells, std::vector<int>(20 * 20, 1));
}

TEST_P(WorkerPoolTest, PiecesRunUnderTheCallersFloatingPointControl)
{
    using Math::FloatEnvironment;
    if (!FloatEnvironment::kHasControlState)
    {
        GTEST_SKIP() << "no floating-point control state here";
    }
    struct Restore
    {
        FloatEnvironment::Word saved = FloatEnvironment::Read();
        ~Restore() { FloatEnvironment::Write(saved); }
    } restore;
    WorkerPool pool(GetParam(), kAtOnce);
    for (const FloatEnvironment::Word extra : {FloatEnvironment::kFlushMask, FloatEnvironment::Word{0}})
    {
        const FloatEnvironment::Word wanted = FloatEnvironment::WithPolicy(restore.saved) | extra;
        FloatEnvironment::Write(wanted);
        std::vector<FloatEnvironment::Word> seen(64);
        pool.ParallelFor(seen.size(), 1, [&](const JobRange &range) {
            seen[range.begin] = FloatEnvironment::Read() & FloatEnvironment::kGovernedMask;
        });
        EXPECT_EQ(seen, std::vector<FloatEnvironment::Word>(64, FloatEnvironment::Read() & FloatEnvironment::kGovernedMask));
    }
}

INSTANTIATE_TEST_SUITE_P(Workers, WorkerPoolTest, ::testing::Values(0u, 1u, 3u, 8u));

#ifndef N2ENGINE_SINGLE_THREADED
TEST(WorkerPoolThreadsTest, AShortLoopStaysOnTheCallersThreadAndALongOneIsShared)
{
    WorkerPool patient(3, std::chrono::hours(1));
    std::atomic<int> others{0};
    patient.ParallelFor(1000, 1, [&](const JobRange &range) { others += range.worker != 0 ? 1 : 0; });
    EXPECT_EQ(others, 0);

    // Two pieces that wait for each other: only two threads can finish them
    WorkerPool pool(1);
    std::atomic<int> arrived{0};
    pool.ParallelFor(3, 1, [&](const JobRange &range) {
        if (range.chunk == 0)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(1)); // past kAloneFor
            return;
        }
        ++arrived;
        const auto giveUp = std::chrono::steady_clock::now() + std::chrono::seconds(20);
        while (arrived < 2 && std::chrono::steady_clock::now() < giveUp)
        {
            std::this_thread::yield();
        }
        EXPECT_EQ(arrived, 2);
    });
}

TEST(WorkerPoolThreadsTest, TwoThreadsMayUseOnePool)
{
    WorkerPool pool(3, kAtOnce);
    std::vector<std::vector<int>> counts(4, std::vector<int>(64, 0));
    std::vector<std::thread> callers;
    for (std::vector<int> &mine : counts)
    {
        callers.emplace_back([&pool, &mine] {
            for (int loop = 0; loop < 300; ++loop)
            {
                pool.ParallelFor(mine.size(), 1, [&mine](const JobRange &range) { ++mine[range.begin]; });
            }
        });
    }
    for (std::thread &caller : callers)
    {
        caller.join();
    }
    for (const std::vector<int> &mine : counts)
    {
        EXPECT_EQ(mine, std::vector<int>(64, 300));
    }
}
#else
TEST(WorkerPoolThreadsTest, ABuildWithoutThreadsHasNoWorkers)
{
    EXPECT_EQ(WorkerPool(4).WorkerCount(), 0u);
    EXPECT_EQ(WorkerPool::Shared().WorkerCount(), 0u);
}
#endif
