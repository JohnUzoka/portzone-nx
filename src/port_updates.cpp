#include "port_updates.hpp"

#include "config.hpp"
#include "files.hpp"

namespace pz::portupdates
{

std::string newerTag(const Port& port, const InstallRecord& record, const std::vector<github::Release>& releases,
    bool prerelease)
{
    if (port.manifest)
    {
        if (port.manifest->installSteps.empty())
            return "";
        std::vector<std::string> suffixes;
        for (const auto& step : port.manifest->installSteps)
            suffixes.push_back(step.asset);
        const auto picked = github::pickRelease(releases, suffixes, prerelease || port.manifest->prerelease);
        return picked && picked->release.tag != record.tag ? picked->release.tag : "";
    }
    // A manual install: the newest release, when it still has the file the player picked.
    const github::Release* newest = github::latest(releases, prerelease);
    if (!newest || newest->tag == record.tag)
        return "";
    for (const auto& asset : newest->assets)
        if (asset.name == record.asset)
            return newest->tag;
    return "";
}

namespace
{

    // The tag of the release whose file named like the port's installed .nro has its SHA-256, or "". Only for a
    // port whose .nro is a release file as published (copied, not unpacked or renamed): anything else matches none.
    std::string tagOfInstalledFile(const Port& port, const std::vector<github::Release>& releases)
    {
        const fs::path binary = sdPath(port.manifest->binary);
        const std::string name = binary.filename().string();
        bool published = false; // a release has a file of that name with a SHA-256 to compare
        for (const auto& release : releases)
            for (const auto& asset : release.assets)
                published |= asset.name == name && !asset.sha256.empty();
        std::error_code ec;
        if (!published || !fs::is_regular_file(binary, ec) || fs::file_size(binary, ec) > HASH_LIMIT)
            return "";
        const std::string hash = sha256Of(binary);
        for (const auto& release : releases)
            for (const auto& asset : release.assets)
                if (asset.name == name && lower(asset.sha256) == hash)
                    return release.tag;
        return "";
    }

} // namespace

Checked check(const std::vector<Port>& ports, const std::set<std::string>& testBuilds)
{
    Checked out;
    for (const Port& port : ports)
    {
        if (!port.runsHere())
            continue;
        auto record = loadRecord(port.info.id);
        std::error_code ec;
        const bool outside = !record && port.manifest && !port.manifest->installSteps.empty() &&
            fs::exists(sdPath(port.manifest->binary), ec);
        if (!record && !outside)
            continue;
        const github::Releases releases = github::fetchReleases(port.info.url);
        if (!releases.error.empty())
        {
            out.failed++;
            continue;
        }
        if (outside)
        {
            const std::string tag = tagOfInstalledFile(port, releases.releases);
            if (tag.empty())
                continue; // its version can't be told
            out.detected[port.info.id] = tag;
            record = InstallRecord{ port.info.id, tag, "", "", {} };
        }
        const std::string tag = newerTag(port, *record, releases.releases, testBuilds.count(port.info.id) > 0);
        if (!tag.empty())
            out.found[port.info.id] = tag;
    }
    return out;
}

std::map<std::string, std::string>& found()
{
    static std::map<std::string, std::string> instance;
    return instance;
}

std::map<std::string, std::string>& detected()
{
    static std::map<std::string, std::string> instance;
    return instance;
}

std::string installedTag(const std::string& id)
{
    if (const auto record = loadRecord(id))
        return record->tag;
    const auto it = detected().find(id);
    return it == detected().end() ? "" : it->second;
}

std::string pending(const std::string& id)
{
    const auto it = found().find(id);
    if (it == found().end())
        return "";
    const std::string tag = installedTag(id);
    return !tag.empty() && tag != it->second ? it->second : "";
}

size_t count()
{
    size_t n = 0;
    for (const auto& entry : found())
        n += !pending(entry.first).empty();
    return n;
}

} // namespace pz::portupdates
