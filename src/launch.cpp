#include "launch.hpp"

#include <algorithm>
#include <cstdio>
#include <fstream>

#include <borealis.hpp>
#ifdef __SWITCH__
#include <switch.h>
#endif

#include "catalog.hpp"
#include "config.hpp"
#include "installer.hpp"

namespace pz::launch
{
namespace
{
std::string nextPath;
}

std::vector<std::string> binaries(const Port& port)
{
    std::vector<std::string> out;
    const auto add = [&](const std::string& path) {
        std::error_code ec;
        if (endsWithNoCase(path, ".nro") && fs::is_regular_file(sdPath(path), ec)
            && std::find(out.begin(), out.end(), path) == out.end())
            out.push_back(path);
    };
    if (port.manifest)
        add(port.manifest->binary);
    if (auto record = loadRecord(port.info.id))
        for (const auto& file : record->files)
            add("sdmc:/" + file);
    return out;
}

std::string request(const std::string& nroPath, bool requiresFullMemory)
{
#ifdef __SWITCH__
    if (!envHasNextLoad())
        return "This homebrew loader cannot launch another NRO.";
    if (requiresFullMemory && appletGetAppletType() != AppletType_Application
        && appletGetAppletType() != AppletType_SystemApplication)
        return "This game needs full memory. Reopen PortZone by holding R while starting a game, or use a dedicated forwarder.";
    if (nroPath.empty() || nroPath.size() >= 512 || nroPath.find_first_of("\"\r\n") != std::string::npos
        || nroPath.find('\0') != std::string::npos || !endsWithNoCase(nroPath, ".nro"))
        return "Invalid NRO path.";
    const fs::path path = sdPath(nroPath).lexically_normal();
    const auto relative = path.lexically_relative(config().sdRoot);
    if (relative.empty() || relative.is_absolute() || *relative.begin() == "..")
        return "The NRO must be on the SD card.";
    std::ifstream file(path, std::ios::binary);
    char magic[4]{};
    file.seekg(0x10);
    file.read(magic, sizeof(magic));
    if (!file || std::string(magic, sizeof(magic)) != "NRO0")
        return "The selected file is not a readable NRO.";
    nextPath = path.generic_string();
    brls::Application::quit();
    return "";
#else
    (void)nroPath;
    (void)requiresFullMemory;
    return "Launching Switch homebrew is only available on the console.";
#endif
}

bool finish(bool workersStopped)
{
    if (nextPath.empty())
        return true;
    if (!workersStopped)
    {
        std::fprintf(stderr, "Launch cancelled: background workers did not stop.\n");
        return false;
    }
#ifdef __SWITCH__
    const std::string argv = "\"" + nextPath + "\"";
    const Result result = envSetNextLoad(nextPath.c_str(), argv.c_str());
    if (R_FAILED(result))
    {
        std::fprintf(stderr, "Loader handoff failed: 0x%08X\n", result);
        return false;
    }
#endif
    return true;
}
} // namespace pz::launch
