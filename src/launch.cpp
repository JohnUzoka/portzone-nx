#include "launch.hpp"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <optional>

#include <borealis.hpp>
#ifdef __SWITCH__
#include <switch.h>
#endif
#ifdef PORTZONE_SWITCH1_FORWARDER
extern "C" u32 __nx_applet_exit_mode;
#endif

#include "catalog.hpp"
#include "config.hpp"
#include "forwarder.hpp"
#include "installer.hpp"
#include "http.hpp"
#include "threads.hpp"

namespace pz::launch
{
namespace
{
std::string nextPath;
std::optional<bool> shutdownState;

void showLaunchError(const std::string& error)
{
    std::fprintf(stderr, "%s\n", error.c_str());
#ifdef __SWITCH__
    if (R_FAILED(appletInitialize()))
        return;
    if (R_FAILED(hidInitialize()))
    {
        appletExit();
        return;
    }
    consoleInit(nullptr);
    std::printf("PortZone could not launch the game.\n\n%s\n\nPress A, B or + to return.\n", error.c_str());
    PadState pad;
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    padInitializeDefault(&pad);
    while (appletMainLoop())
    {
        padUpdate(&pad);
        if (padGetButtonsDown(&pad) & (HidNpadButton_A | HidNpadButton_B | HidNpadButton_Plus))
            break;
        consoleUpdate(nullptr);
    }
    consoleExit(nullptr);
    hidExit();
    appletExit();
#endif
}

void abortLaunch(const std::string& error, bool fullExit)
{
#ifdef PORTZONE_SWITCH1_FORWARDER
    if (fullExit)
        __nx_applet_exit_mode = 1;
#else
    (void)fullExit;
#endif
    auto* dialog = new brls::Dialog(brls::getStr("portzone/port/launch_failed", error));
    dialog->setCancelable(false);
    dialog->addButton(brls::getStr("portzone/port/close_app"), [] { brls::Application::quit(); });
    dialog->open();
}
}

bool shutdownWorkers()
{
    if (!shutdownState)
    {
        http::stopAll();
        shutdownState = stopBackground(15);
    }
    return *shutdownState;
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
    if (!shutdownWorkers())
    {
        abortLaunch("Background workers did not stop. The game was not launched.", true);
        return "";
    }
    nextPath = path.generic_string();
    brls::Application::quit();
    return "";
#else
    (void)nroPath;
    (void)requiresFullMemory;
    return "Launching Switch homebrew is only available on the console.";
#endif
}

std::string requestForwarder(const std::string& portId)
{
    const std::string error = forwarder::checkLaunch(portId);
    if (!error.empty())
        return error;
    if (!shutdownWorkers())
    {
        abortLaunch("Background workers did not stop. The shortcut was not launched.", true);
        return "";
    }
    // The application launch request must be sent while this window still has foreground rights.
    const std::string launchError = forwarder::launchInstalled(portId);
    if (!launchError.empty())
    {
        abortLaunch(launchError, false);
        return "";
    }
    nextPath.clear();
    brls::Application::quit();
    return "";
}

std::string requestExternal(const forwarder::ExternalShortcut& shortcut)
{
    const std::string error = forwarder::checkExternalLaunch(shortcut);
    if (!error.empty())
        return error;
    if (!shutdownWorkers())
    {
        abortLaunch("Background workers did not stop. The shortcut was not launched.", true);
        return "";
    }
    const std::string launchError = forwarder::launchExternal(shortcut);
    if (!launchError.empty())
    {
        abortLaunch(launchError, false);
        return "";
    }
    nextPath.clear();
    brls::Application::quit();
    return "";
}

bool finish(bool workersStopped)
{
    if (nextPath.empty())
        return true;
    if (!workersStopped)
    {
        showLaunchError("Launch cancelled: background workers did not stop.");
        return false;
    }
#ifdef __SWITCH__
    const std::string argv = "\"" + nextPath + "\"";
    const Result result = envSetNextLoad(nextPath.c_str(), argv.c_str());
    if (R_FAILED(result))
    {
        char error[96];
        std::snprintf(error, sizeof(error), "Loader handoff failed: 0x%08X", result);
        showLaunchError(error);
        return false;
    }
#endif
    return true;
}
} // namespace pz::launch
