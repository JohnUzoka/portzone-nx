#include "settings.hpp"

#include <fstream>

#include <json.hpp>

#include "config.hpp"

namespace pz
{

namespace
{
    fs::path settingsPath() { return dataDir() / "settings.json"; }

    // settings.json's "sort" value for each Settings::sortOrder.
    constexpr const char* SORT_NAMES[] = { "name", "name-desc", "system", "updated", "added" };
    constexpr int SORT_COUNT           = int(sizeof(SORT_NAMES) / sizeof(SORT_NAMES[0]));

    // `object`'s "<key>" as list filters; anything missing or of the wrong type stays at its default.
    ListFilters readFilters(const nlohmann::json& object, const char* key)
    {
        ListFilters filters;
        const auto found = object.find(key);
        if (found == object.end() || !found->is_object())
            return filters;
        const auto field = [&found](const char* name) {
            const auto value = found->find(name);
            return value == found->end() ? nullptr : &*value;
        };
        if (const auto* kind = field("kind"); kind && kind->is_number_integer())
            filters.kind = kind->get<int>();
        if (const auto* system = field("system"); system && system->is_string())
            filters.system = system->get<std::string>();
        if (const auto* console = field("console"); console && console->is_string())
            filters.console = console->get<std::string>() == "switch2" ? "switch2" :
                              console->get<std::string>() == "switch"  ? "switch" : "";
        if (const auto* favorites = field("favorites"); favorites && favorites->is_boolean())
            filters.favorites = favorites->get<bool>();
        return filters;
    }

    nlohmann::json filtersJson(const ListFilters& filters)
    {
        return { { "kind", filters.kind }, { "system", filters.system }, { "console", filters.console },
            { "favorites", filters.favorites } };
    }
} // namespace

Settings& settings()
{
    static Settings instance;
    return instance;
}

void loadSettings()
{
    settings().shortcutAddressBits = 36;
    settings().shortcutCpuCores = 3;
    // Before last_version existed, or before any setting was saved: an earlier PortZone left its cache.
    std::error_code ec;
    if (fs::exists(dataDir() / "cache", ec))
        settings().lastVersion = "0";
    std::ifstream file(settingsPath());
    if (!file)
        return;
    try
    {
        const auto json       = nlohmann::json::parse(file);
        settings().lightTheme = json.value("theme", "dark") == "light";
        settings().gridView   = json.value("view", "cards") == "grid";
        settings().checkUpdates = json.value("check_updates", true);
        settings().testBuilds   = json.value("test_builds", std::set<std::string>());
        settings().favorites    = json.value("favorites", std::set<std::string>());
        settings().seen         = json.value("seen", std::set<std::string>());
        settings().browseFilters = settings().installedFilters = ListFilters();
        if (const auto filters = json.find("filters"); filters != json.end() && filters->is_object())
        {
            settings().browseFilters    = readFilters(*filters, "browse");
            settings().installedFilters = readFilters(*filters, "installed");
        }
        const std::string sort  = json.value("sort", "name");
        settings().sortOrder    = 0;
        for (int i = 0; i < SORT_COUNT; i++)
            if (sort == SORT_NAMES[i])
                settings().sortOrder = i;
        const std::string console = json.value("console", "");
        settings().console      = console == "switch" || console == "switch2" ? console : "";
        settings().language     = json.value("language", "");
        settings().lastVersion  = json.value("last_version", std::string("0"));
        const auto bits = json.find("shortcut_address_bits");
        if (bits != json.end() && bits->is_number_integer() && (*bits == 32 || *bits == 36 || *bits == 39))
            settings().shortcutAddressBits = bits->get<int>();
        const auto cores = json.find("shortcut_cpu_cores");
        if (cores != json.end() && cores->is_number_integer() && (*cores == 3 || *cores == 4))
            settings().shortcutCpuCores = cores->get<int>();
    }
    catch (const std::exception&)
    {
        // A damaged file: keep the defaults; the next save replaces it.
    }
}

void saveSettings()
{
    const nlohmann::json json = {
        { "theme", settings().lightTheme ? "light" : "dark" },
        { "view", settings().gridView ? "grid" : "cards" },
        { "check_updates", settings().checkUpdates },
        { "test_builds", settings().testBuilds },
        { "favorites", settings().favorites },
        { "seen", settings().seen },
        { "filters", { { "browse", filtersJson(settings().browseFilters) },
                         { "installed", filtersJson(settings().installedFilters) } } },
        { "sort", SORT_NAMES[settings().sortOrder >= 0 && settings().sortOrder < SORT_COUNT ? settings().sortOrder : 0] },
        { "console", settings().console },
        { "language", settings().language },
        { "last_version", settings().lastVersion },
        { "shortcut_address_bits", settings().shortcutAddressBits },
        { "shortcut_cpu_cores", settings().shortcutCpuCores },
    };
    std::ofstream(settingsPath()) << json.dump(2) << "\n";
}

} // namespace pz
