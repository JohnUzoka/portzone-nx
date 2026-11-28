#include "threads.hpp"

#include <atomic>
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
    queue.push_back(std::move(work));
    if (workers.size() < QUEUE_WORKERS)
        workers.emplace_back([] {
            for (;;)
            {
                std::function<void()> next;
                {
                    std::unique_lock<std::mutex> wait(queueMutex);
                    queueReady.wait(wait, [] { return !queue.empty(); });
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
    auto finished = std::make_shared<std::atomic<bool>>(false);
    std::lock_guard<std::mutex> lock(runningMutex);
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

} // namespace pz
