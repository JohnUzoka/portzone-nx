#include "catalog.hpp"

#include <algorithm>
#include <fstream>
#include <map>
#include <sstream>
#include <tuple>

#include <borealis/core/assets.hpp>
#include <borealis/core/i18n.hpp>
#include <borealis/core/logger.hpp>

#include "config.hpp"
#include "http.hpp"

namespace pz
{

using nlohmann::json;
using namespace brls::literals;

namespace
{

    bool readFile(const fs::path& path, std::string& out)
    {
        std::ifstream file(path, std::ios::binary);
        if (!file)
            return false;
        std::ostringstream text;
        text << file.rdbuf();
        out = text.str();
        return true;
    }

    void writeFile(const fs::path& path, const std::string& text)
    {
        std::error_code ec;
        fs::create_directories(path.parent_path(), ec);
        std::ofstream(path, std::ios::binary) << text;
    }

    fs::path cacheDir() { return dataDir() / "cache"; }

    std::string repoPath(const std::string& url) { return url.substr(std::string("https://github.com/").size()); }

    bool isUrl(const std::string& s) { return s.rfind("http://", 0) == 0 || s.rfind("https://", 0) == 0; }

    // A file of the store's, by its path beside ports.json (config().indexUrl): a URL, or a local path when the
    // index is a local file.
    std::string storeLocation(const std::string& relative)
    {
        const std::string& index = config().indexUrl;
        return isUrl(index) ? index.substr(0, index.rfind('/') + 1) + relative :
                              (fs::absolute(index).parent_path() / relative).string();
    }

    // `json` (a port's install file) into the port, or the reason it can't be used. On a Switch 2, its "switch2" keys
    // replace the top-level ones (a separate Switch 2 build); `manifestJson` keeps the file as it is.
    void setManifest(Port& port, const json& document)
    {
        port.manifestJson = document;
        try
        {
            json effective = document;
            if (config().console == "switch2" && document.is_object() && document.contains("switch2"))
                for (const auto& [key, value] : document.at("switch2").items())
                    effective[key] = value;
            port.manifest = parseManifest(effective);
        }
        catch (const std::exception& e)
        {
            port.manifest.reset();
            port.manifestError = std::string("portzone.json: ") + e.what();
        }
    }

