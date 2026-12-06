#include "achievements.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <fstream>
#include <limits>
#include <map>
#include <sstream>

#include <toml.hpp>

#include "files.hpp"

namespace pz
{

namespace
{

std::optional<toml::table> readToml(const fs::path& path)
{
    std::ifstream in(path, std::ios::binary);
    if (!in)
        return std::nullopt;
    std::ostringstream text;
    text << in.rdbuf();
    try
    {
        return toml::parse(text.str(), path.string());
    }
    catch (const toml::parse_error&)
    {
        return std::nullopt; // half-written or not TOML: as if it weren't there
    }
}

bool isDirectory(const fs::path& path)
{
    std::error_code ec;
    return fs::is_directory(path, ec);
}

// <TitleID>.toml: eight hex digits.
bool isUnlockFile(const fs::path& path)
{
    const std::string name = path.filename().string();
    if (name.size() != 13 || path.extension() != ".toml")
        return false;
    return std::all_of(name.begin(), name.begin() + 8, [](unsigned char c) { return std::isxdigit(c) != 0; });
}

// The unlock file: the title's, else the newest one there.
std::optional<fs::path> unlockFile(const fs::path& dir, const std::string& titleId)
{
    if (!titleId.empty())
        return findPath(dir, titleId + ".toml");
    std::optional<fs::path> newest;
    fs::file_time_type newestTime;
    std::error_code ec;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
    {
        if (!isUnlockFile(it->path()))
            continue;
        std::error_code timeError;
        const auto time = it->last_write_time(timeError);
        if (!newest || time > newestTime)
        {
            newest     = it->path();
            newestTime = time;
        }
    }
    return newest;
}

// id -> Unix time (0: unknown). Both of the runtime's formats: [unlocked.<id>] filetime = <Windows FILETIME>, and the
// older unlocked = [<id>, ...].
std::map<uint32_t, int64_t> readUnlocks(const fs::path& path)
{
    std::map<uint32_t, int64_t> out;
    const auto table = readToml(path);
    if (!table)
        return out;
    if (const auto* unlocked = (*table)["unlocked"].as_table())
    {
        for (const auto& [key, value] : *unlocked)
        {
            const auto text = key.str();
            uint32_t id = 0;
            const auto parsed = std::from_chars(text.data(), text.data() + text.size(), id);
            if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size())
                continue;
            int64_t filetime = 0;
            if (const auto* entry = value.as_table())
                filetime = (*entry)["filetime"].value_or<int64_t>(0);
            // 100 ns steps since 1601 -> seconds since 1970
            out[id] = filetime > 0 ? filetime / 10000000 - 11644473600LL : 0;
        }
    }
    else if (const auto* list = (*table)["unlocked"].as_array())
    {
        for (const auto& node : *list)
            if (const auto* id = node.as_integer(); id && id->get() >= 0
                && id->get() <= std::numeric_limits<uint32_t>::max())
                out[static_cast<uint32_t>(id->get())] = 0;
    }
    return out;
}

// names.toml's key for `language`: label_german, ... (the Xbox languages fnxf_xiii writes).
std::string xboxLanguage(const std::string& language)
{
    const std::string base = language.substr(0, language.find('-'));
    if (base == "de")
        return "german";
    if (base == "fr")
        return "french";
    if (base == "es")
        return "spanish";
    if (base == "it")
        return "italian";
    if (base == "ja")
        return "japanese";
    if (base == "pt")
        return "portuguese";
    if (base == "zh")
        return language == "zh-Hant" || language.rfind("zh-Hant-", 0) == 0
                || language == "zh-TW" || language == "zh-HK" || language == "zh-MO"
            ? "tchinese" : "schinese";
    if (base == "ru")
        return "russian";
    if (base == "pl")
        return "polish";
    if (base == "ko")
        return "korean";
    return "english";
}

// `field` (label, description, locked) in `language`, else English, else any language the entry has.
std::string text(const toml::table& entry, const std::string& field, const std::string& language)
{
    for (const std::string& lang : { language, std::string("english") })
        if (auto value = entry[field + "_" + lang].value<std::string>(); value && !value->empty())
            return *value;
    for (const auto& [key, value] : entry)
        if (key.str().rfind(field + "_", 0) == 0)
            if (const auto* str = value.as_string(); str && !str->get().empty())
                return str->get();
    return "";
}

// The achievements folders under `folder`: its own, then one in each folder directly inside it.
std::vector<fs::path> achievementDirs(const fs::path& folder)
{
    std::vector<fs::path> out;
    if (auto own = findPath(folder, "achievements"); own && isDirectory(*own))
        out.push_back(*own);
    std::error_code ec;
    for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec))
        if (isDirectory(it->path()))
            if (auto inside = findPath(it->path(), "achievements"); inside && isDirectory(*inside))
                out.push_back(*inside);
    return out;
}

