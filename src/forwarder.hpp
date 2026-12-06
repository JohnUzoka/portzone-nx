#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace pz::forwarder
{
struct Options
{
    std::string portId, nroPath, title, author;
    // Empty: extract the installed NRO's ASET icon. Otherwise a 256x256 JPEG, at most 128 KiB.
    std::vector<unsigned char> icon;
    int addressBits = 36;
    int cpuCores = 3;
};

struct Record
{
    uint64_t titleId;
    std::string nroPath;
    int addressBits;
    int cpuCores;
    bool pending = false; // Interrupted transaction: remove to recover, not a successful installation.
};

// Recognition is not ownership: these snapshots never authorize removal or create a port record.
struct ExternalShortcut
{
    uint64_t titleId;
    std::string name, nroPath, argv;
};

// Only Switch 1/libnx is supported. Creation/removal additionally require full-memory application mode,
// Atmosphere/CFW with unsigned NCA/NPDM support, and ncm, ns application-manager and spl:crypto access.
bool supported();
std::optional<Record> installed(const std::string& portId);
// Synchronous and serialized. Empty string means durable success; otherwise an actionable error.
// One owned shortcut per port; remove it first to change its target or settings. No NRO is launched here.
std::string create(const Options& options);
std::string remove(const std::string& portId);
// Check before leaving the UI, then revalidate and request the title after worker shutdown.
std::string checkLaunch(const std::string& portId);
std::string launchInstalled(const std::string& portId);
// Read-only, synchronous discovery; run off the UI thread. Names are never used to identify targets.
// Unchanged installed-content identities reuse a separate, bounded recognition cache.
std::vector<ExternalShortcut> findExternal(const std::vector<std::string>& nroPaths);
// Both calls ignore that cache and re-open the actual installed program's configuration and SD NRO.
std::string checkExternalLaunch(const ExternalShortcut& shortcut);
std::string launchExternal(const ExternalShortcut& shortcut);
} // namespace pz::forwarder
