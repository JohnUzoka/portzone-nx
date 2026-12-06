#include "state.hpp"
#include <cassert>
#include <fstream>
#include <iostream>

int main(int argc, char** argv)
{
    assert(argc == 2);
    pz::config().sdRoot = argv[1];
    const std::string binary = "sdmc:/switch/horizon/horizon.nro";
    pz::fs::create_directories(pz::sdPath(binary).parent_path());
    std::ofstream(pz::sdPath(binary)) << "Shared installation";
    pz::Port first, second, both, manual;
    first.info.id = "horizon";
    first.manifest.emplace();
    first.manifest->binary = binary;
    first.manifest->platform.runsOn = {"switch"};
    second = first;
    second.info.id = "horizon-switch2";
    second.manifest->platform.runsOn = {"switch2"};
    both = first;
    both.info.id = "both";
    both.manifest->platform.runsOn = {"switch", "switch2"};
    manual.info.id = "manual-switch2";
    manual.info.platform.runsOn = {"switch2"};
    pz::fs::create_directories(pz::dataDir() / "installed");
    std::ofstream(pz::dataDir() / "installed" / "manual-switch2.json") << "{}";
    const std::vector<pz::Port> ports = {first, second, both, manual};
    pz::config().console = "switch";
    assert((pz::installedIds(ports) == std::set<std::string>{"horizon", "both"}));
    pz::config().console = "switch2";
    assert((pz::installedIds(ports) == std::set<std::string>{"horizon-switch2", "both", "manual-switch2"}));
    pz::fs::remove(pz::sdPath(binary));
    assert((pz::installedIds(ports) == std::set<std::string>{"manual-switch2"}));
    std::cout << "PASS: shared NRO paths and manual records respect the configured console; dual-console ports remain installed.\n";
}
