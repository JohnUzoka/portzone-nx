#include "threads.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <list>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace pz
{

namespace
{

    // Set by stopBackground: no new work, and the queue's threads end.
    std::atomic<bool> stopping{false};

    struct Running
    {
        std::thread thread;
        std::shared_ptr<std::atomic<bool>> finished;
    };

    std::mutex runningMutex;
    // Never destroyed: destroying a std::thread that is still running ends the program.
    std::list<Running>& running = *new std::list<Running>();

    void runCaught(const std::function<void()>& work)
    {
        // An exception escaping a thread ends the program: log it instead.
        try
        {
            work();
        }
        catch (const std::exception& e)
        {
            std::fprintf(stderr, "background task failed: %s\n", e.what());
        }
    }

    // runQueued's jobs and workers; never destroyed, like `running`.
    constexpr int QUEUE_WORKERS = 3;
    std::mutex queueMutex;
    std::condition_variable queueReady;
    std::deque<std::function<void()>>& queue = *new std::deque<std::function<void()>>();
    std::vector<std::thread>& workers = *new std::vector<std::thread>();

} // namespace

void runQueued(std::function<void()> work)
{
    std::lock_guard<std::mutex> lock(queueMutex);
    if (stopping)
        return;
    queue.push_back(std::move(work));
    if (workers.size() < QUEUE_WORKERS)
        workers.emplace_back([] {
            for (;;)
            {
                std::function<void()> next;
                {
                    std::unique_lock<std::mutex> wait(queueMutex);
                    queueReady.wait(wait, [] { return stopping || !queue.empty(); });
                    if (stopping)
                        return;
                    next = std::move(queue.back()); // newest first
                    queue.pop_back();
                }
                runCaught(next);
            }
        });
    else
        queueReady.notify_one();
}

void runInBackground(std::function<void()> work)
{
    if (stopping) // before the lock: stopBackground holds it while it waits for running work
        return;
    auto finished = std::make_shared<std::atomic<bool>>(false);
    std::lock_guard<std::mutex> lock(runningMutex);
    if (stopping) // it started stopping meanwhile
        return;
    for (auto it = running.begin(); it != running.end();)
    {
        if (*it->finished)
        {
            it->thread.join();
            it = running.erase(it);
        }
        else
            ++it;
    }
    running.push_back({ std::thread([finished, work = std::move(work)] {
                           runCaught(work);
                           *finished = true;
                       }),
                        finished });
}

bool stopBackground(int limitSeconds)
{
    std::vector<std::thread> queueThreads;
    {
        std::lock_guard<std::mutex> lock(queueMutex);
        stopping = true;
        queue.clear();
        queueThreads.swap(workers);
    }
    queueReady.notify_all();
    for (auto& worker : queueThreads)
        worker.join(); // after the job it is on, if any

    // runInBackground returns at once now, so work finishing here can't wait on this lock.
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(limitSeconds);
    std::lock_guard<std::mutex> lock(runningMutex);
    for (auto it = running.begin(); it != running.end();)
    {
        while (!*it->finished && std::chrono::steady_clock::now() < deadline)
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        if (!*it->finished)
        {
            ++it;
            continue;
        }
        it->thread.join();
        it = running.erase(it);
    }
    if (!running.empty())
        std::fprintf(stderr, "%zu background tasks still running at exit\n", running.size());
    return running.empty();
}

} // namespace pz
