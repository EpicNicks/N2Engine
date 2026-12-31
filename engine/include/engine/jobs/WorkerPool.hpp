#pragma once

#include <chrono>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <type_traits>

namespace N2Engine::Jobs
{
    /// What the loops that the calling thread starts are called on the other threads in a profiler capture, until it ends
    class LoopName
    {
    public:
        explicit LoopName(std::uint32_t profilerName);
        ~LoopName();
        LoopName(const LoopName &) = delete;
        LoopName &operator=(const LoopName &) = delete;

    private:
        std::uint32_t _previous;
    };

    /// One piece of a ParallelFor: the items [begin, end), and who runs it.
    struct JobRange
    {
        std::size_t chunk = 0; ///< which piece this is, from 0; the same for the same count and chunk size, always
        std::size_t begin = 0;
        std::size_t end = 0;
        /// 0 is the calling thread, 1 to WorkerCount() the pool's own. For scratch memory only: which worker runs which
        /// piece differs from run to run, so a result must never depend on it.
        unsigned worker = 0;
    };

    /**
     * Threads that share out a loop (issue #563, docs/entities.html#jobs).
     *
     * ParallelFor splits the items into pieces of chunkSize, runs them on the workers and on the calling thread, and
     * returns when all are done. The split depends on the count and the chunk size alone, never on how many workers
     * there are: work that writes only to its own items, or to a slot of its own piece, gives the same bytes with any
     * number of workers. With none (the web build, a machine with one core) the calling thread runs the pieces in order.
     *
     * Waking threads costs more than a short loop takes, so the calling thread begins alone and wakes them only when pieces
     * are left after kAloneFor. A loop of a few long pieces should therefore be cut finer.
     *
     * A piece may touch the data it was given and nothing else of the engine: not GameObjects, scripts, physics or the
     * renderer, which belong to the main thread.
     */
    class WorkerPool
    {
    public:
        /// How long the calling thread works alone before it wakes the others
        static constexpr std::chrono::nanoseconds kAloneFor = std::chrono::microseconds(25);

        /// Starts no thread: they start with the first loop that has something to share out. aloneFor 0 wakes them for
        /// every loop of more than one piece (tests).
        explicit WorkerPool(unsigned workers, std::chrono::nanoseconds aloneFor = kAloneFor);
        /// Waits for the threads to end. No ParallelFor may be running.
        ~WorkerPool();
        WorkerPool(const WorkerPool &) = delete;
        WorkerPool &operator=(const WorkerPool &) = delete;

        /// The threads besides the caller's; 0 in a build without threads, whatever was asked for
        [[nodiscard]] unsigned WorkerCount() const;

        /**
         * Calls body(const JobRange &) for each piece. chunkSize 0 counts as 1.
         *
         * Every piece runs, also when one throws; then the exception of the lowest piece that threw is thrown here, so
         * it is the same one whoever ran what. Called from inside a piece (of any pool) it runs its own pieces in order
         * on that thread, with that piece's worker number. Two threads that call it at once take turns.
         *
         * Each piece runs under the calling thread's floating-point control state (rounding, denormals), which a thread
         * would otherwise not share.
         */
        template <typename Body>
            requires std::invocable<Body &, const JobRange &>
        void ParallelFor(const std::size_t count, const std::size_t chunkSize, Body &&body)
        {
            using Plain = std::remove_reference_t<Body>;
            Run(count, chunkSize,
                [](void *context, const JobRange &range) { (*static_cast<Plain *>(context))(range); },
                const_cast<void *>(static_cast<const void *>(std::addressof(body))));
        }

        /// The most threads a pool can be asked for
        static constexpr unsigned kMaxWorkers = 64;

        /// The process's own pool, with DefaultWorkerCount() workers or what SetSharedWorkers said
        static WorkerPool &Shared();
        /// How many workers the shared pool has (at most kMaxWorkers), when nothing has used it yet: true. Later it does
        /// nothing and returns false. The project setting jobs.workers.
        static bool SetSharedWorkers(unsigned workers);
        /// The hardware's threads less two (the main thread and the software renderer's), from 0 to 8
        [[nodiscard]] static unsigned DefaultWorkerCount();

    private:
        using Function = void (*)(void *context, const JobRange &range);
        void Run(std::size_t count, std::size_t chunkSize, Function function, void *context);

        struct State;
        std::unique_ptr<State> _state;
    };
}
