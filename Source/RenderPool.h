#pragma once

#include "Common.h"
#include <thread>

/**
    Tiny real-time-friendly worker pool for rendering independent tracks in parallel.
    The calling (audio) thread always takes part, so the block finishes even if the
    workers happen to be asleep; nothing here allocates or locks while running.
*/
class RenderPool
{
public:
    ~RenderPool() { setNumThreads (0); }

    /** 0 = render everything on the calling thread. */
    void setNumThreads (int n)
    {
        quit = true;
        for (auto& t : workers) t->join();
        workers.clear();
        quit = false;
        for (int i = 0; i < n; ++i)
            workers.push_back (std::make_unique<std::thread> ([this] { workerLoop(); }));
    }

    int getNumThreads() const { return (int) workers.size(); }

    template <typename Fn>
    void run (int count, Fn& fn)
    {
        if (workers.empty() || count < 2)
        {
            for (int i = 0; i < count; ++i) fn (i);
            return;
        }
        context = &fn;
        call = [] (void* c, int i) { (*static_cast<Fn*> (c)) (i); };
        total = count;
        done = 0;
        const auto gen = (generation.load() + 1) & 0xffffffffu;
        generation = gen;
        work.store ((juce::uint64) gen << 32);   // publishes the job (index 0)
        doWork();
        while (done.load() < count)
            std::this_thread::yield();
    }

private:
    bool doWork()
    {
        bool didSomething = false;
        for (;;)
        {
            auto v = work.load();
            const auto gen = (juce::uint32) (v >> 32);
            const auto idx = (int) (v & 0xffffffffu);
            if (gen != generation.load() || idx >= total.load())
                return didSomething;
            if (work.compare_exchange_weak (v, v + 1))
            {
                call (context, idx);
                ++done;
                didSomething = true;
            }
        }
    }

    void workerLoop()
    {
        juce::ScopedNoDenormals noDenormals;
        int idle = 0;
        while (! quit.load())
        {
            if (doWork()) { idle = 0; continue; }
            if (++idle < 4000) std::this_thread::yield();
            else std::this_thread::sleep_for (std::chrono::microseconds (100));
        }
    }

    std::vector<std::unique_ptr<std::thread>> workers;
    std::atomic<bool> quit { false };
    std::atomic<juce::uint64> work { 0 };
    std::atomic<juce::uint32> generation { 0 };
    std::atomic<int> total { 0 }, done { 0 };
    void* context = nullptr;
    void (*call) (void*, int) = nullptr;
};
