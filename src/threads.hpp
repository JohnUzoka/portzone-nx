#pragma once

#include <functional>

namespace pz
{

// Runs `work` on a new thread that nobody waits for. libnx has no std::thread::detach (it throws, and the app
// ends), so the threads are kept and joined once finished; any still running when PortZone exits end with it.
void runInBackground(std::function<void()> work);

// Runs `work` on one of three long-lived threads, newest first: for many small jobs where the latest asked for
// matter most, like the icons on screen after a fast scroll.
void runQueued(std::function<void()> work);

} // namespace pz
