#include "forwarder.hpp"
#include "config.hpp"

#if defined(PORTZONE_SWITCH1_FORWARDER) && !defined(__SWITCH2__) && !defined(NINTENDO_SWITCH2)
#include "forwarder/nx.hpp"
#include "forwarder/external.hpp"
#include <json.hpp>
#include <borealis/extern/nanovg/stb_image.h>
#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <fstream>
#include <mutex>
#include <stdexcept>
#include <unistd.h>
#include <utility>

// libnx weak configuration: force the full applet exit protocol for an NRO title handoff.
extern "C" u32 __nx_applet_exit_mode;

namespace pz::forwarder
{
namespace
{
using Json = nlohmann::json;
std::mutex transactionMutex;
constexpr size_t MaxIconSize = 128 * 1024;

void require(bool condition, const char* message)
{
    if (!condition) throw std::runtime_error(message);
}
void require(bool condition, const std::string& message)
{
    if (!condition) throw std::runtime_error(message);
}
void check(Result rc, const char* operation)
{
    if (R_SUCCEEDED(rc)) return;
    char message[256];
    std::snprintf(message, sizeof(message), "%s failed (0x%08X). Use full-memory application mode with CFW permissions for ncm, ns:am/ns:am2 and spl:crypto; check the SD card's free space.", operation, rc);
    throw std::runtime_error(message);
}
bool validId(const std::string& id)
{
    return !id.empty() && id != "." && id != ".." && id.size() <= 128 && std::all_of(id.begin(), id.end(), [](unsigned char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.';
    });
}
bool validPath(const std::string& path)
{
    if (path.compare(0, 6, "sdmc:/") || path.size() >= FS_MAX_PATH || !endsWithNoCase(path, ".nro")) return false;
    if (std::any_of(path.begin(), path.end(), [](unsigned char c) { return c < 0x20 || c == 0x7F || c == '"' || c == '\\'; })) return false;
    size_t start = 6;
    while (start < path.size()) {
        const size_t end = path.find('/', start);
        const std::string part = path.substr(start, end == std::string::npos ? end : end - start);
        if (part.empty() || part == "." || part == ".." || part.find(':') != std::string::npos) return false;
        if (end == std::string::npos) return true;
        start = end + 1;
    }
    return false;
}
bool validText(const std::string& text, size_t limit, bool nonempty)
{
    if (text.size() > limit || std::any_of(text.begin(), text.end(), [](unsigned char c) { return c < 0x20 || c == 0x7F; })) return false;
    return !nonempty || text.find_first_not_of(' ') != std::string::npos;
}
u64 titleFor(const std::string& path)
{
    std::array<u8, 32> digest{};
    sha256CalculateHash(digest.data(), path.data(), path.size());
    u64 hash = 0;
    for (size_t i = 0; i < 8; ++i) hash |= static_cast<u64>(digest[i]) << (8 * i);
    return 0x0500000000000000ULL | (hash & 0x00FFFFFFFFFFF000ULL);
}
fs::path journalPath(const std::string& portId) { return dataDir() / "forwarders" / (portId + ".json"); }
std::string hexId(const void* data, size_t size)
{
    constexpr char digits[] = "0123456789abcdef";
    const auto* bytes = static_cast<const u8*>(data);
    std::string out(size * 2, '0');
    for (size_t i = 0; i < size; ++i) { out[2*i] = digits[bytes[i] >> 4]; out[2*i+1] = digits[bytes[i] & 15]; }
    return out;
}
void parseHex(const std::string& hex, void* out, size_t size)
{
    require(hex.size() == size * 2, "Invalid forwarder ownership record: bad content identifier.");
    auto nibble = [](char c) -> int { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; };
    auto* bytes = static_cast<u8*>(out);
    for (size_t i = 0; i < size; ++i) {
        const int hi = nibble(hex[2*i]), lo = nibble(hex[2*i+1]);
        require(hi >= 0 && lo >= 0, "Invalid forwarder ownership record: bad hexadecimal identifier.");
        bytes[i] = (hi << 4) | lo;
    }
}
struct Owned
{
    Record record{};
    std::string portId;
    std::array<NcmContentId, 3> contents{};
    std::array<NcmPlaceHolderId, 3> placeholders{};
};
fs::path completionPath(const Owned& owned)
{
    return journalPath(owned.portId).string() + "." + hexId(&owned.contents[0], sizeof(NcmContentId)) + ".complete";
}
std::optional<Owned> readOwned(const std::string& portId)
{
    const auto path = journalPath(portId);
    std::error_code ec;
    const bool exists = fs::exists(path, ec);
    require(!ec, "Cannot read the forwarder ownership directory: " + ec.message());
    if (!exists) return std::nullopt;
    const auto size = fs::file_size(path, ec);
    require(!ec && size > 0 && size <= 8192, "Forwarder ownership record is unreadable or too large; refusing to touch any title.");
    std::ifstream stream(path);
    Json json;
    require(static_cast<bool>(stream), "Cannot open the forwarder ownership record.");
    stream >> json;
    require(json.value("owner", std::string()) == "portzone-forwarder" && json.value("schema", 0) == 1 &&
        json.at("portId").get<std::string>() == portId, "Unrecognized forwarder ownership record; refusing to touch any title.");
    Owned owned;
    owned.portId = portId;
    owned.record.titleId = json.at("titleId").get<u64>();
    owned.record.nroPath = json.at("nroPath").get<std::string>();
    owned.record.addressBits = json.at("addressBits").get<int>();
    owned.record.cpuCores = json.at("cpuCores").get<int>();
    require(json.at("state").get<std::string>() == "installing", "Unrecognized forwarder transaction state.");
    require(validPath(owned.record.nroPath) && owned.record.titleId == titleFor(owned.record.nroPath) &&
        (owned.record.addressBits == 32 || owned.record.addressBits == 36 || owned.record.addressBits == 39) &&
        (owned.record.cpuCores == 3 || owned.record.cpuCores == 4), "Invalid forwarder ownership record; refusing to touch any title.");
    require(json.at("contents").size() == 3 && json.at("placeholders").size() == 3,
        "Invalid forwarder ownership record: incomplete transaction identifiers.");
    for (size_t i = 0; i < 3; ++i) {
        parseHex(json.at("contents").at(i).get<std::string>(), &owned.contents[i], sizeof(owned.contents[i]));
        parseHex(json.at("placeholders").at(i).get<std::string>(), &owned.placeholders[i], sizeof(owned.placeholders[i]));
        for (size_t j = 0; j < i; ++j)
            require(std::memcmp(&owned.contents[i], &owned.contents[j], sizeof(NcmContentId)) != 0 &&
                std::memcmp(&owned.placeholders[i], &owned.placeholders[j], sizeof(NcmPlaceHolderId)) != 0,
                "Invalid forwarder ownership record: duplicate transaction identifiers.");
    }
    const auto completion = completionPath(owned);
    const bool complete = fs::exists(completion, ec);
    require(!ec, "Cannot read the forwarder completion marker: " + ec.message());
    if (complete)
        require(fs::is_regular_file(completion, ec) && !ec && fs::file_size(completion, ec) == 0 && !ec,
            "Invalid forwarder completion marker; refusing to touch any title.");
    owned.record.pending = !complete;
    return owned;
}
void writeOwned(const Owned& owned)
{
    // SD rename cannot replace an existing file. Keep the pre-mutation journal immutable;
    // a generation-specific, empty completion marker records successful NS/NCM registration.
    if (!owned.record.pending)
    {
        const std::string completion = completionPath(owned).string();
        const int fd = ::open(completion.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0600);
        require(fd >= 0, "Cannot create the forwarder completion marker.");
        const bool flushed = ::fsync(fd) == 0;
        const bool closed = ::close(fd) == 0;
        if (!flushed || !closed)
        {
            ::unlink(completion.c_str());
            throw std::runtime_error("Cannot flush the forwarder completion marker.");
        }
        check(fsdevCommitDevice("sdmc"), "Committing the forwarder completion marker");
        return;
    }
    Json json = {{"owner", "portzone-forwarder"}, {"schema", 1}, {"portId", owned.portId},
        {"titleId", owned.record.titleId}, {"nroPath", owned.record.nroPath},
        {"addressBits", owned.record.addressBits}, {"cpuCores", owned.record.cpuCores},
        {"state", "installing"},
        {"contents", Json::array()}, {"placeholders", Json::array()}};
    for (size_t i = 0; i < 3; ++i) {
        json["contents"].push_back(hexId(&owned.contents[i], sizeof(owned.contents[i])));
        json["placeholders"].push_back(hexId(&owned.placeholders[i], sizeof(owned.placeholders[i])));
    }
    const auto path = journalPath(owned.portId);
    const std::string temporary = path.string() + ".tmp";
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    require(!ec, "Cannot create the forwarder ownership directory: " + ec.message());
    const std::string text = json.dump(2) + '\n';
    const int fd = ::open(temporary.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
    require(fd >= 0, "Cannot write the forwarder ownership record; check SD card space and write protection.");
    bool ok = true;
    size_t offset = 0;
    while (offset < text.size()) {
        const ssize_t amount = ::write(fd, text.data() + offset, text.size() - offset);
        if (amount < 0 && errno == EINTR) continue;
        if (amount <= 0) { ok = false; break; }
        offset += amount;
    }
    if (ok) ok = ::fsync(fd) == 0;
    if (::close(fd) != 0) ok = false;
    if (!ok) { ::unlink(temporary.c_str()); throw std::runtime_error("Cannot flush the forwarder ownership record to the SD card."); }
    if (::rename(temporary.c_str(), path.string().c_str()) != 0) {
        const int error = errno;
        ::unlink(temporary.c_str());
        throw std::runtime_error("Cannot publish the forwarder ownership journal: " + std::string(std::strerror(error)));
    }
    check(fsdevCommitDevice("sdmc"), "Committing the forwarder ownership record");
}
void eraseOwned(const Owned& owned)
{
    const auto path = journalPath(owned.portId);
    std::error_code ec;
    fs::remove(completionPath(owned), ec);
    require(!ec, "The title was removed, but its completion marker could not be removed: " + ec.message());
    fs::remove(path, ec);
    require(!ec, "The title was removed, but its ownership record could not be removed: " + ec.message());
    const Result rc = fsdevCommitDevice("sdmc");
    if (R_FAILED(rc)) {
        // A failed removal must not discard the only durable ownership/recovery information.
        Owned recovery = owned;
        recovery.record.pending = true;
        writeOwned(recovery);
        check(rc, "Committing ownership-record removal");
    }
}

struct Services
{
    bool ncm = false, ns = false, crypto = false, ownManager = false;
    Service manager{};
    NcmContentStorage storage{};
    NcmContentMetaDatabase database{};
    ~Services()
    {
        ncmContentMetaDatabaseClose(&database);
        ncmContentStorageClose(&storage);
        if (ownManager) serviceClose(&manager);
        if (crypto) splCryptoExit();
        if (ns) nsExit();
        if (ncm) ncmExit();
    }
    void open(bool needCrypto, bool needStorage = true)
    {
        check(ncmInitialize(), "Opening NCM"); ncm = true;
        check(nsInitialize(), "Opening NS"); ns = true;
        if (hosversionAtLeast(3, 0, 0)) {
            check(nsGetApplicationManagerInterface(&manager), "Opening the NS application manager");
            ownManager = true;
        } else manager = *nsGetServiceSession_ApplicationManagerInterface();
        if (needStorage) {
            check(ncmOpenContentStorage(&storage, NcmStorageId_SdCard), "Opening SD content storage");
            check(ncmOpenContentMetaDatabase(&database, NcmStorageId_SdCard), "Opening the SD content database");
        }
        if (needCrypto) { check(splCryptoInitialize(), "Opening SPL crypto"); crypto = true; }
    }
};
NcmContentMetaKey keyFor(u64 titleId)
{
    NcmContentMetaKey key{};
    key.id = titleId;
    key.type = NcmContentMetaType_Application;
    key.install_type = NcmContentInstallType_Full;
    return key;
}
bool hasApplication(u64 titleId)
{
    std::array<NsApplicationRecord, 32> records{};
    s32 offset = 0, count = 0;
    do {
        check(nsListApplicationRecord(records.data(), records.size(), offset, &count), "Reading installed applications");
        require(count >= 0 && count <= static_cast<s32>(records.size()), "NS returned an invalid application-record count.");
        for (s32 i = 0; i < count; ++i) if (records[i].application_id == titleId) return true;
        offset += count;
    } while (count == static_cast<s32>(records.size()));
    return false;
}
// Reject orphan DB entries as well as HOME-menu collisions. Never choose a new random ID to hide a conflict.
void verifyDatabaseKeys(NcmContentMetaDatabase& database, u64 titleId, bool allowOwned)
{
    std::array<NcmContentMetaKey, 2> keys{};
    s32 total = 0, count = 0;
    check(ncmContentMetaDatabaseList(&database, &total, &count, keys.data(), keys.size(), NcmContentMetaType_Unknown,
        titleId, titleId, titleId, NcmContentInstallType_Unknown), "Checking title-ID ownership");
    const auto expected = keyFor(titleId);
    require(total == 0 || (allowOwned && total == 1 && count == 1 && std::memcmp(&keys[0], &expected, sizeof(expected)) == 0),
        "The forwarder title ID is occupied by unowned content. No existing application was changed.");
}
void verifyOtherStorage(u64 titleId)
{
    for (NcmStorageId id : {NcmStorageId_BuiltInUser, NcmStorageId_BuiltInSystem}) {
        NcmContentMetaDatabase database{};
        check(ncmOpenContentMetaDatabase(&database, id), "Checking internal-storage title-ID collisions");
        try { verifyDatabaseKeys(database, titleId, false); }
        catch (...) { ncmContentMetaDatabaseClose(&database); throw; }
        ncmContentMetaDatabaseClose(&database);
    }
    FsDeviceOperator device{};
    check(fsOpenDeviceOperator(&device), "Checking inserted game-card collisions");
    bool inserted = false;
    const Result rc = fsDeviceOperatorIsGameCardInserted(&device, &inserted);
    fsDeviceOperatorClose(&device);
    check(rc, "Checking inserted game-card collisions");
    if (inserted) {
        NcmContentMetaDatabase database{};
        check(ncmOpenContentMetaDatabase(&database, NcmStorageId_GameCard), "Checking game-card title-ID collisions");
        try { verifyDatabaseKeys(database, titleId, false); }
        catch (...) { ncmContentMetaDatabaseClose(&database); throw; }
        ncmContentMetaDatabaseClose(&database);
    }
}
bool contentExists(Services& services, const NcmContentId& id)
{
    bool has = false;
    check(ncmContentStorageHas(&services.storage, &has, &id), "Checking forwarder content");
    return has;
}
bool databaseExists(Services& services, u64 titleId)
{
    bool has = false;
    const auto key = keyFor(titleId);
    check(ncmContentMetaDatabaseHas(&services.database, &has, &key), "Checking the forwarder database entry");
    return has;
}
void verifyOwnership(Services& services, const Owned& owned, bool app, bool db)
{
    verifyOtherStorage(owned.record.titleId);
    verifyDatabaseKeys(services.database, owned.record.titleId, true);
    const auto key = keyFor(owned.record.titleId);
    if (db) {
        nx::MetaData metadata{};
        u64 size = 0;
        check(ncmContentMetaDatabaseGet(&services.database, &key, &size, &metadata, sizeof(metadata)), "Reading forwarder ownership metadata");
        require(size == sizeof(metadata) && metadata.header.content_count == 3 && metadata.header.content_meta_count == 0,
            "The title's content metadata no longer matches PortZone's ownership record. Refusing to delete it.");
        constexpr NcmContentType types[3] = {NcmContentType_Program, NcmContentType_Control, NcmContentType_Meta};
        for (size_t i = 0; i < 3; ++i) {
            const auto& info = metadata.infos[i == 2 ? 0 : i + 1];
            require(info.content_type == types[i] && info.id_offset == 0 &&
                std::memcmp(&info.content_id, &owned.contents[i], sizeof(NcmContentId)) == 0,
                "The title now references unowned content. Refusing to delete it.");
        }
    }
    if (app) {
        std::array<nx::ContentStorageRecord, 2> records{};
        s32 count = 0;
        check(nx::listRecords(&services.manager, owned.record.titleId, records.data(), records.size(), &count), "Checking HOME-menu record ownership");
        require(count == 1 && records[0].storage_id == NcmStorageId_SdCard &&
            std::memcmp(&records[0].key, &key, sizeof(key)) == 0,
            "The HOME-menu title does not exclusively reference PortZone's SD forwarder. Refusing to delete it.");
    }
}

// All names are journaled before mutation. Even a power loss leaves enough information for Remove to recover.
void cleanup(Services& services, const Owned& owned, bool rollback)
{
    const bool app = hasApplication(owned.record.titleId);
    const bool db = databaseExists(services, owned.record.titleId);
    verifyOwnership(services, owned, app, db);
    std::string firstError;
    auto attempt = [&](Result rc, const char* operation) {
        try { check(rc, operation); }
        catch (const std::exception& e) { if (firstError.empty()) firstError = e.what(); }
    };
    if (app) {
        const Result rc = nsDeleteApplicationCompletely(owned.record.titleId);
        if (R_FAILED(rc) && !rollback) check(rc, "Removing the owned forwarder through NS");
        if (R_FAILED(rc)) {
            attempt(rc, "Rolling back the HOME-menu application");
            attempt(nx::deleteRecord(&services.manager, owned.record.titleId), "Rolling back the HOME-menu record");
        }
    }
    const auto key = keyFor(owned.record.titleId);
    if (databaseExists(services, owned.record.titleId)) {
        attempt(ncmContentMetaDatabaseRemove(&services.database, &key), "Removing the forwarder database entry");
        attempt(ncmContentMetaDatabaseCommit(&services.database), "Committing forwarder database removal");
    }
    // Delete only exact, owned IDs which are not referenced by another DB entry; never broad cleanup APIs.
    for (size_t i = 0; i < 3; ++i) {
        bool placeholder = false;
        check(ncmContentStorageHasPlaceHolder(&services.storage, &placeholder, &owned.placeholders[i]), "Checking transaction placeholders");
        if (placeholder) attempt(ncmContentStorageDeletePlaceHolder(&services.storage, &owned.placeholders[i]), "Deleting the transaction placeholder");
        if (contentExists(services, owned.contents[i])) {
            bool orphan = false;
            check(ncmContentMetaDatabaseLookupOrphanContent(&services.database, &orphan, &owned.contents[i], 1), "Checking content references before deletion");
            if (!orphan) {
                if (firstError.empty()) firstError = "Forwarder content is still referenced by another title; ownership was retained and no shared content was deleted.";
            } else attempt(ncmContentStorageDelete(&services.storage, &owned.contents[i]), "Deleting owned forwarder content");
        }
    }
    // NS complete deletion is the only normal removal path. Never touch /switch files or a game's save data.
    if (hasApplication(owned.record.titleId) || databaseExists(services, owned.record.titleId))
        require(false, firstError.empty() ? "The forwarder is still registered; ownership was retained for another removal attempt." : firstError);
    for (size_t i = 0; i < 3; ++i) {
        bool placeholder = false;
        check(ncmContentStorageHasPlaceHolder(&services.storage, &placeholder, &owned.placeholders[i]), "Verifying placeholder removal");
        require(!placeholder && !contentExists(services, owned.contents[i]), firstError.empty() ?
            "Forwarder content remains on the SD card; ownership was retained for recovery." : firstError);
    }
    eraseOwned(owned);
}

bool jpegIcon(const std::vector<u8>& icon)
{
    if (icon.size() < 4 || icon.size() > MaxIconSize || icon[0] != 0xFF || icon[1] != 0xD8 ||
        icon[icon.size()-2] != 0xFF || icon.back() != 0xD9) return false;
    size_t offset = 2;
    bool dimensions = false;
    while (offset < icon.size() - 2) {
        if (icon[offset++] != 0xFF) return false;
        while (offset < icon.size() && icon[offset] == 0xFF) ++offset;
        if (offset >= icon.size()) return false;
        const u8 marker = icon[offset++];
        if (marker == 0xDA) {
            if (!dimensions) return false;
            int width = 0, height = 0, channels = 0;
            // Reuse borealis' decoder, after bounding the JPEG dimensions to avoid decompression bombs.
            auto* pixels = stbi_load_from_memory(icon.data(), static_cast<int>(icon.size()), &width, &height, &channels, 3);
            const bool decoded = pixels && width == 256 && height == 256;
            stbi_image_free(pixels);
            return decoded;
        }
        if (marker == 0 || marker == 0xD8 || marker == 0xD9 || (marker >= 0xD0 && marker <= 0xD7)) return false;
        if (offset + 2 > icon.size()) return false;
        const size_t length = (icon[offset] << 8) | icon[offset+1];
        if (length < 2 || length > icon.size() - offset) return false;
        if (marker == 0xC0 || marker == 0xC2) {
            if (length < 8 || icon[offset+2] != 8) return false;
            const u16 height = (icon[offset+3] << 8) | icon[offset+4];
            const u16 width = (icon[offset+5] << 8) | icon[offset+6];
            if (width != 256 || height != 256) return false;
            dimensions = true;
        } else if (marker >= 0xC0 && marker <= 0xCF && marker != 0xC4 && marker != 0xC8 && marker != 0xCC) return false;
        offset += length;
    }
    return false;
}
void loadNroIcon(Options& options)
{
    std::ifstream stream(sdPath(options.nroPath), std::ios::binary | std::ios::ate);
    require(static_cast<bool>(stream), "The selected SD NRO cannot be opened. Install the port first.");
    const auto end = stream.tellg();
    require(end >= static_cast<std::streamoff>(sizeof(NroStart) + sizeof(NroHeader)), "The selected file is not a complete Switch NRO.");
    const u64 fileSize = static_cast<u64>(end);
    NroHeader header{};
    stream.seekg(sizeof(NroStart));
    stream.read(reinterpret_cast<char*>(&header), sizeof(header));
    require(stream && header.magic == NROHEADER_MAGIC && header.size >= sizeof(NroStart) + sizeof(header) && header.size <= fileSize,
        "The selected file has an invalid Switch NRO header.");
    if (!options.icon.empty()) return;
    require(fileSize - header.size >= sizeof(NroAssetHeader), "This NRO has no embedded icon. Supply a 256x256 JPEG icon or install an NRO that includes one.");
    NroAssetHeader asset{};
    stream.seekg(header.size);
    stream.read(reinterpret_cast<char*>(&asset), sizeof(asset));
    require(stream && asset.magic == NROASSETHEADER_MAGIC && asset.version == NROASSETHEADER_VERSION &&
        asset.icon.offset >= sizeof(asset) && asset.icon.offset <= fileSize - header.size &&
        asset.icon.size > 0 && asset.icon.size <= MaxIconSize && asset.icon.size <= fileSize - header.size - asset.icon.offset,
        "The NRO's embedded icon is missing or invalid. Use an NRO with a 256x256 JPEG icon (at most 128 KiB).");
    options.icon.resize(asset.icon.size);
    stream.seekg(static_cast<std::streamoff>(header.size + asset.icon.offset));
    stream.read(reinterpret_cast<char*>(options.icon.data()), options.icon.size());
    require(static_cast<bool>(stream), "Cannot read the NRO's embedded icon from the SD card.");
}
void requireRunMode()
{
    require(config().console == "switch", "Forwarder installation is supported only on Switch 1, not Switch 2.");
    const auto type = appletGetAppletType();
    require(type == AppletType_Application || type == AppletType_SystemApplication,
        "Forwarders require full-memory application mode. Open Homebrew Menu through a title override (hold R while opening a title), not Album/applet mode.");
    require(hosversionIsAtmosphere(), "Forwarders require Atmosphere-compatible CFW with unsigned NCA/NPDM loading and homebrew service permissions. Stock firmware is unsupported.");
}
Owned readyToLaunch(const std::string& portId, Services& services)
{
    require(config().console == "switch", "Registered forwarder launching is only supported on Switch 1.");
    const auto type = appletGetAppletType();
    require(type == AppletType_Application || type == AppletType_SystemApplication
        || (type == AppletType_LibraryApplet && hosversionAtLeast(5, 0, 0)),
        "This applet mode cannot start an installed application. Reopen PortZone in full-memory mode.");
    require(validId(portId), "Invalid forwarder port ID.");
    auto owned = readOwned(portId);
    require(owned.has_value() && !owned->record.pending, "The shortcut is missing or its installation is incomplete. Remove it to recover.");
    services.open(false);
    require(hasApplication(owned->record.titleId) && databaseExists(services, owned->record.titleId),
        "The recorded shortcut is no longer installed.");
    verifyOwnership(services, *owned, true, true);
    for (const auto& content : owned->contents)
        require(contentExists(services, content), "The shortcut has missing content. Remove it and create it again.");
    std::ifstream file(sdPath(owned->record.nroPath), std::ios::binary);
    NroHeader header{};
    file.seekg(sizeof(NroStart));
    file.read(reinterpret_cast<char*>(&header), sizeof(header));
    require(file && header.magic == NROHEADER_MAGIC, "The shortcut's target NRO is missing or invalid. Reinstall the game first.");
    return std::move(*owned);
}

} // namespace

bool supported() { return config().console == "switch"; }

std::optional<Record> installed(const std::string& portId)
{
    std::lock_guard<std::mutex> lock(transactionMutex);
    if (!validId(portId)) return std::nullopt;
    try {
        const auto owned = readOwned(portId);
        if (!owned) return std::nullopt;
        if (owned->record.pending || !supported()) return owned->record;
        Services services;
        try { services.open(false); }
        catch (...) { return owned->record; } // Keep ownership visible when permissions are unavailable.
        const bool app = hasApplication(owned->record.titleId);
        const bool db = databaseExists(services, owned->record.titleId);
        bool anyContent = false, allContent = true;
        for (const auto& id : owned->contents) {
            const bool exists = contentExists(services, id);
            anyContent |= exists;
            allContent &= exists;
        }
        if (!app && !db && !anyContent) return std::nullopt; // Removed externally; Create retires the stale journal.
        Record record = owned->record;
        record.pending = !app || !db || !allContent;
        return record;
    } catch (...) { return std::nullopt; }
}

std::string create(const Options& requested)
{
    std::lock_guard<std::mutex> lock(transactionMutex);
    std::optional<Owned> transaction;
    Services services;
    bool journaled = false;
    try {
        requireRunMode();
        require(validId(requested.portId), "The port ID must be 1-128 ASCII letters, digits, dots, underscores or hyphens, not a path.");
        require(validPath(requested.nroPath), "Choose an exact canonical sdmc:/.../*.nro path without parent traversal, quotes or control characters.");
        require(validText(requested.title, 511, true), "The shortcut title must be nonempty and at most 511 UTF-8 bytes, without control characters.");
        require(validText(requested.author, 255, false), "The shortcut author must be at most 255 UTF-8 bytes, without control characters.");
        require(requested.addressBits == 32 || requested.addressBits == 36 || requested.addressBits == 39, "Select a 32-, 36- or 39-bit address space.");
        require(requested.cpuCores == 3 || requested.cpuCores == 4, "Select 3 CPU cores, or explicitly opt in to 4 CPU cores.");
        Options options = requested;
        loadNroIcon(options);
        require(jpegIcon(options.icon), "The shortcut icon must be a valid 256x256 8-bit JPEG (at most 128 KiB). The NRO's icon may need to be rebuilt.");
        services.open(true);
        if (const auto old = readOwned(options.portId)) {
            const bool app = hasApplication(old->record.titleId);
            const bool db = databaseExists(services, old->record.titleId);
            bool anyContent = false;
            for (const auto& id : old->contents) anyContent |= contentExists(services, id);
            require(!old->record.pending && !app && !db && !anyContent,
                "This port already has a tracked forwarder or interrupted transaction. Remove it first before changing the target, address space or CPU cores.");
            cleanup(services, *old, false);
        }
        const u64 titleId = titleFor(options.nroPath);
        require(!hasApplication(titleId), "This NRO's stable homebrew title ID is already occupied. No existing application was changed.");
        verifyOtherStorage(titleId);
        verifyDatabaseKeys(services.database, titleId, false);
        nx::Package package;
        const std::string error = nx::build(options, titleId, package);
        require(error.empty(), error);
        Owned owned;
        owned.portId = options.portId;
        owned.record = {titleId, options.nroPath, options.addressBits, options.cpuCores, true};
        for (size_t i = 0; i < 3; ++i) {
            owned.contents[i] = package.contents[i].id;
            require(!contentExists(services, owned.contents[i]), "A generated NCA ID already exists on the SD card. Refusing to overwrite or delete unknown content.");
            check(ncmContentStorageGeneratePlaceHolderId(&services.storage, &owned.placeholders[i]), "Generating a forwarder placeholder");
            bool exists = false;
            check(ncmContentStorageHasPlaceHolder(&services.storage, &exists, &owned.placeholders[i]), "Checking generated placeholder ownership");
            require(!exists, "A generated placeholder already exists. No content was changed.");
        }
        transaction = owned;
        writeOwned(owned); // Durable journal before the first storage mutation.
        journaled = true;
        for (size_t i = 0; i < 3; ++i) {
            const auto& content = package.contents[i];
            check(ncmContentStorageCreatePlaceHolder(&services.storage, &content.id, &owned.placeholders[i], content.data.size()), "Creating forwarder content");
            check(ncmContentStorageWritePlaceHolder(&services.storage, &owned.placeholders[i], 0, content.data.data(), content.data.size()), "Writing forwarder content");
            if (hosversionAtLeast(3, 0, 0)) check(ncmContentStorageFlushPlaceHolder(&services.storage), "Flushing forwarder content");
            check(ncmContentStorageRegister(&services.storage, &content.id, &owned.placeholders[i]), "Registering forwarder content");
        }
        // Registration must not replace a DB entry created after the initial collision check.
        verifyDatabaseKeys(services.database, titleId, false);
        check(ncmContentMetaDatabaseSet(&services.database, &package.key, &package.metadata, sizeof(package.metadata)), "Registering the forwarder metadata");
        check(ncmContentMetaDatabaseCommit(&services.database), "Committing the forwarder metadata");
        require(!hasApplication(titleId), "The title ID was registered by another application during creation. Refusing to replace its HOME-menu record.");
        check(nx::pushRecord(&services.manager, package.record), "Registering the HOME-menu application");
        check(nx::invalidateControl(&services.manager, titleId), "Refreshing the HOME-menu icon");
        require(hasApplication(titleId) && databaseExists(services, titleId), "NS/NCM did not retain the forwarder registration; installation was rolled back.");
        verifyOwnership(services, owned, true, true);
        owned.record.pending = false;
        writeOwned(owned); // Success only after NS/NCM registration and durable final ownership.
        return {};
    } catch (const std::exception& e) {
        std::string error = e.what();
        if (journaled && transaction) {
            try { cleanup(services, *transaction, true); }
            catch (const std::exception& rollback) { error += "\nRollback incomplete; the ownership journal was retained. Use Remove to recover: "; error += rollback.what(); }
        }
        return error;
    }
}

std::string remove(const std::string& portId)
{
    std::lock_guard<std::mutex> lock(transactionMutex);
    try {
        requireRunMode();
        require(validId(portId), "Invalid port ID; refusing to touch any application.");
        const auto owned = readOwned(portId);
        require(owned.has_value(), "No PortZone-owned forwarder record exists for this port. Nothing was deleted.");
        Services services;
        services.open(false);
        cleanup(services, *owned, false);
        return {};
    } catch (const std::exception& e) { return e.what(); }
}
std::string checkLaunch(const std::string& portId)
{
    std::lock_guard<std::mutex> lock(transactionMutex);
    try {
        Services services;
        readyToLaunch(portId, services);
        return {};
    } catch (const std::exception& e) { return e.what(); }
}

std::string launchInstalled(const std::string& portId)
{
    std::lock_guard<std::mutex> lock(transactionMutex);
    bool applet = false;
    try {
        check(appletInitialize(), "Opening applet services for registered-title launch");
        applet = true;
        Services services;
        const Owned owned = readyToLaunch(portId, services);
        check(appletRequestLaunchApplication(owned.record.titleId, nullptr), "Starting the installed forwarder");
        // NRO exit normally returns to hbloader. The SDK's full-exit mode performs the HOS self-exit
        // handshake, retains the needed applet services, and installs its own process-exit callback.
        __nx_applet_exit_mode = 1;
        appletExit();
        return {};
    } catch (const std::exception& e) {
        if (applet) appletExit();
        return e.what();
    }
}

std::vector<ExternalShortcut> findExternal(const std::vector<std::string>& nroPaths)
{
    std::lock_guard<std::mutex> lock(transactionMutex);
    if (!supported()) return {};
    try {
        Services services;
        services.open(false, false);
        return nx::discoverExternal(&services.manager, nroPaths);
    } catch (const std::exception& error) {
        std::fprintf(stderr, "Existing shortcut discovery: %s\n", error.what());
        return {};
    } catch (...) { return {}; } // Failure is not recognition and never supplies a synthetic title.
}

std::string checkExternalLaunch(const ExternalShortcut& shortcut)
{
    std::lock_guard<std::mutex> lock(transactionMutex);
    try {
        require(config().console == "switch", "Existing shortcut launching is supported only on Switch 1.");
        const auto type = appletGetAppletType();
        require(type == AppletType_Application || type == AppletType_SystemApplication ||
            (type == AppletType_LibraryApplet && hosversionAtLeast(5, 0, 0)),
            "This applet mode cannot start an installed application. Reopen PortZone in full-memory mode.");
        Services services;
        services.open(false, false);
        nx::verifyExternal(&services.manager, shortcut);
        return {};
    } catch (const std::exception& e) {
        nx::invalidateExternal(shortcut.titleId);
        return e.what();
    }
}

std::string launchExternal(const ExternalShortcut& shortcut)
{
    std::lock_guard<std::mutex> lock(transactionMutex);
    bool applet = false;
    try {
        require(config().console == "switch", "Existing shortcut launching is supported only on Switch 1.");
        check(appletInitialize(), "Opening applet services for existing-shortcut launch");
        applet = true;
        const auto type = appletGetAppletType();
        require(type == AppletType_Application || type == AppletType_SystemApplication ||
            (type == AppletType_LibraryApplet && hosversionAtLeast(5, 0, 0)),
            "This applet mode cannot start an installed application. Reopen PortZone in full-memory mode.");
        Services services;
        services.open(false, false);
        nx::verifyExternal(&services.manager, shortcut);
        check(appletRequestLaunchApplication(shortcut.titleId, nullptr), "Starting the verified existing shortcut");
        __nx_applet_exit_mode = 1;
        appletExit();
        return {};
    } catch (const std::exception& e) {
        if (applet) appletExit();
        nx::invalidateExternal(shortcut.titleId);
        return e.what();
    }
}
} // namespace pz::forwarder

#else
namespace pz::forwarder
{
bool supported() { return false; }
std::optional<Record> installed(const std::string&) { return std::nullopt; }
std::string create(const Options&) { return "Forwarder installation is available only in the Switch 1/libnx build; Switch 2 and desktop are unsupported."; }
std::string remove(const std::string&) { return "Forwarder removal is available only in the Switch 1/libnx build; Switch 2 and desktop are unsupported."; }
std::string checkLaunch(const std::string&) { return "Registered forwarder launching is available only on Switch 1."; }
std::string launchInstalled(const std::string&) { return "Registered forwarder launching is available only on Switch 1."; }
std::vector<ExternalShortcut> findExternal(const std::vector<std::string>&) { return {}; }
std::string checkExternalLaunch(const ExternalShortcut&) { return "Existing shortcut launching is available only on Switch 1; desktop and Switch 2 are unsupported."; }
std::string launchExternal(const ExternalShortcut&) { return "Existing shortcut launching is available only on Switch 1; desktop and Switch 2 are unsupported."; }
} // namespace pz::forwarder
#endif
