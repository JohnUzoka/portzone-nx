#pragma once

#include <functional>

namespace pz
{

// Runs `work` on a new thread that nobody waits for. libnx has no std::thread::detach (it throws, and the app
// ends), so the threads are kept and joined once finished, and at exit by stopBackground.
void runInBackground(std::function<void()> work);

// Runs `work` on one of three long-lived threads, newest first: for many small jobs where the latest asked for
// matter most, like the icons on screen after a fast scroll.
void runQueued(std::function<void()> work);

// At exit: drops queued work, ends the queue's threads and joins every thread, waiting up to `limitSeconds` for work
// still running (an install; http::stopAll() ends transfers first). What the homebrew loader runs next needs it: a
// thread left behind keeps its stack mapped from the heap, and a forwarder's loader, which reads the next .nro into
// the whole heap, then aborts (2001-0106). New work is ignored afterwards. False when something still ran at the limit.
bool stopBackground(int limitSeconds);

} // namespace pz
