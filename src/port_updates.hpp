#pragma once

#include <map>
#include <set>
#include <string>
#include <vector>

#include "catalog.hpp"
#include "github.hpp"
#include "installer.hpp"

// New releases of the ports installed on the card: many ports can't update themselves.
namespace pz::portupdates
{

// The tag PortZone would update `port` to (what its page offers as "Update to"), or "" when it has the newest. Ports a
// PC tool makes (no install steps) are never offered. `prerelease`: the port's test builds count.
std::string newerTag(const Port& port, const InstallRecord& record, const std::vector<github::Release>& releases,
    bool prerelease);

struct Checked
{
    std::map<std::string, std::string> found;    // port id -> newer tag
    std::map<std::string, std::string> detected; // port id -> tag of a copy installed outside PortZone (see check)
    size_t failed = 0;                           // ports GitHub didn't answer for (offline, its hourly limit)
};

// Blocking, any thread: one GitHub API call per installed port. Ports PortZone installed have their tag in their
// record. A port installed some other way counts when its .nro is a release file as it was published: its SHA-256
// matches that file's in a release (GitHub publishes them), which is the tag it has. `testBuilds`: ports whose
// prereleases count.
Checked check(const std::vector<Port>& ports, const std::set<std::string>& testBuilds);

// UI thread: what the checks found, and what a game's page found since (port id -> newer tag).
std::map<std::string, std::string>& found();

// UI thread: what the checks found installed outside PortZone (port id -> its tag).
std::map<std::string, std::string>& detected();

// UI thread: the tag `id` has: its record's, else the one detected; "" when not known.
std::string installedTag(const std::string& id);

// UI thread: the newer tag for `id`, or "" once the port is on it (or there was none, or its tag isn't known).
std::string pending(const std::string& id);

// UI thread: how many ports have a pending update.
size_t count();

} // namespace pz::portupdates
