#include "config.hpp"
#include "settings.hpp"
#include <json.hpp>
#include <cassert>
#include <fstream>
#include <iostream>

int main(int argc, char** argv)
{
    assert(argc == 2);
    char app[] = "shortcut-settings-check";
    char option[] = "--sd";
    char* args[] = { app, option, argv[1] };
    assert(pz::parseArgs(3, args).empty());
    const auto file = pz::dataDir() / "settings.json";
    const auto load = [&](const nlohmann::json& json) {
        std::ofstream stream(file);
        stream << json.dump();
        stream.close();
        assert(stream.good());
        pz::loadSettings();
    };
    load(nlohmann::json::object());
    assert(pz::settings().shortcutAddressBits == 36 && pz::settings().shortcutCpuCores == 3);
    for (int bits : {32, 36, 39})
        for (int cores : {3, 4})
        {
            load({{"shortcut_address_bits", bits}, {"shortcut_cpu_cores", cores}});
            assert(pz::settings().shortcutAddressBits == bits && pz::settings().shortcutCpuCores == cores);
            pz::saveSettings();
            pz::settings().shortcutAddressBits = 0;
            pz::settings().shortcutCpuCores = 0;
            pz::loadSettings();
            assert(pz::settings().shortcutAddressBits == bits && pz::settings().shortcutCpuCores == cores);
        }
    const nlohmann::json invalid[] = {
        {{"shortcut_address_bits", -1}, {"shortcut_cpu_cores", -1}},
        {{"shortcut_address_bits", 99}, {"shortcut_cpu_cores", 5}},
        {{"shortcut_address_bits", "39"}, {"shortcut_cpu_cores", "4"}},
        {{"shortcut_address_bits", 32.0}, {"shortcut_cpu_cores", 4.0}},
        {{"shortcut_address_bits", (uint64_t{1} << 32) + 39}, {"shortcut_cpu_cores", (uint64_t{1} << 32) + 4}}
    };
    for (const auto& json : invalid)
    {
        load(json);
        assert(pz::settings().shortcutAddressBits == 36 && pz::settings().shortcutCpuCores == 3);
    }
    std::cout << "PASS: legacy defaults 36-bit/3 cores, all supported combinations persist, invalid values cannot enable unsafe settings.\n";
}
