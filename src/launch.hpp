#pragma once

#include <string>
#include <vector>

namespace pz
{
struct Port;
namespace forwarder { struct ExternalShortcut; }

namespace launch
{
// Existing NROs: the manifest's main binary first, then recorded additional binaries.
std::vector<std::string> binaries(const Port& port);

// UI thread: stop workers, queue an NRO handoff and quit. No process is started on desktop.
// The loader is armed after UI teardown.
std::string request(const std::string& nroPath, bool requiresFullMemory = false);
// Stop workers, request the verified title while foreground, then quit using the SDK full-exit protocol.
std::string requestForwarder(const std::string& portId);
// Launch a verified external snapshot without adopting ownership; revalidated before the title request.
std::string requestExternal(const forwarder::ExternalShortcut& shortcut);
// UI/main thread only, idempotent; prevents teardown from repeating a completed shutdown.
bool shutdownWorkers();

// Called once by main after shutdown; false when a queued handoff cannot safely proceed.
bool finish(bool workersStopped);
}
} // namespace pz
