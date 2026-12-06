#include "external.hpp"
#include "target.hpp"
#include "program_reader.hpp"
#include "../config.hpp"
#include <json.hpp>
#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <fstream>
#include <map>
#include <memory>
#include <set>
#include <stdexcept>
#include <tuple>
#include <unistd.h>

namespace pz::forwarder::nx
{
namespace
{
using Json = nlohmann::json;
constexpr size_t MaxTitles = 2048;
constexpr size_t MaxCacheBytes = 8 * 1024 * 1024;
constexpr size_t MaxArgv = 2047; // The common hbloader/Sphaira loader has a 2048-byte argv buffer.
constexpr size_t MaxName = 511;
constexpr Result FsPathNotFound = MAKERESULT(2, 1);
constexpr Result LrProgramNotFound = MAKERESULT(8, 2);

void require(bool condition, const char* message)
{
    if (!condition) throw std::runtime_error(message);
}
void check(Result rc, const char* operation)
{
    if (R_SUCCEEDED(rc)) return;
    char message[256];
    std::snprintf(message, sizeof(message), "%s failed (0x%08X). Existing-shortcut recognition requires Switch 1 CFW access to ncm, ns, lr and fsp-srv; no installed content was changed.", operation, rc);
    throw std::runtime_error(message);
}
std::string hex(const void* data, size_t size)
{
    const auto* bytes = static_cast<const u8*>(data);
    constexpr char digits[] = "0123456789abcdef";
    std::string text(size * 2, '0');
    for (size_t i = 0; i < size; ++i) { text[i*2] = digits[bytes[i] >> 4]; text[i*2+1] = digits[bytes[i] & 15]; }
    return text;
}
std::string boundedPath(const char* path)
{
    const size_t size = strnlen(path, FS_MAX_PATH);
    require(size > 0 && size < FS_MAX_PATH, "The installed program has an invalid content path.");
    require(std::none_of(path, path + size, [](unsigned char c) { return c < 0x20 || c == 0x7F; }),
        "The installed program has an invalid content path.");
    return std::string(path, size);
}
bool validName(const std::string& name)
{
    return !name.empty() && name.size() <= MaxName && std::none_of(name.begin(), name.end(), [](unsigned char c) {
        return c < 0x20 || c == 0x7F;
    });
}
struct Storage
{
    NcmContentStorage content{};
    NcmContentMetaDatabase database{};
    LrLocationResolver resolver{};
    bool opened = false;
    FsFileSystem raw{};
    bool rawOpened = false;
    NcmStorageId storageId = NcmStorageId_None;
    ~Storage()
    {
        serviceClose(&resolver.s);
        fsFsClose(&raw);
        ncmContentMetaDatabaseClose(&database);
        ncmContentStorageClose(&content);
    }
    void open(NcmStorageId id)
    {
        if (opened) return;
        try {
            check(ncmOpenContentStorage(&content, id), "Opening installed content storage");
            check(ncmOpenContentMetaDatabase(&database, id), "Opening installed content metadata");
            check(lrOpenLocationResolver(id, &resolver), "Opening the installed program resolver");
            opened = true;
            storageId = id;
        } catch (...) {
            serviceClose(&resolver.s);
            ncmContentMetaDatabaseClose(&database);
            ncmContentStorageClose(&content);
            throw;
        }
    }
    FsFileSystem& rawContent()
    {
        if (!rawOpened) {
            check(fsOpenContentStorageFileSystem(&raw, storageId == NcmStorageId_SdCard ? FsContentStorageId_SdCard : FsContentStorageId_User),
                "Opening registered content read-only");
            rawOpened = true;
        }
        return raw;
    }
};
struct Inspection
{
    std::array<Storage, 2> storages;
    LrRegisteredLocationResolver registered{};
    bool lr = false;
    std::array<u8, 32> key{};
    bool crypto = false, keyReady = false;
    ~Inspection()
    {
        std::memset(key.data(), 0, key.size());
        if (crypto) splCryptoExit();
        serviceClose(&registered.s);
        if (lr) lrExit();
    }
    void open()
    {
        check(lrInitialize(), "Opening location resolver services"); lr = true;
        check(lrOpenRegisteredLocationResolver(&registered), "Opening the registered program resolver");
    }
    const std::array<u8, 32>& headerKey()
    {
        if (!keyReady) {
            check(splCryptoInitialize(), "Opening forwarder header cryptography");
            crypto = true;
            check(deriveHeaderKey(key), "Deriving the installed forwarder's header key");
            keyReady = true;
        }
        return key;
    }
    Storage& storage(NcmStorageId id)
    {
        require(id == NcmStorageId_SdCard || id == NcmStorageId_BuiltInUser,
            "Only installed SD or internal-user-storage forwarders can be recognized.");
        Storage& out = storages[id == NcmStorageId_SdCard ? 0 : 1];
        out.open(id);
        return out;
    }
};
struct Identity
{
    Json fields;
    std::string fingerprint, programPath;
    NcmStorageId storageId = NcmStorageId_None;
    NcmContentInfo program{};
    bool inspectable = false;
    bool redirected = false;
};
Identity identify(Service* manager, Inspection& inspection, const NsApplicationRecord& application)
{
    Identity out;
    // Include NS's installed generation, every selected meta key and program/control IDs. The cache
    // never assumes that a display name, a title ID alone, or a surviving LR redirection is identity.
    out.fields = {{"lastUpdated", application.last_updated}, {"attributes", application.attributes},
        {"lastEvent", application.last_event}, {"records", Json::array()}};
    std::array<ContentStorageRecord, 32> records{};
    s32 count = 0;
    check(listRecords(manager, application.application_id, records.data(), records.size(), &count), "Reading installed application content records");
    require(count > 0 && count < static_cast<s32>(records.size()), "The installed title has missing or too many content records.");
    std::sort(records.begin(), records.begin() + count, [](const auto& a, const auto& b) {
        return std::make_tuple(a.storage_id, a.key.id, a.key.type, a.key.version, a.key.install_type) <
            std::make_tuple(b.storage_id, b.key.id, b.key.type, b.key.version, b.key.install_type);
    });
    for (s32 i = 0; i < count; ++i) {
        const auto& record = records[i];
        out.fields["records"].push_back({{"storageId", record.storage_id}, {"id", record.key.id},
            {"version", record.key.version}, {"type", record.key.type}, {"installType", record.key.install_type}});
    }
    // Application patches can change executable behavior even when their RomFS looks like the base.
    // Decline updates, multi-program and ambiguous/multi-storage registrations rather than guessing.
    const auto& record = records[0];
    if (count == 1 && record.key.id == application.application_id && record.key.type == NcmContentMetaType_Application &&
        record.key.install_type == NcmContentInstallType_Full &&
        (record.storage_id == NcmStorageId_SdCard || record.storage_id == NcmStorageId_BuiltInUser)) {
        out.storageId = static_cast<NcmStorageId>(record.storage_id);
        Storage& storage = inspection.storage(out.storageId);
        bool exists = false;
        check(ncmContentMetaDatabaseHas(&storage.database, &exists, &record.key), "Checking installed program metadata");
        require(exists, "The shortcut's installed metadata has disappeared.");
        std::array<NcmContentInfo, 64> infos{};
        s32 written = 0;
        check(ncmContentMetaDatabaseListContentInfo(&storage.database, &written, infos.data(), infos.size(), &record.key, 0),
            "Reading installed program content identifiers");
        require(written > 0 && written < static_cast<s32>(infos.size()), "The installed program has unsupported or oversized content metadata.");
        size_t programs = 0;
        out.fields["contents"] = Json::array();
        for (s32 i = 0; i < written; ++i) {
            const auto& info = infos[i];
            u64 size = 0;
            ncmContentInfoSizeToU64(&info, &size);
            out.fields["contents"].push_back({{"id", hex(&info.content_id, sizeof(info.content_id))},
                {"type", info.content_type}, {"offset", info.id_offset}, {"size", size}, {"attributes", info.attr}});
            if (info.content_type == NcmContentType_Program) { ++programs; out.program = info; }
        }
        if (programs == 1 && out.program.id_offset == 0) {
            check(ncmContentStorageHas(&storage.content, &exists, &out.program.content_id), "Checking the installed program NCA");
            require(exists, "The shortcut's registered program content is missing.");
            s64 size = 0;
            check(ncmContentStorageGetSizeFromContentId(&storage.content, &size, &out.program.content_id), "Checking installed program content size");
            u64 expectedSize = 0;
            ncmContentInfoSizeToU64(&out.program, &expectedSize);
            require(size > 0 && static_cast<u64>(size) == expectedSize, "The installed program content size no longer agrees with its metadata.");
            std::array<char, FS_MAX_PATH> path{};
            check(ncmContentStorageGetPath(&storage.content, path.data(), path.size(), &out.program.content_id), "Locating the registered program NCA");
            out.programPath = boundedPath(path.data());
            out.fields["programPath"] = out.programPath;
            out.fields["programSize"] = size;
            path.fill(0);
            check(lrLrResolveProgramPath(&storage.resolver, application.application_id, path.data()), "Resolving the effective installed program");
            const std::string effective = boundedPath(path.data());
            out.fields["effectivePath"] = effective;
            path.fill(0);
            const Result registeredRc = lrRegLrResolveProgramPath(&inspection.registered, application.application_id, path.data());
            std::string registeredPath;
            if (R_SUCCEEDED(registeredRc)) registeredPath = boundedPath(path.data());
            else if (registeredRc != LrProgramNotFound) check(registeredRc, "Checking registered program redirections");
            out.fields["registeredPath"] = registeredPath;
            out.redirected = effective != out.programPath || (!registeredPath.empty() && registeredPath != out.programPath);
            out.inspectable = !out.redirected;
        }
    }
    const std::string text = out.fields.dump();
    std::array<u8, SHA256_HASH_SIZE> digest{};
    sha256CalculateHash(digest.data(), text.data(), text.size());
    out.fingerprint = hex(digest.data(), digest.size());
    return out;
}
struct File
{
    FsFile file{};
    ~File() { fsFileClose(&file); }
};
enum class ProbeState { Unsupported, Unrecognized, Recognized, Transient };
struct Probe { ProbeState state = ProbeState::Unsupported; target::Target target; };
Probe probe(u64 titleId, const Identity& identity, Inspection& inspection)
{
    Probe result;
    if (identity.redirected) { result.state = ProbeState::Transient; return result; }
    if (!identity.inspectable) return result;
    auto& storage = inspection.storage(identity.storageId);
    const char* prefix = identity.storageId == NcmStorageId_SdCard ? "@SdCardContent:/" : "@UserContent:/";
    require(identity.programPath.rfind(prefix, 0) == 0, "The installed NCA path does not belong to its registered content storage.");
    size_t start = std::strlen(prefix) - 1;
    while (start + 1 < identity.programPath.size() && identity.programPath[start + 1] == '/') ++start;
    const std::string path = identity.programPath.substr(start);
    File file;
    check(fsFsOpenFile(&storage.rawContent(), path.c_str(), FsOpenMode_Read, &file.file), "Opening the registered program NCA read-only");
    s64 size = 0;
    check(fsFileGetSize(&file.file, &size), "Reading the registered program NCA size");
    u64 expectedSize = 0;
    ncmContentInfoSizeToU64(&identity.program, &expectedSize);
    require(size > 0 && static_cast<u64>(size) == expectedSize, "The registered NCA changed before its target could be read.");
    auto actual = readProgramTarget(file.file, size, titleId, inspection.headerKey());
    result.state = actual.state == ProgramTargetState::Recognized ? ProbeState::Recognized :
        actual.state == ProgramTargetState::Transient ? ProbeState::Transient : ProbeState::Unrecognized;
    result.target = std::move(actual.target);
    return result;
}
struct Cached
{
    std::string fingerprint, name, nroPath, argv;
    Json identity;
    bool recognized = false;
};
struct RecognitionCache
{
    std::map<u64, Cached> entries;
    fs::path path;
    bool loaded = false;
    void load()
    {
        const auto requested = dataDir() / "cache" / "recognized-shortcuts.json";
        if (loaded && path == requested) return;
        loaded = true; path = requested; entries.clear();
        try {
            std::error_code ec;
            const auto size = fs::file_size(path, ec);
            if (ec || size == 0 || size > MaxCacheBytes) return;
            std::ifstream stream(path, std::ios::binary);
            if (!stream) return;
            std::string text(static_cast<size_t>(size), '\0');
            stream.read(text.data(), static_cast<std::streamsize>(text.size()));
            if (!stream || stream.peek() != std::char_traits<char>::eof()) return;
            auto boundDepth = [](int depth, Json::parse_event_t, Json&) {
                require(depth <= 8, "The shortcut recognition cache is too deeply nested.");
                return true;
            };
            const Json json = Json::parse(text, boundDepth);
            if (!json.is_object() || json.value("schema", 0) != 1 || json.value("kind", std::string()) != "portzone-shortcut-recognition" ||
                !json.contains("entries") || !json["entries"].is_array() || json["entries"].size() > MaxTitles) return;
            std::map<u64, Cached> validated;
            for (const auto& item : json["entries"]) {
                const u64 id = item.at("titleId").get<u64>();
                Cached entry;
                entry.fingerprint = item.at("fingerprint").get<std::string>();
                if (!id || entry.fingerprint.size() != 64 || !std::all_of(entry.fingerprint.begin(), entry.fingerprint.end(), [](char c) {
                    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
                })) return;
                const auto state = item.at("state").get<std::string>();
                if (state != "recognized" && state != "unrecognized") return;
                entry.recognized = state == "recognized";
                entry.identity = item.at("identity");
                if (!entry.identity.is_object() || entry.identity.dump().size() > 16384) return;
                if (entry.recognized) {
                    entry.nroPath = item.at("nroPath").get<std::string>();
                    entry.argv = item.at("argv").get<std::string>();
                    entry.name = item.at("name").get<std::string>();
                    const auto parsed = target::parse(entry.nroPath, entry.argv);
                    if (!parsed || parsed->nroPath != entry.nroPath || parsed->argv != entry.argv ||
                        (!entry.name.empty() && !validName(entry.name))) return;
                }
                if (!validated.emplace(id, std::move(entry)).second) return;
            }
            entries = std::move(validated);
        } catch (...) { entries.clear(); } // A bad cache means a real inspection, never an invented match.
    }
    void save() const
    {
        try {
            Json json = {{"kind", "portzone-shortcut-recognition"}, {"schema", 1}, {"entries", Json::array()}};
            size_t bytes = 128;
            for (const auto& [id, entry] : entries) {
                Json item = {{"titleId", id}, {"fingerprint", entry.fingerprint}, {"identity", entry.identity},
                    {"state", entry.recognized ? "recognized" : "unrecognized"}};
                if (entry.recognized) {
                    item["name"] = entry.name; item["nroPath"] = entry.nroPath; item["argv"] = entry.argv;
                }
                bytes += item.dump().size() + 1;
                if (bytes > MaxCacheBytes || json["entries"].size() == MaxTitles) break;
                json["entries"].push_back(std::move(item));
            }
            const std::string text = json.dump();
            if (text.size() > MaxCacheBytes) return;
            std::error_code ec;
            fs::create_directories(path.parent_path(), ec);
            if (ec) return;
            const std::string temporary = path.string() + ".tmp";
            const int fd = ::open(temporary.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
            if (fd < 0) return;
            bool ok = true;
            size_t offset = 0;
            while (offset < text.size()) {
                const ssize_t amount = ::write(fd, text.data() + offset, text.size() - offset);
                if (amount < 0 && errno == EINTR) continue;
                if (amount <= 0) { ok = false; break; }
                offset += static_cast<size_t>(amount);
            }
            if (ok) ok = ::fsync(fd) == 0;
            if (::close(fd) != 0) ok = false;
            if (ok) {
                // FAT rename cannot replace. This expendable recognition data is deliberately NOT an
                // ownership journal: interruption or failure safely falls back to a fresh scan.
                ::unlink(path.string().c_str());
                ok = ::rename(temporary.c_str(), path.string().c_str()) == 0;
            }
            if (!ok) ::unlink(temporary.c_str());
            else fsdevCommitDevice("sdmc");
        } catch (...) { } // Recognition cache I/O never changes the outcome of a real probe.
    }
};
RecognitionCache cache;
std::string shortcutName(u64 titleId, std::unique_ptr<NsApplicationControlData>& control)
{
    if (!control) control = std::make_unique<NsApplicationControlData>();
    u64 size = 0;
    Result rc = nsGetApplicationControlData(NsApplicationControlSource_CacheOnly, titleId, control.get(), sizeof(*control), &size);
    if (R_FAILED(rc)) rc = nsGetApplicationControlData(NsApplicationControlSource_Storage, titleId, control.get(), sizeof(*control), &size);
    if (R_SUCCEEDED(rc) && size >= sizeof(NacpStruct) && size <= sizeof(*control)) {
        NacpLanguageEntry* language = nullptr;
        if (R_SUCCEEDED(nacpGetLanguageEntry(&control->nacp, &language)) && language) {
            const size_t length = strnlen(language->name, sizeof(language->name));
            if (length < sizeof(language->name)) {
                std::string name(language->name, length);
                if (validName(name)) return name;
            }
        }
    }
    char name[48];
    std::snprintf(name, sizeof(name), "Shortcut %016llX", static_cast<unsigned long long>(titleId));
    return name;
}
std::vector<NsApplicationRecord> applications()
{
    std::vector<NsApplicationRecord> out;
    std::array<NsApplicationRecord, 32> batch{};
    out.reserve(batch.size());
    s32 offset = 0;
    for (;;) {
        s32 count = 0;
        check(nsListApplicationRecord(batch.data(), batch.size(), offset, &count), "Enumerating installed shortcut candidates");
        require(count >= 0 && count <= static_cast<s32>(batch.size()), "NS returned an invalid application-record count.");
        require(out.size() + static_cast<size_t>(count) <= MaxTitles, "There are too many installed applications for bounded shortcut recognition.");
        out.insert(out.end(), batch.begin(), batch.begin() + count);
        offset += count;
        if (count < static_cast<s32>(batch.size())) break;
    }
    std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return a.application_id < b.application_id; });
    require(std::adjacent_find(out.begin(), out.end(), [](const auto& a, const auto& b) {
        return a.application_id == b.application_id;
    }) == out.end(), "The installed application list changed during recognition. Open the game page again.");
    return out;
}
} // namespace

