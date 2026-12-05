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

// UI thread: queue a loader handoff and quit. No process is started on desktop.
// The loader is armed only after main has stopped every background worker.
std::string request(const std::string& nroPath, bool requiresFullMemory = false);
// Prefer a recorded, verified forwarder: its own application environment is used, not the current loader's.
std::string requestForwarder(const std::string& portId);

// Called once by main after shutdown; false when a queued handoff cannot safely proceed.
bool finish(bool workersStopped);
}
} // namespace pz