    // `location` (a store file's URL, or a local path) for a store file saved as `name`: from GitHub (saved for
    // offline use), else the copy saved last time, else the one built into PortZone.
    bool readStoreFile(const std::string& location, const std::string& name, std::string& text, Catalog::Source& source,
        std::string& error)
    {
        if (!isUrl(location))
        {
            if (readFile(location, text))
                return true;
            error = brls::getStr("portzone/errors/could_not_read", location);
            return false;
        }
        const fs::path cached = cacheDir() / name;
        const auto response   = http::get(location);
        if (response.ok())
        {
            text   = response.body;
            source = Catalog::Source::Network;
            writeFile(cached, text);
            return true;
        }
        if (readFile(cached, text))
        {
            source = Catalog::Source::Cache;
            return true;
        }
        if (readFile(std::string(BRLS_ASSET("")) + name, text))
        {
            source = Catalog::Source::BuiltIn;
            return true;
        }
        error = brls::getStr("portzone/errors/could_not_load", location,
            response.error.empty() ? "HTTP " + std::to_string(response.status) : response.error);
        return false;
    }

} // namespace

Section Port::section() const
{
    if (!manifest)
        return Section::Manual;
    if (manifest->gameData && manifest->gameData->prepare && manifest->gameData->prepare->where == "pc")
        return manifest->installSteps.empty() ? Section::BuildOnPc : Section::PrepareOnPc;
    return Section::EasySetup;
}

std::string sectionName(Section section)
{
    switch (section)
    {
        case Section::EasySetup: return "portzone/kinds/easy_setup"_i18n;
        case Section::PrepareOnPc: return "portzone/kinds/prepare_on_pc"_i18n;
        case Section::BuildOnPc: return "portzone/kinds/build_on_pc"_i18n;
        case Section::Manual: break;
    }
    return "portzone/kinds/manual"_i18n;
}

const std::string& Port::description() const
{
    return manifest && !manifest->description.empty() ? manifest->description : info.description;
}

std::string Port::iconUrl() const
{
    const std::string repo = repoPath(info.url);
    if (manifest && !manifest->icon.empty())
        return "https://raw.githubusercontent.com/" + repo + "/HEAD/" + manifest->icon;
    if (!info.icon.empty())
        return info.icon;
    if (!storeIcon.empty())
        return storeIcon;
    return "https://github.com/" + repo.substr(0, repo.find('/')) + ".png?size=256";
}

std::string Port::bannerUrl() const
{
    if (manifest && !manifest->banner.empty())
        return "https://raw.githubusercontent.com/" + repoPath(info.url) + "/HEAD/" + manifest->banner;
    return info.banner;
}

const std::string& Port::originalPlatform() const
{
    return manifest && !manifest->platform.original.empty() ? manifest->platform.original : info.platform.original;
}

std::vector<std::string> Port::runsOn() const
{
    if (manifest && !manifest->platform.runsOn.empty())
        return manifest->platform.runsOn;
    if (!info.platform.runsOn.empty())
        return info.platform.runsOn;
    return { "switch" };
}

bool Port::runsHere() const
{
    const auto consoles = runsOn();
    return std::find(consoles.begin(), consoles.end(), config().console) != consoles.end();
}

std::string Port::defaultFolder() const
{
    const std::string repo = repoPath(info.url);
    return "sdmc:/switch/" + repo.substr(repo.find('/') + 1);
}

Catalog& Catalog::get()
{
    static Catalog instance;
    return instance;
}

const Port* Catalog::find(const std::string& id) const
{
    for (const auto& port : ports)
        if (port.info.id == id)
            return &port;
    return nullptr;
}

Catalog::Loaded Catalog::fetch()
{
    const std::string& url = config().indexUrl;
    Loaded result;
    std::string text;
    if (!readStoreFile(url, "ports.json", text, result.source, result.error))
        return result;

    std::vector<IndexEntry> entries;
    try
    {
        entries = parseIndex(json::parse(text));
    }
    catch (const std::exception& e)
    {
        result.error = brls::getStr("portzone/errors/invalid_list", e.what());
        return result;
    }

    // Every port's install file, in one file beside ports.json; without it every port is a manual install.
    std::map<std::string, json> manifests;             // id -> its install file (a portzone.json)
    std::map<std::string, std::string> storeIcons;     // id -> the store's SteamGridDB icon ("art")
    std::map<std::string, std::pair<int64_t, int64_t>> storeDates; // id -> (added, updated), Unix time
    std::string indexText, indexError;
    Source indexSource = result.source;
    if (readStoreFile(storeLocation("manifests.json"), "manifests.json", indexText, indexSource, indexError))
    {
        try
        {
            // Named: a temporary in the loop's range would be destroyed before the loop runs.
            const json index = json::parse(indexText);
            for (const auto& [id, entry] : index.at("manifests").items())
                manifests[id] = entry.at("portzone");
            if (const auto art = index.find("art"); art != index.end() && art->is_object())
                for (const auto& [id, icon] : art->items())
                    if (icon.is_string() && icon.get<std::string>().rfind("https://", 0) == 0)
                        storeIcons[id] = icon.get<std::string>();
            if (const auto dates = index.find("dates"); dates != index.end() && dates->is_object())
                for (const auto& [id, entry] : dates->items())
                {
                    const auto time = [&entry](const char* key) -> int64_t {
                        const auto found = entry.find(key);
                        return found != entry.end() && found->is_number_integer() ? found->get<int64_t>() : 0;
                    };
                    if (entry.is_object())
                        storeDates[id] = { time("added"), time("updated") };
                }
        }
        catch (const std::exception& e)
        {
            brls::Logger::error("manifests.json: {}", e.what());
        }
    }
    else
        brls::Logger::error("{}", indexError);

    std::vector<Port>& loaded = result.ports;
    loaded.resize(entries.size());
    for (size_t i = 0; i < entries.size(); i++)
    {
        Port& port = loaded[i];
        port.info  = entries[i];
        if (const auto icon = storeIcons.find(port.info.id); icon != storeIcons.end())
            port.storeIcon = icon->second;
        if (const auto dates = storeDates.find(port.info.id); dates != storeDates.end())
            std::tie(port.added, port.updated) = dates->second;
        const fs::path draft = config().draftsDir.empty() ? fs::path() : config().draftsDir / (port.info.id + ".json");
        std::string draftText;
        if (!draft.empty() && readFile(draft, draftText))
        {
            try
            {
                setManifest(port, json::parse(draftText));
            }
            catch (const std::exception& e)
            {
                port.manifestError = std::string("portzone.json: ") + e.what();
            }
        }
        else if (const auto found = manifests.find(port.info.id); found != manifests.end())
            setManifest(port, found->second);
    }

    std::sort(loaded.begin(), loaded.end(), [](const Port& a, const Port& b) { return lower(a.info.title) < lower(b.info.title); });
    return result;
}

std::optional<Port> Catalog::fresher(const Port& port)
{
    // A --drafts file is the one being tried: nothing replaces it.
    if (!config().draftsDir.empty() && fs::exists(config().draftsDir / (port.info.id + ".json")))
        return std::nullopt;
    const std::string location = storeLocation("ports/" + port.info.id + ".json");
    Port updated               = port;
    std::string text;
    bool missing = false; // the store has no install file for it (any more)
    if (isUrl(location))
    {
        const auto response = http::get(location);
        missing             = response.error.empty() && response.status == 404;
        if (!missing && !response.ok())
            return std::nullopt;
        text = response.body;
    }
    else
        missing = !readFile(location, text);
    if (missing)
    {
        if (port.manifestJson.is_null())
            return std::nullopt;
        updated.manifest.reset();
        updated.manifestJson = nullptr;
        updated.manifestError.clear();
        return updated;
    }
    json document;
    try
    {
        document = json::parse(text);
    }
    catch (const std::exception& e)
    {
        updated.manifestError = std::string("portzone.json: ") + e.what();
        return updated;
    }
    if (document == port.manifestJson)
        return std::nullopt;
    updated.manifestError.clear();
    setManifest(updated, document);
    return updated;
}

void Catalog::apply(Loaded loaded)
{
    ports  = std::move(loaded.ports);
    source = loaded.source;
}

void Catalog::replace(Port port)
{
    for (auto& existing : ports)
        if (existing.info.id == port.info.id)
            existing = std::move(port);
}

void Catalog::reapply()
{
    for (auto& port : ports)
        if (!port.manifestJson.is_null())
        {
            port.manifestError.clear();
            setManifest(port, json(port.manifestJson));
        }
}

} // namespace pz