std::vector<ExternalShortcut> discoverExternal(Service* manager, const std::vector<std::string>& nroPaths)
{
    std::set<std::string> targets;
    require(nroPaths.size() <= MaxTitles, "Too many NRO targets were requested for shortcut discovery.");
    for (const auto& path : nroPaths) {
        auto canonical = target::canonicalNroPath(path);
        if (!canonical.empty()) targets.insert(std::move(canonical));
    }
    if (targets.empty()) return {};
    const auto installed = applications();
    Inspection inspection;
    inspection.open();
    cache.load();
    std::set<u64> present;
    std::vector<ExternalShortcut> matches;
    std::unique_ptr<NsApplicationControlData> control;
    bool dirty = false;
    for (const auto& application : installed) {
        const u64 id = application.application_id;
        present.insert(id);
        try {
            Identity identity = identify(manager, inspection, application);
            if (!identity.inspectable) { dirty |= cache.entries.erase(id) != 0; continue; }
            auto found = cache.entries.find(id);
            if (found == cache.entries.end() || found->second.fingerprint != identity.fingerprint) {
                Probe actual = probe(id, identity, inspection);
                require(identify(manager, inspection, application).fingerprint == identity.fingerprint,
                    "The installed program or its resolver changed while its configuration was being read.");
                if (actual.state == ProbeState::Transient || actual.state == ProbeState::Unsupported) {
                    dirty |= cache.entries.erase(id) != 0;
                    continue;
                }
                Cached entry;
                entry.fingerprint = std::move(identity.fingerprint);
                entry.identity = std::move(identity.fields);
                entry.recognized = actual.state == ProbeState::Recognized;
                if (entry.recognized) {
                    entry.nroPath = std::move(actual.target.nroPath);
                    entry.argv = std::move(actual.target.argv);
                }
                found = cache.entries.insert_or_assign(id, std::move(entry)).first;
                dirty = true;
            }
            auto& entry = found->second;
            if (entry.recognized && targets.count(target::canonicalNroPath(entry.nroPath))) {
                // Reading control data is deferred until the real target agrees, never a name search.
                if (entry.name.empty()) { entry.name = shortcutName(id, control); dirty = true; }
                matches.push_back({id, entry.name, entry.nroPath, entry.argv});
            }
        } catch (const std::exception& error) {
            std::fprintf(stderr, "Shortcut %016llX recognition: %s\n", static_cast<unsigned long long>(id), error.what());
            dirty |= cache.entries.erase(id) != 0;
        } catch (...) {
            // Permission/I/O errors are not negative recognition and must be reinspected next time.
            dirty |= cache.entries.erase(id) != 0;
        }
    }
    for (auto it = cache.entries.begin(); it != cache.entries.end();) {
        if (!present.count(it->first)) { it = cache.entries.erase(it); dirty = true; }
        else ++it;
    }
    if (dirty) cache.save();
    std::sort(matches.begin(), matches.end(), [](const auto& a, const auto& b) {
        return std::tie(a.name, a.nroPath, a.titleId, a.argv) < std::tie(b.name, b.nroPath, b.titleId, b.argv);
    });
    return matches;
}