// Where the port's files are on the card. Never the card's root or switch/ itself.
std::vector<fs::path> portFolders(const Port& port, const std::optional<InstallRecord>& record)
{
    std::vector<fs::path> out;
    const auto add = [&](const fs::path& folder) {
        const fs::path root = config().sdRoot;
        if (folder.empty() || folder == root || folder == root / "switch" || !isDirectory(folder))
            return;
        if (std::find(out.begin(), out.end(), folder) == out.end())
            out.push_back(folder);
    };
    if (port.manifest)
    {
        if (!port.manifest->binary.empty())
            add(sdPath(port.manifest->binary).parent_path());
        if (port.manifest->gameData)
            add(sdPath(port.manifest->gameData->dir));
    }
    if (record)
        for (const auto& file : record->files)
            if (fs::path(file).extension() == ".nro")
                add((config().sdRoot / file).parent_path());
    return out;
}

} // namespace

std::optional<Achievements> findAchievements(const Port& port, const std::optional<InstallRecord>& record,
    const std::string& language)
{
    // The first achievements folder with names.toml, else the first with an unlock file.
    std::optional<fs::path> dir, names;
    for (const auto& folder : portFolders(port, record))
    {
        for (const auto& candidate : achievementDirs(folder))
        {
            if (auto found = findPath(candidate, "names.toml"))
            {
                dir   = candidate;
                names = found;
                break;
            }
            if (!dir && unlockFile(candidate, ""))
                dir = candidate;
        }
        if (names)
            break;
    }
    if (!dir)
        return std::nullopt;

    Achievements out;
    out.folder = dir->lexically_relative(config().sdRoot).generic_string();

    std::optional<toml::table> namesTable;
    if (names)
        namesTable = readToml(*names);
    const std::string titleId = namesTable ? (*namesTable)["title_id"].value_or<std::string>("") : "";
    std::map<uint32_t, int64_t> unlocks;
    if (auto file = unlockFile(*dir, titleId))
        unlocks = readUnlocks(*file);

    if (const toml::array* list = namesTable ? (*namesTable)["achievements"].as_array() : nullptr)
    {
        out.named = true;
        const std::string lang = xboxLanguage(language);
        for (const auto& node : *list)
        {
            const auto* entry = node.as_table();
            if (!entry)
                continue;
            const auto* id = (*entry)["id"].as_integer();
            if (!id || id->get() < 0 || id->get() > std::numeric_limits<uint32_t>::max())
                continue;
            Achievement a;
            a.id         = static_cast<uint32_t>(id->get());
            a.gamerscore = uint32_t((*entry)["gamerscore"].value_or<int64_t>(0));
            a.label = text(*entry, "label", lang);
            if (auto unlocked = unlocks.find(a.id); unlocked != unlocks.end())
            {
                a.unlockedAt  = unlocked->second;
                a.description = text(*entry, "description", lang);
            }
            else
                a.description = text(*entry, "locked", lang);
            out.list.push_back(std::move(a));
        }
    }
    else
        for (const auto& [id, when] : unlocks)
        {
            Achievement a;
            a.id         = id;
            a.unlockedAt = when;
            out.list.push_back(std::move(a));
        }

    if (out.list.empty() && unlocks.empty() && !out.named)
        return std::nullopt;
    for (const auto& a : out.list)
    {
        out.totalGamerscore += a.gamerscore;
        if (a.unlockedAt >= 0)
        {
            out.unlocked++;
            out.gamerscore += a.gamerscore;
        }
    }
    std::stable_sort(out.list.begin(), out.list.end(), [](const Achievement& a, const Achievement& b) {
        if ((a.unlockedAt >= 0) != (b.unlockedAt >= 0))
            return a.unlockedAt >= 0;
        if (a.unlockedAt >= 0 && a.unlockedAt != b.unlockedAt)
            return a.unlockedAt > b.unlockedAt;
        return a.id < b.id;
    });
    return out;
}

} // namespace pz
