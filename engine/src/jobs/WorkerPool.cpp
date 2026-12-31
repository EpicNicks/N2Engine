#include "engine/jobs/WorkerPool.hpp"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <exception>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include <math/FloatEnvironment.hpp>
#include <profiler/Profiler.hpp>

#ifndef N2ENGINE_SINGLE_THREADED
#include <condition_variable>
#include <system_error>
#include <thread>
#endif

namespace N2Engine::Jobs
{
    namespace
    {
        // Set while this thread runs a piece: a loop started inside one runs on this thread (its workers could all be
        // waiting for it otherwise)
        thread_local bool insidePiece = false;
        thread_local unsigned pieceWorker = 0;
        thread_local std::uint32_t loopName = 0; // LoopName

        constinit Profiling::ScopeName unnamedLoop{Profiling::Category::Jobs, "Parallel loop"};
    }

    LoopName::LoopName(const std::uint32_t profilerName) : _previous(loopName)
    {
        loopName = profilerName;
    }

    LoopName::~LoopName()
    {
        loopName = _previous;
    }

    struct WorkerPool::State
    {
        // One ParallelFor. It lives on the caller's stack: the caller leaves only when no worker is inside it.
        struct Loop
        {
            std::size_t count = 0;
            std::size_t chunkSize = 1;
            std::size_t chunks = 0;
            Function function = nullptr;
            void *context = nullptr;
            Math::FloatEnvironment::Word floatControl = 0;
            Profiling::NameId name = 0; // 0: not recorded
            std::atomic<std::size_t> next{0};

            std::mutex errorMutex;
            std::size_t errorChunk = 0;
            std::exception_ptr error;
        };

        // Runs pieces until none is left to claim or, with a time to stop at, until it is reached. True when none is left.
        static bool RunPieces(Loop &loop, const unsigned worker,
                              const std::chrono::steady_clock::time_point *const stopAt = nullptr)
        {
            bool finished = false;
            const bool wasInside = insidePiece;
            const unsigned previousWorker = pieceWorker;
            insidePiece = true;
            pieceWorker = worker;
            do
            {
                // Only claims a number; what the pieces wrote is published by the pool's mutex
                const std::size_t chunk = loop.next.fetch_add(1, std::memory_order_relaxed);
                if (chunk >= loop.chunks)
                {
                    finished = true;
                    break;
                }
                const std::size_t begin = chunk * loop.chunkSize;
                const JobRange range{chunk, begin, begin + std::min(loop.chunkSize, loop.count - begin), worker};
                try
                {
                    loop.function(loop.context, range);
                }
                catch (...)
                {
                    const std::scoped_lock lock(loop.errorMutex);
                    if (!loop.error || chunk < loop.errorChunk)
                    {
                        loop.error = std::current_exception();
                        loop.errorChunk = chunk;
                    }
                }
            } while (stopAt == nullptr || std::chrono::steady_clock::now() < *stopAt);
            insidePiece = wasInside;
            pieceWorker = previousWorker;
            return finished;
        }

        unsigned workers = 0;
        std::chrono::nanoseconds aloneFor{0};

#ifndef N2ENGINE_SINGLE_THREADED
        std::mutex callers; // one loop at a time
        std::mutex mutex;   // guards what follows
        std::condition_variable wake;
        std::condition_variable idle;
        Loop *current = nullptr;
        std::uint64_t generation = 0; // counts the loops, so a worker enters each one once
        unsigned inside = 0;          // workers in the current loop
        bool stopping = false;
        std::vector<std::thread> threads;

        void Work(const unsigned worker)
        {
            Profiling::NameThread("Worker " + std::to_string(worker));
            std::uint64_t seen = 0;
            std::unique_lock lock(mutex);
            for (;;)
            {
                wake.wait(lock, [&] { return stopping || (current != nullptr && generation != seen); });
                if (stopping)
                {
                    return;
                }
                seen = generation;
                Loop &loop = *current;
                ++inside;
                lock.unlock();
                Math::FloatEnvironment::Write(loop.floatControl);
                {
                    const Profiling::Scope scope(loop.name);
                    RunPieces(loop, worker);
                }
                lock.lock();
                if (--inside == 0)
                {
                    idle.notify_all();
                }
            }
        }

