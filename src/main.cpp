#include <borealis.hpp>
#include <cstdio>
#include <cstdlib>
#ifdef PORTZONE_EMULATOR_BUILD
#include <switch.h>
#endif

#include "config.hpp"
#include "http.hpp"
#include "languages.hpp"
#include "launch.hpp"
#include "settings.hpp"
#include "threads.hpp"
#include "ui/home.hpp"

int main(int argc, char* argv[])
{
    const std::string argsError = pz::parseArgs(argc, argv);
    if (!argsError.empty())
    {
        std::fprintf(stderr, "%s\n", argsError.c_str());
        return EXIT_FAILURE;
    }
    for (int i = 1; i < argc; i++)
        if (std::string(argv[i]) == "-d")
            brls::Logger::setLogLevel(brls::LogLevel::LOG_DEBUG);
#ifdef PORTZONE_EMULATOR_BUILD
    // Ryujinx prints svcOutputDebugString, where libnx sends stderr: the log goes to its console.
    consoleDebugInit(debugDevice_SVC);
    brls::Logger::setLogOutput(stderr);
    brls::Logger::setLogLevel(brls::LogLevel::LOG_DEBUG);
#endif

    pz::http::init();
    pz::loadSettings();
    if (!pz::config().consoleFixed && !pz::settings().console.empty())
        pz::config().console = pz::settings().console;

    // borealis loads the translations once, at start: the console's language (variants mapped to the translation
    // PortZone has), or the player's choice in About.
    brls::Platform::APP_LOCALE_DEFAULT = pz::appLanguage(pz::settings().language);
    brls::Logger::info("Language: {} (console: {})", brls::Platform::APP_LOCALE_DEFAULT, pz::systemLanguage());
    if (!brls::Application::init())
    {
        brls::Logger::error("Unable to init borealis");
        return EXIT_FAILURE;
    }
    brls::Application::createWindow("PortZone");
    pz::ui::applyTheme(pz::settings().lightTheme);
    brls::Application::setGlobalQuit(true);

    brls::Application::pushActivity(new pz::ui::HomeActivity());
    while (brls::Application::mainLoop())
        ;

    // A loader handoff must wait until every worker has released its heap-backed stack.
    pz::http::stopAll();
    const bool workersStopped = pz::stopBackground(15);
    pz::http::cleanup();
    return pz::launch::finish(workersStopped) ? EXIT_SUCCESS : EXIT_FAILURE;
}
