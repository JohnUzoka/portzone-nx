#pragma once

#include <optional>
#include <set>
#include <string>
#include <vector>

#include "catalog.hpp"
#include "files.hpp"
#include "installer.hpp"

namespace pz
{

// What is on the SD card for one port right now.
struct PortState
{
    bool installed = false;              // the .nro is there (or, for a manual port, PortZone installed it)
    std::optional<InstallRecord> record; // what PortZone installed
    std::optional<DataCheck> data;       // the player's files, when the port lists them
};

PortState portState(const Port& port);

// What installedIds needs of a port: cheap to copy to another thread, unlike a Port with its install file.
struct InstallProbe
{
    std::string id;
    std::string binary; // the install file's install.binary; "" without an install file
};
std::vector<InstallProbe> installProbes(const std::vector<Port>& ports);

// The ids of the ports that are installed (portState's `installed`), cheaply: one listing of PortZone's install
// records and an SD check for each port with an install file, instead of portState's reads for every port. Still
// one check per port: hundreds on the Switch's SD card, so off the UI thread where it repeats.
std::set<std::string> installedIds(const std::vector<InstallProbe>& probes);
std::set<std::string> installedIds(const std::vector<Port>& ports);

// One line for lists: "Ready to play", "Installed · files missing", ...
std::string stateSummary(const Port& port, const PortState& state);

// The same, short enough for a grid tile: "Ready", "Files missing", ...
std::string stateShort(const Port& port, const PortState& state);

// Whether stateSummary means everything is set.
bool stateGood(const Port& port, const PortState& state);

// "Switch", "Switch 2", "Switch and Switch 2".
std::string consolesLabel(const std::vector<std::string>& consoles);

} // namespace pz