        // With `callers` held. A machine that refuses a thread gets the ones it gave; the caller runs pieces anyway.
        void Start()
        {
            threads.reserve(workers);
            try
            {
                while (threads.size() < workers)
                {
                    threads.emplace_back(&State::Work, this, static_cast<unsigned>(threads.size()) + 1);
                }
            }
            catch (const std::system_error &)
            {
                workers = static_cast<unsigned>(threads.size());
            }
        }
#endif
    };

    WorkerPool::WorkerPool([[maybe_unused]] const unsigned workers, const std::chrono::nanoseconds aloneFor)
        : _state(std::make_unique<State>())
    {
        _state->aloneFor = aloneFor;
#ifndef N2ENGINE_SINGLE_THREADED
        _state->workers = workers;
#endif
    }

    WorkerPool::~WorkerPool()
    {
#ifndef N2ENGINE_SINGLE_THREADED
        {
            const std::scoped_lock lock(_state->mutex);
            _state->stopping = true;
        }
        _state->wake.notify_all();
        for (std::thread &thread : _state->threads)
        {
            thread.join();
        }
#endif
    }

    unsigned WorkerPool::WorkerCount() const
    {
        return _state->workers;
    }

    void WorkerPool::Run(const std::size_t count, const std::size_t chunkSize, const Function function, void *context)
    {
        if (count == 0)
        {
            return;
        }
        State::Loop loop;
        loop.count = count;
        loop.chunkSize = std::max<std::size_t>(chunkSize, 1);
        loop.chunks = (count - 1) / loop.chunkSize + 1;
        loop.function = function;
        loop.context = context;

        State &state = *_state;
        bool finished = false;
#ifndef N2ENGINE_SINGLE_THREADED
        const bool mayShare = loop.chunks > 1 && !insidePiece && state.workers > 0;
        if (mayShare && state.aloneFor > std::chrono::nanoseconds::zero())
        {
            const auto stopAt = std::chrono::steady_clock::now() + state.aloneFor;
            finished = State::RunPieces(loop, 0, &stopAt);
        }
        if (mayShare && !finished)
        {
            const std::scoped_lock turn(state.callers);
            if (state.threads.size() < state.workers)
            {
                state.Start();
            }
            if (state.workers > 0)
            {
                finished = true;
                loop.floatControl = Math::FloatEnvironment::Read();
                if (Profiling::IsRecording())
                {
                    loop.name = loopName != 0 ? loopName : unnamedLoop.Id();
                }
                {
                    const std::scoped_lock lock(state.mutex);
                    state.current = &loop;
                    ++state.generation;
                }
                // No more than there are pieces for (the caller takes one)
                const std::size_t left = loop.chunks - loop.next.load(std::memory_order_relaxed);
                if (left > state.workers)
                {
                    state.wake.notify_all();
                }
                else
                {
                    for (std::size_t i = 1; i < left; ++i)
                    {
                        state.wake.notify_one();
                    }
                }
                State::RunPieces(loop, 0);
                // Every piece has been claimed; wait for the workers still running theirs. One that wakes up only now
                // finds no loop and sleeps again.
                N2_PROFILE_SCOPE(Jobs, "Wait for the workers");
                std::unique_lock lock(state.mutex);
                state.current = nullptr;
                state.idle.wait(lock, [&] { return state.inside == 0; });
            }
        }
#endif
        if (!finished)
        {
            State::RunPieces(loop, insidePiece ? pieceWorker : 0);
        }
        if (loop.error)
        {
            std::rethrow_exception(loop.error);
        }
    }

    namespace
    {
        std::mutex sharedMutex;
        std::optional<unsigned> sharedWorkers;
        bool sharedMade = false;
    }

    WorkerPool &WorkerPool::Shared()
    {
        static WorkerPool pool([]
        {
            const std::lock_guard lock(sharedMutex);
            sharedMade = true;
            return sharedWorkers.value_or(DefaultWorkerCount());
        }());
        return pool;
    }

    bool WorkerPool::SetSharedWorkers(const unsigned workers)
    {
        const std::lock_guard lock(sharedMutex);
        if (!sharedMade)
        {
            sharedWorkers = std::min(workers, kMaxWorkers);
        }
        return !sharedMade;
    }

    unsigned WorkerPool::DefaultWorkerCount()
    {
#ifdef N2ENGINE_SINGLE_THREADED
        return 0;
#else
        // 0 when the library cannot tell
        const unsigned hardware = std::thread::hardware_concurrency();
        return hardware <= 2 ? 0 : std::min(hardware - 2, 8u);
#endif
    }
}