void invalidateExternal(u64 titleId)
{
    try {
        cache.load();
        if (cache.entries.erase(titleId)) cache.save();
    } catch (...) { } // Reporting a failed launch must not throw because expendable cache I/O failed.
}

void verifyExternal(Service* manager, const ExternalShortcut& shortcut)
{
    const std::string expected = target::canonicalNroPath(shortcut.nroPath);
    const auto snapshot = target::parse(shortcut.nroPath, shortcut.argv);
    require(shortcut.titleId && snapshot && !expected.empty(), "The selected existing shortcut has an invalid target snapshot. Open the game page again.");
    const auto installed = applications();
    const auto application = std::lower_bound(installed.begin(), installed.end(), shortcut.titleId, [](const auto& item, u64 id) {
        return item.application_id < id;
    });
    require(application != installed.end() && application->application_id == shortcut.titleId, "The selected existing shortcut is no longer installed. Open the game page again.");
    Inspection inspection;
    inspection.open();
    Identity identity = identify(manager, inspection, *application);
    require(!identity.redirected,
        "The existing shortcut has a program redirection that does not agree with its registered content. It was not launched.");
    require(identity.inspectable,
        "This application registration is unsupported for existing-shortcut launch: only a single-base, single-program SD/internal-user title without updates or ambiguous storage is accepted.");
    const Probe actual = probe(shortcut.titleId, identity, inspection);
    require(identify(manager, inspection, *application).fingerprint == identity.fingerprint,
        "The existing shortcut's installed content or resolver changed during launch verification. Open the game page again.");
    require(actual.state == ProbeState::Recognized, "The existing shortcut is no longer a verified permanent NRO forwarder (its content or resolver may have changed). Open the game page again.");
    require(target::canonicalNroPath(actual.target.nroPath) == expected && actual.target.argv == shortcut.argv,
        "The existing shortcut's NRO target or arguments changed. It was not launched; open the game page again.");
    std::ifstream file(sdPath(actual.target.nroPath), std::ios::binary | std::ios::ate);
    require(static_cast<bool>(file), "The existing shortcut's SD NRO cannot be opened. Reinstall the game first.");
    const auto size = file.tellg();
    require(size >= static_cast<std::streamoff>(sizeof(NroStart) + sizeof(NroHeader)), "The existing shortcut's target is not a complete Switch NRO.");
    NroHeader header{};
    file.seekg(sizeof(NroStart));
    file.read(reinterpret_cast<char*>(&header), sizeof(header));
    require(file && header.magic == NROHEADER_MAGIC && header.size >= sizeof(NroStart) + sizeof(NroHeader) &&
        header.size <= static_cast<u64>(size), "The existing shortcut's target NRO is missing or invalid. Reinstall the game first.");
}
} // namespace pz::forwarder::nx
