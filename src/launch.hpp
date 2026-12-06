#pragma once

#include <string>
#include <vector>

namespace pz
{
struct Port;

namespace launch
{
// Existing NROs: the manifest's main binary first, then recorded additional binaries.
std::vector<std::string> binaries(const Port& port);

// UI thread: stop workers, queue an NRO handoff and quit. No process is started on desktop.
// The loader is armed after UI teardown.
std::string request(const std::string& nroPath, bool requiresFullMemory = false);
// Stop workers, request the verified title while foreground, then quit using the SDK full-exit protocol.
std::string requestForwarder(const std::string& portId);
// UI/main thread only, idempotent; prevents teardown from repeating a completed shutdown.
bool shutdownWorkers();

// Called once by main after shutdown; false when a queued handoff cannot safely proceed.
bool finish(bool workersStopped);
}
} // namespace pz
