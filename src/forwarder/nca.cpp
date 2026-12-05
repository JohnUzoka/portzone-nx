// Adapted from Sphaira owo.cpp at 245e6f35f96cb874e0aa42e2b9f4d36c329c1de7.
// GPL-3.0; see third_party/forwarder/NOTICE and LICENSE.
#include "nx.hpp"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <initializer_list>
#include <string_view>
#include <utility>

extern "C" {
extern const unsigned char pz_hbl_main[], pz_hbl_main_end[];
extern const unsigned char pz_hbl_npdm[], pz_hbl_npdm_end[];
}

namespace pz::forwarder::nx
{
namespace
{
constexpr u32 IVFC_MAX_LEVEL = 6;
constexpr u32 IVFC_HASH_BLOCK_SIZE = 0x4000;
constexpr u32 PFS0_EXEFS_HASH_BLOCK_SIZE = 0x10000;
constexpr u32 PFS0_META_HASH_BLOCK_SIZE = 0x1000;
constexpr u32 PFS0_PADDING_SIZE = 0x200;
constexpr u32 ROMFS_ENTRY_EMPTY = 0xFFFFFFFF;

struct BufHelper
{
    std::vector<u8> buf;
    size_t offset = 0;
    void write(const void* data, size_t size)
    {
        if (size > buf.max_size() - offset) throw std::length_error("Forwarder image too large");
        if (offset + size > buf.size()) buf.resize(offset + size);
        if (size) std::memcpy(buf.data() + offset, data, size);
        offset += size;
    }
    void seek(size_t where) { offset = where; }
    size_t tell() const { return offset; }
};
struct Bytes
{
    const u8* ptr;
    size_t length;
    const u8* data() const { return ptr; }
    size_t size() const { return length; }
};
struct FileEntry { std::string_view name; Bytes data; };
using FileEntries = std::initializer_list<FileEntry>;
struct Pfs0Header { u32 magic, total_files, string_table_size, padding; };
struct Pfs0FileTable { u64 data_offset, data_size; u32 name_offset, padding; };

size_t write_padding(BufHelper& buf, size_t offset, size_t block)
{
    const size_t padding = (block - offset % block) % block;
    if (padding) {
        buf.buf.resize(buf.tell() + padding);
        buf.seek(buf.tell() + padding);
    }
    return padding;
}
size_t align(size_t offset, size_t block) { return (offset + block - 1) & ~(block - 1); }
u32 path_hash(std::string_view name)
{
    u32 hash = 123456789;
    for (u8 c : name) hash = ((hash >> 5) | (hash << 27)) ^ c;
    return hash;
}

// Flat root only: the forwarder's two path/argv files or its two control files.
// Fixed hash tables and contiguous metadata avoid upstream's per-entry calloc/list copies.
std::vector<u8> romfs_build(const FileEntries& entries, u64* out_size)
{
    BufHelper buf;
    std::array<u8, 128> table{};
    std::array<u32, 2> offsets{};
    if (entries.size() > offsets.size()) throw std::length_error("Too many forwarder RomFS files");
    size_t table_size = 0, file_data_size = 0;
    for (size_t i = 0; i < entries.size(); ++i) {
        const auto& file = entries.begin()[i];
        const size_t entry_size = align(sizeof(romfs_file) + file.name.size(), 4);
        if (entry_size > table.size() - table_size) throw std::length_error("Forwarder RomFS filename table too large");
        offsets[i] = table_size;
        table_size += entry_size;
        file_data_size = align(file_data_size, 0x10) + file.data.size();
    }
    romfs_header header{};
    header.headerSize = sizeof(header);
    header.fileDataOff = 0x200;
    header.dirHashTableOff = align(header.fileDataOff + file_data_size, 4);
    header.dirHashTableSize = 3 * sizeof(u32);
    header.dirTableOff = header.dirHashTableOff + header.dirHashTableSize;
    header.dirTableSize = sizeof(romfs_dir);
    header.fileHashTableOff = header.dirTableOff + header.dirTableSize;
    header.fileHashTableSize = 3 * sizeof(u32);
    header.fileTableOff = header.fileHashTableOff + header.fileHashTableSize;
    header.fileTableSize = table_size;
    buf.buf.reserve(align(header.fileTableOff + table_size, IVFC_HASH_BLOCK_SIZE));
    buf.write(&header, sizeof(header));
    const u32 dir_hash[3] = {0, ROMFS_ENTRY_EMPTY, ROMFS_ENTRY_EMPTY}; // empty root name hash % 3 = 0
    u32 file_hash[3] = {ROMFS_ENTRY_EMPTY, ROMFS_ENTRY_EMPTY, ROMFS_ENTRY_EMPTY};
    size_t data_offset = 0;
    for (size_t i = 0; i < entries.size(); ++i) {
        const auto& file = entries.begin()[i];
        data_offset = align(data_offset, 0x10);
        romfs_file entry{};
        entry.parent = 0;
        entry.sibling = i + 1 < entries.size() ? offsets[i + 1] : ROMFS_ENTRY_EMPTY;
        entry.dataOff = data_offset;
        entry.dataSize = file.data.size();
        entry.nameLen = file.name.size();
        const u32 bucket = path_hash(file.name) % 3;
        entry.nextHash = file_hash[bucket];
        file_hash[bucket] = offsets[i];
        std::memcpy(table.data() + offsets[i], &entry, sizeof(entry));
        std::memcpy(table.data() + offsets[i] + sizeof(entry), file.name.data(), file.name.size());
        buf.seek(header.fileDataOff + data_offset);
        buf.write(file.data.data(), file.data.size());
        data_offset += file.data.size();
    }
    romfs_dir root{};
    root.parent = 0;
    root.sibling = root.childDir = root.nextHash = ROMFS_ENTRY_EMPTY;
    root.childFile = entries.size() == 0 ? ROMFS_ENTRY_EMPTY : 0;
    buf.seek(header.dirHashTableOff);
    buf.write(dir_hash, sizeof(dir_hash));
    buf.write(&root, sizeof(root));
    buf.write(file_hash, sizeof(file_hash));
    buf.write(table.data(), table_size);
    *out_size = buf.tell();
    write_padding(buf, buf.tell(), IVFC_HASH_BLOCK_SIZE);
    return std::move(buf.buf);
}

Content finish(BufHelper&& buf, NcmContentType type)
{
    Content out;
    out.type = type;
    sha256CalculateHash(out.hash.data(), buf.buf.data(), buf.buf.size());
    std::memcpy(&out.id, out.hash.data(), sizeof(out.id));
    out.data = std::move(buf.buf);
    return out;
}
std::array<u8, SHA256_HASH_SIZE> build_ivfc_master_hash(const std::vector<u8>& level1)
{
    std::array<u8, SHA256_HASH_SIZE> hash{};
    sha256CalculateHash(hash.data(), level1.data(), level1.size());
    return hash;
}
auto build_pfs0(const FileEntries& entries) -> std::vector<u8> {
    BufHelper buf;

    Pfs0Header header{};
    std::array<Pfs0FileTable, 2> file_table{};
    std::array<char, 64> string_table{};
    if (entries.size() > file_table.size()) throw std::length_error("Too many forwarder PFS files");
    size_t string_offset = 0;
    size_t data_offset = 0;
    for (size_t i = 0; i < entries.size(); ++i) {
        const auto& file = entries.begin()[i];
        if (file.name.size() + 1 > string_table.size() - string_offset)
            throw std::length_error("Forwarder PFS filename table too large");
        file_table[i].data_offset = data_offset;
        file_table[i].data_size = file.data.size();
        file_table[i].name_offset = string_offset;
        std::memcpy(string_table.data() + string_offset, file.name.data(), file.name.size());
        data_offset += file.data.size();
        string_offset += file.name.size() + 1;
    }

    // align table
    const size_t string_table_size = align(string_offset, 0x20);

    header.magic = 0x30534650;
    header.total_files = entries.size();
    header.string_table_size = string_table_size;
    header.padding = 0;

    buf.write(&header, sizeof(header));
    buf.write(file_table.data(), sizeof(Pfs0FileTable) * entries.size());
    buf.write(string_table.data(), string_table_size);

    for (const auto&e : entries) {
        buf.write(e.data.data(), e.data.size());
    }

    return std::move(buf.buf);
}

auto build_pfs0_hash_table(const std::vector<u8>& pfs0, u32 block_size) -> std::vector<u8> {
    BufHelper buf;
    u8 hash[SHA256_HASH_SIZE];
    u32 read_size = block_size;

    for (u32 i = 0; i < pfs0.size(); i += read_size) {
        if (i + read_size >= pfs0.size()) {
            read_size = pfs0.size() - i;
        }
        sha256CalculateHash(hash, pfs0.data() + i, read_size);
        buf.write(hash, sizeof(hash));
    }

    return std::move(buf.buf);
}

auto build_pfs0_master_hash(const std::vector<u8>& pfs0_hash_table) -> std::array<u8, SHA256_HASH_SIZE> {
    std::array<u8, SHA256_HASH_SIZE> hash{};
    sha256CalculateHash(hash.data(), pfs0_hash_table.data(), pfs0_hash_table.size());
    return hash;
}

void write_nca_padding(BufHelper& buf) {
    write_padding(buf, buf.tell(), 0x200);
}

void nca_encrypt_header(nca::Header* header, const std::array<u8, 32>& key) {
    Aes128XtsContext ctx{};
    aes128XtsContextCreate(&ctx, key.data(), key.data() + 0x10, true);

    u8 sector{};
    for (u64 pos = 0; pos < 0xC00; pos += 0x200) {
        aes128XtsContextResetSector(&ctx, sector++, true);
        aes128XtsEncrypt(&ctx, (u8*)header + pos, (const u8*)header + pos, 0x200);
    }
}

void write_nca_section(nca::Header& nca_header, u8 index, u64 start, u64 end) {
    auto& section = nca_header.fs_table[index];
    section.media_start_offset = start / 0x200; // 0xC00 / 0x200
    section.media_end_offset = end / 0x200; // Section end offset / 200
    section._0x8[0] = 0x1; // Always 1
}

void write_nca_fs_header_pfs0(nca::Header& nca_header, u8 index, const std::array<u8, SHA256_HASH_SIZE>& master_hash, u64 hash_table_size, u32 block_size) {
    auto& fs_header = nca_header.fs_header[index];
    fs_header.hash_type = nca::HashType_HierarchicalSha256;
    fs_header.fs_type = nca::FileSystemType_PFS0;
    fs_header.version = 0x2; // Always 2
    fs_header.hash_data.hierarchical_sha256_data.layer_count = 0x2;
    fs_header.hash_data.hierarchical_sha256_data.block_size = block_size;
    fs_header.encryption_type = nca::EncryptionType_None;
    fs_header.hash_data.hierarchical_sha256_data.hash_layer.size = hash_table_size;
    std::memcpy(fs_header.hash_data.hierarchical_sha256_data.master_hash, master_hash.data(), master_hash.size());
    sha256CalculateHash(&nca_header.fs_header_hash[index], &fs_header, sizeof(fs_header));
}

void write_nca_fs_header_romfs(nca::Header& nca_header, u8 index) {
    auto& fs_header = nca_header.fs_header[index];
    fs_header.hash_type = nca::HashType_HierarchicalIntegrity;
    fs_header.fs_type = nca::FileSystemType_RomFS;
    fs_header.version = 0x2; // Always 2
    fs_header.hash_data.integrity_meta_info.magic = 0x43465649;
    fs_header.hash_data.integrity_meta_info.version = 0x20000; // Always 0x20000
    fs_header.hash_data.integrity_meta_info.master_hash_size = SHA256_HASH_SIZE;
    fs_header.hash_data.integrity_meta_info.info_level_hash.max_layers = 0x7;
    fs_header.encryption_type = nca::EncryptionType_None;
    fs_header.hash_data.integrity_meta_info.info_level_hash.levels[5].block_size = 0x0E; // 0x4000
    sha256CalculateHash(&nca_header.fs_header_hash[index], &fs_header, sizeof(fs_header));
}

void write_nca_pfs0(nca::Header& nca_header, u8 index, const FileEntries& entries, u32 block_size, BufHelper& buf) {
    const auto pfs0 = build_pfs0(entries);
    const auto pfs0_hash_table = build_pfs0_hash_table(pfs0, block_size);
    const auto pfs0_master_hash = build_pfs0_master_hash(pfs0_hash_table);

    buf.write(pfs0_hash_table.data(), pfs0_hash_table.size());
    const auto padding_size = write_padding(buf, pfs0_hash_table.size(), PFS0_PADDING_SIZE);

    nca_header.fs_header[index].hash_data.hierarchical_sha256_data.pfs0_layer.offset = pfs0_hash_table.size() + padding_size;
    nca_header.fs_header[index].hash_data.hierarchical_sha256_data.pfs0_layer.size = pfs0.size();

    buf.write(pfs0.data(), pfs0.size());
    write_nca_padding(buf);

    const auto section_start = index == 0 ? sizeof(nca_header) : nca_header.fs_table[index-1].media_end_offset * 0x200;
    write_nca_section(nca_header, index, section_start, buf.tell());
    write_nca_fs_header_pfs0(nca_header, index, pfs0_master_hash, pfs0_hash_table.size(), block_size);
}

auto ivfc_create_level(const std::vector<u8>& src) -> std::vector<u8> {
    BufHelper buf;
    u8 hash[SHA256_HASH_SIZE];
    u64 read_size = IVFC_HASH_BLOCK_SIZE;

    for (u32 i = 0; i < src.size(); i += read_size) {
        if (i + read_size >= src.size()) {
            read_size = src.size() - i;
        }
        sha256CalculateHash(hash, src.data() + i, read_size);
        buf.write(hash, sizeof(hash));
    }

    write_padding(buf, buf.tell(), IVFC_HASH_BLOCK_SIZE);

    return std::move(buf.buf);
}

void write_nca_romfs(nca::Header& nca_header, u8 index, const FileEntries& entries, u32 block_size, BufHelper& buf) {
    auto& fs_header = nca_header.fs_header[index];
    auto& meta_info = fs_header.hash_data.integrity_meta_info;
    auto& info_level_hash = meta_info.info_level_hash;

    std::vector<u8> ivfc[IVFC_MAX_LEVEL];

    ivfc[5] = romfs_build(entries, &info_level_hash.levels[5].hash_data_size);

    for (int b = 4; b >= 0; b--) {
        ivfc[b] = ivfc_create_level(ivfc[b + 1]);
        info_level_hash.levels[b].hash_data_size = ivfc[b].size();
        info_level_hash.levels[b].block_size = 0x0E; // 0x4000
    }

    info_level_hash.levels[0].logical_offset = 0;
    for (int i = 1; i <= 5; i++) {
        info_level_hash.levels[i].logical_offset = info_level_hash.levels[i - 1].logical_offset + info_level_hash.levels[i - 1].hash_data_size;
    }

    for (const auto& iv : ivfc) {
        buf.write(iv.data(), iv.size());
    }

    write_nca_padding(buf);

    const auto ivfc_master_hash = build_ivfc_master_hash(ivfc[0]);
    std::memcpy(meta_info.master_hash, ivfc_master_hash.data(), sizeof(meta_info.master_hash));

    const auto section_start = index == 0 ? sizeof(nca_header) : nca_header.fs_table[index-1].media_end_offset * 0x200;
    write_nca_section(nca_header, index, section_start, buf.tell());
    write_nca_fs_header_romfs(nca_header, index);
}

void write_nca_header_encypted(nca::Header& nca_header, u64 tid, const std::array<u8, 32>& key, nca::ContentType type, BufHelper& buf) {
    nca_header.magic = nca::NCA3_MAGIC;
    nca_header.distribution_type = nca::DistributionType_System;
    nca_header.content_type = type;
    nca_header.program_id = tid;
    nca_header.sdk_version = 0x000C1100;
    nca_header.size = buf.tell();

    nca_encrypt_header(&nca_header, key);
    buf.seek(0);
    buf.write(&nca_header, sizeof(nca_header));
}

auto create_program_nca(u64 tid, const std::array<u8, 32>& key, const FileEntries& exefs, const FileEntries& romfs) -> Content {
    BufHelper buf;
    nca::Header nca_header{};
    buf.write(&nca_header, sizeof(nca_header));

    write_nca_pfs0(nca_header, 0, exefs, PFS0_EXEFS_HASH_BLOCK_SIZE, buf);
    write_nca_romfs(nca_header, 1, romfs, IVFC_HASH_BLOCK_SIZE, buf);
    write_nca_header_encypted(nca_header, tid, key, nca::ContentType_Program, buf);

    return finish(std::move(buf), NcmContentType_Program);
}

auto create_control_nca(u64 tid, const std::array<u8, 32>& key, const FileEntries& romfs) -> Content{
    nca::Header nca_header{};
    BufHelper buf;
    buf.write(&nca_header, sizeof(nca_header));

    write_nca_romfs(nca_header, 0, romfs, IVFC_HASH_BLOCK_SIZE, buf);
    write_nca_header_encypted(nca_header, tid, key, nca::ContentType_Control, buf);

    return finish(std::move(buf), NcmContentType_Control);
}

bool patch_capability(std::vector<u8>& data, size_t offset, size_t size, u32 bits, u32 value)
{
    if (offset > data.size() || size > data.size() - offset || size % 4) return false;
    const u32 pattern = (1U << bits) - 1;
    const u32 mask = (1U << bits) | pattern;
    for (size_t i = 0; i < size; i += 4) {
        u32 capability;
        std::memcpy(&capability, data.data() + offset + i, sizeof(capability));
        if ((capability & mask) != pattern) continue;
        capability = value | pattern;
        std::memcpy(data.data() + offset + i, &capability, sizeof(capability));
        return true;
    }
    return false;
}

bool patch_npdm(std::vector<u8>& data, u64 titleId, int addressBits, int cpuCores)
{
    if (data.size() < sizeof(npdm::Meta)) return false;
    npdm::Meta meta;
    std::memcpy(&meta, data.data(), sizeof(meta));
    const auto region = [&](size_t offset, size_t size) {
        return offset <= data.size() && size <= data.size() - offset;
    };
    if (meta.magic != 0x4154454D || !region(meta.aci0_offset, meta.aci0_size) ||
        !region(meta.acid_offset, meta.acid_size) || meta.aci0_size < sizeof(npdm::Aci0) ||
        meta.acid_size < sizeof(npdm::Acid)) return false;
    npdm::Aci0 aci;
    npdm::Acid acid;
    std::memcpy(&aci, data.data() + meta.aci0_offset, sizeof(aci));
    std::memcpy(&acid, data.data() + meta.acid_offset, sizeof(acid));
    if (aci.magic != 0x30494341 || acid.magic != 0x44494341 ||
        aci.kac_offset > meta.aci0_size || aci.kac_size > meta.aci0_size - aci.kac_offset ||
        acid.kac_offset > meta.acid_size || acid.kac_size > meta.acid_size - acid.kac_offset) return false;
    meta.flags = (meta.flags & ~0xE) | ((addressBits == 32 ? 0 : addressBits == 36 ? 1 : 3) << 1);
    aci.program_id = acid.program_id_min = acid.program_id_max = titleId;
    const u32 coreFlags = cpuCores == 4 ? 0x030073F0 : 0x020073B0;
    if (!patch_capability(data, meta.aci0_offset + aci.kac_offset, aci.kac_size, 3, coreFlags) ||
        !patch_capability(data, meta.acid_offset + acid.kac_offset, acid.kac_size, 3, coreFlags)) return false;

    // Atmosphere 1.8.0 changed MiscFlags on HOS 19. Match owo's automatic ForceDebug policy.
    u64 version = 0;
    if (R_SUCCEEDED(splInitialize())) {
        const Result rc = splGetConfig(static_cast<SplConfigItem>(65000), &version);
        splExit();
        if (R_SUCCEEDED(rc) && (version >> 40) >= MAKEHOSVERSION(1, 8, 0)) {
            if (!patch_capability(data, meta.aci0_offset + aci.kac_offset, aci.kac_size, 16, BIT(19)) ||
                !patch_capability(data, meta.acid_offset + acid.kac_offset, acid.kac_size, 16, BIT(19))) return false;
        }
    }
    std::memcpy(data.data(), &meta, sizeof(meta));
    std::memcpy(data.data() + meta.aci0_offset, &aci, sizeof(aci));
    std::memcpy(data.data() + meta.acid_offset, &acid, sizeof(acid));
    return true;
}

Result derive_header_key(std::array<u8, 32>& key)
{
    // Only the SPL portion of keys::parse_keys(out, false); no prod.keys or ticket material.
    constexpr u8 kekSource[16] = {
        0x1F, 0x12, 0x91, 0x3A, 0x4A, 0xCB, 0xF0, 0x0D, 0x4C, 0xDE, 0x3A, 0xF6, 0xD5, 0x23, 0x88, 0x2A
    };
    constexpr u8 keySource[32] = {
        0x5A, 0x3E, 0xD8, 0x4F, 0xDE, 0xC0, 0xD8, 0x26, 0x31, 0xF7, 0xE2, 0x5D, 0x19, 0x7B, 0xF5, 0xD0,
        0x1C, 0x9B, 0x7B, 0xFA, 0xF6, 0x28, 0x18, 0x3D, 0x71, 0xF6, 0x4D, 0x73, 0xF1, 0x50, 0xB9, 0xD2
    };
    u8 kek[16]{};
    Result rc = splCryptoGenerateAesKek(kekSource, 0, 0, kek);
    if (R_SUCCEEDED(rc)) rc = splCryptoGenerateAesKey(kek, keySource, key.data());
    if (R_SUCCEEDED(rc)) rc = splCryptoGenerateAesKey(kek, keySource + 16, key.data() + 16);
    std::memset(kek, 0, sizeof(kek));
    return rc;
}

void create_meta(u64 tid, const std::array<u8, 32>& key, Package& package)
{
    struct CnmtHeader {
        u64 title_id;
        u32 title_version;
        u8 meta_type, platform;
        NcmContentMetaHeader meta_header;
        u8 install_type, reserved17;
        u32 required_sys_version;
        u8 reserved1C[4];
    } header{};
    static_assert(sizeof(header) == 0x20);
    NcmApplicationMetaExtendedHeader extended{};
    header.title_id = tid;
    header.meta_type = NcmContentMetaType_Application;
    header.meta_header.extended_header_size = sizeof(extended);
    header.meta_header.content_count = 2;
    // No content-meta entries follow the content infos (unlike owo's old count of one).
    header.meta_header.content_meta_count = 0;
    header.meta_header.storage_id = NcmStorageId_SdCard;
    extended.patch_id = tid | 0x800;
    std::array<NcmPackagedContentInfo, 2> infos{};
    for (size_t i = 0; i < infos.size(); ++i) {
        const auto& content = package.contents[i];
        std::memcpy(infos[i].hash, content.hash.data(), content.hash.size());
        infos[i].info.content_id = content.id;
        infos[i].info.content_type = content.type;
        ncmU64ToContentInfoSize(content.data.size(), &infos[i].info);
    }
    BufHelper cnmt;
    cnmt.write(&header, sizeof(header));
    cnmt.write(&extended, sizeof(extended));
    cnmt.write(infos.data(), sizeof(infos));
    std::array<u8, 32> digest{};
    sha256CalculateHash(digest.data(), cnmt.buf.data(), cnmt.buf.size());
    cnmt.write(digest.data(), digest.size());
    char filename[40];
    std::snprintf(filename, sizeof(filename), "Application_%016llX.cnmt", static_cast<unsigned long long>(tid));
    const FileEntries files{{filename, {cnmt.buf.data(), cnmt.buf.size()}}};
    BufHelper buf;
    nca::Header ncaHeader{};
    buf.write(&ncaHeader, sizeof(ncaHeader));
    write_nca_pfs0(ncaHeader, 0, files, PFS0_META_HASH_BLOCK_SIZE, buf);
    write_nca_header_encypted(ncaHeader, tid, key, nca::ContentType_Meta, buf);
    package.contents[2] = finish(std::move(buf), NcmContentType_Meta);

    package.key.id = tid;
    package.key.type = NcmContentMetaType_Application;
    package.key.install_type = NcmContentInstallType_Full;
    package.record.key = package.key;
    package.record.storage_id = NcmStorageId_SdCard;
    package.metadata.header = header.meta_header;
    package.metadata.header.content_count = 3;
    package.metadata.header.storage_id = 0;
    package.metadata.extended = extended;
    package.metadata.infos[0].content_id = package.contents[2].id;
    package.metadata.infos[0].content_type = NcmContentType_Meta;
    ncmU64ToContentInfoSize(package.contents[2].data.size(), &package.metadata.infos[0]);
    package.metadata.infos[1] = infos[0].info;
    package.metadata.infos[2] = infos[1].info;
}
} // namespace

std::string build(const Options& options, u64 titleId, Package& out)
{
    std::array<u8, 32> key{};
    const Result rc = derive_header_key(key);
    if (R_FAILED(rc)) {
        char message[160];
        std::snprintf(message, sizeof(message), "Cannot derive the NCA header key through SPL (0x%08X). Allow spl:crypto in your CFW homebrew permissions.", rc);
        return message;
    }
    std::vector<u8> npdm(pz_hbl_npdm, pz_hbl_npdm_end);
    if (!patch_npdm(npdm, titleId, options.addressBits, options.cpuCores))
        return "The embedded loader NPDM does not contain the required address-space/core capabilities. Rebuild PortZone with devkitPro npdmtool.";
    const std::string argv = '"' + options.nroPath + '"';
    const FileEntries exefs{{"main", {pz_hbl_main, static_cast<size_t>(pz_hbl_main_end - pz_hbl_main)}},
        {"main.npdm", {npdm.data(), npdm.size()}}};
    const FileEntries paths{{"nextArgv", {reinterpret_cast<const u8*>(argv.data()), argv.size()}},
        {"nextNroPath", {reinterpret_cast<const u8*>(options.nroPath.data()), options.nroPath.size()}}};
    out.contents[0] = create_program_nca(titleId, key, exefs, paths);

    // Build a clean control property: never inherit a game's save-data, DLC or network requirements.
    NacpStruct nacp{};
    static_assert(sizeof(nacp) == 0x4000);
    // Both old libnx's lang[] and new libnx's lang_data.lang[] occupy these same first 0x3000 bytes.
    auto* languages = reinterpret_cast<NacpLanguageEntry*>(&nacp);
    for (size_t i = 0; i < 16; ++i) {
        std::memcpy(languages[i].name, options.title.c_str(), options.title.size() + 1);
        std::memcpy(languages[i].author, options.author.c_str(), options.author.size() + 1);
    }
    nacp.supported_language_flag = 0xFFFF;
    std::memset(nacp.rating_age, -1, sizeof(nacp.rating_age));
    std::memcpy(nacp.display_version, "1.0.0", 6);
    nacp.add_on_content_registration_type = 1;
    nacp.video_capture = 2;
    nacp.presence_group_id = nacp.save_data_owner_id = nacp.pseudo_device_id_seed = titleId;
    nacp.add_on_content_base_id = titleId ^ 0x1000;
    for (auto& id : nacp.local_communication_id) id = titleId;
    nacp.logo_type = 2;
    std::memcpy(&nacp.application_error_code_category, "portzone", 8);
    const FileEntries control{{"control.nacp", {reinterpret_cast<const u8*>(&nacp), sizeof(nacp)}},
        {"icon_AmericanEnglish.dat", {options.icon.data(), options.icon.size()}}};
    out.contents[1] = create_control_nca(titleId, key, control);
    create_meta(titleId, key, out);
    std::memset(key.data(), 0, key.size());
    return {};
}
} // namespace pz::forwarder::nx
