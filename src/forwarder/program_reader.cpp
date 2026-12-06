#include "program_reader.hpp"
#include <algorithm>
#include <array>
#include <cstring>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string_view>

namespace pz::forwarder::nx
{
namespace
{
constexpr u64 Block = 0x4000;
constexpr u32 Empty = 0xFFFFFFFF;
void require(bool ok, const char* message) { if (!ok) throw std::runtime_error(message); }
bool region(u64 offset, u64 size, u64 bound) { return offset <= bound && size <= bound - offset; }
void readFile(FsFile& file, u64 fileSize, u64 offset, void* output, size_t size)
{
    require(region(offset, size, fileSize), "The installed NCA contains an out-of-range configuration offset.");
    u64 got = 0;
    require(R_SUCCEEDED(fsFileRead(&file, offset, output, size, FsReadOption_None, &got)) && got == size,
        "The installed NCA configuration could not be read completely.");
}
class RomReader
{
    using Pages = std::array<std::array<u8, Block>, 6>;
    FsFile& file;
    u64 fileSize, section;
    const nca::IntegrityMetaInfo& integrity;
    std::unique_ptr<Pages> pages;
    std::array<u64, 6> cached;
    void page(unsigned level, u64 block)
    {
        if (cached[level] == block) return;
        const auto& layout = integrity.info_level_hash.levels[level];
        require(block < (layout.hash_data_size + Block - 1) / Block, "The forwarder integrity block is out of range.");
        std::array<u8, SHA256_HASH_SIZE> expected{}, actual{};
        if (!level) {
            require(block == 0, "Unsupported forwarder integrity master-hash layout.");
            std::memcpy(expected.data(), integrity.master_hash, expected.size());
        } else readLevel(level - 1, block * SHA256_HASH_SIZE, expected.data(), expected.size());
        auto& bytes = (*pages)[level];
        readFile(file, fileSize, section + layout.logical_offset + block * Block, bytes.data(), bytes.size());
        sha256CalculateHash(actual.data(), bytes.data(), bytes.size());
        require(actual == expected, "The installed forwarder's RomFS integrity check failed.");
        cached[level] = block;
    }
    void readLevel(unsigned level, u64 offset, void* output, size_t size)
    {
        require(region(offset, size, integrity.info_level_hash.levels[level].hash_data_size),
            "The forwarder RomFS metadata points outside its integrity layer.");
        auto* dest = static_cast<u8*>(output);
        while (size) {
            const u64 index = offset / Block;
            page(level, index);
            const size_t within = offset % Block, amount = std::min<size_t>(size, Block - within);
            std::memcpy(dest, (*pages)[level].data() + within, amount);
            offset += amount; dest += amount; size -= amount;
        }
    }
public:
    RomReader(FsFile& file, u64 size, u64 section, u64 sectionSize, const nca::IntegrityMetaInfo& integrity)
        : file(file), fileSize(size), section(section), integrity(integrity)
    {
        cached.fill(std::numeric_limits<u64>::max());
        require(integrity.magic == 0x43465649 && integrity.version == 0x20000 && integrity.master_hash_size == 32 &&
            integrity.info_level_hash.max_layers == 7, "Unsupported forwarder RomFS integrity layout.");
        u64 end = 0;
        for (const auto& level : integrity.info_level_hash.levels) {
            require(level.block_size == 14 && level.hash_data_size > 0 && level.hash_data_size <= sectionSize &&
                level.logical_offset % Block == 0 && level.logical_offset >= end,
                "The forwarder's integrity layers are malformed or unsupported.");
            const u64 padded = (level.hash_data_size + Block - 1) / Block * Block;
            require(region(level.logical_offset, padded, sectionSize), "The forwarder's integrity layer exceeds its NCA section.");
            end = level.logical_offset + padded;
        }
        require(integrity.info_level_hash.levels[0].hash_data_size == Block,
            "Unsupported forwarder master-hash layer size.");
        // Bounded per-inspection page cache; do not zero pages that raw reads overwrite completely.
        pages.reset(new Pages);
    }
    u64 size() const { return integrity.info_level_hash.levels[5].hash_data_size; }
    void read(u64 offset, void* output, size_t size) { readLevel(5, offset, output, size); }
};
bool marker(std::string_view name)
{
    return name == "returnNroPath" || name == "returnArgv" || name == "redirectProgramId" ||
        name == "redirectPath" || name == "redirectStorage";
}
ProgramTarget readRoot(RomReader& reader)
{
    ProgramTarget result;
    romfs_header header{};
    reader.read(0, &header, sizeof(header));
    require(header.headerSize == sizeof(header) && header.dirTableSize >= sizeof(romfs_dir) &&
        header.dirTableSize <= 0x10000 && header.fileTableSize <= 0x10000 &&
        region(header.dirTableOff, header.dirTableSize, reader.size()) &&
        region(header.fileTableOff, header.fileTableSize, reader.size()) && header.fileDataOff <= reader.size(),
        "The forwarder's RomFS root tables are malformed or oversized.");
    romfs_dir root{};
    reader.read(header.dirTableOff, &root, sizeof(root));
    require(root.parent == 0 && root.nameLen == 0, "The forwarder RomFS has an invalid root directory.");
    auto nameAt = [&](u64 base, u64 tableSize, u32 offset, size_t entrySize, u32 length, std::array<char, 20>& name) {
        require(region(offset, entrySize, tableSize) && region(u64(offset) + entrySize, length, tableSize),
            "The forwarder RomFS contains an out-of-range filename.");
        if (length >= name.size()) return std::string_view();
        reader.read(base + offset + entrySize, name.data(), length);
        return std::string_view(name.data(), length);
    };
    std::array<u32, 256> visited{};
    auto visit = [&](u32 offset, size_t& count) {
        require(offset % 4 == 0 && count < visited.size() &&
            std::find(visited.begin(), visited.begin() + count, offset) == visited.begin() + count,
            "The forwarder RomFS has a cyclic or oversized root-entry chain.");
        visited[count++] = offset;
    };
    size_t count = 0;
    for (u32 offset = root.childDir; offset != Empty;) {
        visit(offset, count);
        require(region(offset, sizeof(romfs_dir), header.dirTableSize), "The forwarder root directory entry is out of range.");
        romfs_dir entry{}; reader.read(header.dirTableOff + offset, &entry, sizeof(entry));
        require(entry.parent == 0, "The forwarder root directory has an invalid parent.");
        std::array<char, 20> name{};
        if (marker(nameAt(header.dirTableOff, header.dirTableSize, offset, sizeof(entry), entry.nameLen, name))) {
            result.state = ProgramTargetState::Transient; return result;
        }
        offset = entry.sibling;
    }
    count = 0;
    std::optional<std::string> path, argv;
    for (u32 offset = root.childFile; offset != Empty;) {
        visit(offset, count);
        require(region(offset, sizeof(romfs_file), header.fileTableSize), "The forwarder root file entry is out of range.");
        romfs_file entry{}; reader.read(header.fileTableOff + offset, &entry, sizeof(entry));
        require(entry.parent == 0 && region(entry.dataOff, entry.dataSize, reader.size() - header.fileDataOff),
            "The forwarder root file has an invalid parent or data range.");
        std::array<char, 20> name{};
        const auto filename = nameAt(header.fileTableOff, header.fileTableSize, offset, sizeof(entry), entry.nameLen, name);
        if (marker(filename)) { result.state = ProgramTargetState::Transient; return result; }
        if (filename == "nextNroPath" || filename == "nextArgv") {
            auto& output = filename == "nextNroPath" ? path : argv;
            require(!output && entry.dataSize <= (filename == "nextNroPath" ? FS_MAX_PATH - 1 : 2047),
                "The forwarder target configuration is duplicated or oversized.");
            output.emplace(static_cast<size_t>(entry.dataSize), '\0');
            if (entry.dataSize) reader.read(header.fileDataOff + entry.dataOff, output->data(), output->size());
        }
        offset = entry.sibling;
    }
    if (path) if (auto parsed = target::parse(*path, argv ? std::string_view(*argv) : std::string_view{})) {
        result.state = ProgramTargetState::Recognized; result.target = std::move(*parsed);
    }
    return result;
}
}
ProgramTarget readProgramTarget(FsFile& file, u64 size, u64 titleId, const std::array<u8, 32>& key)
{
    nca::Header header{};
    readFile(file, size, 0, &header, sizeof(header));
    Aes128XtsContext crypto{};
    aes128XtsContextCreate(&crypto, key.data(), key.data() + 16, false);
    for (u64 offset = 0; offset < sizeof(header); offset += 0x200) {
        aes128XtsContextResetSector(&crypto, offset / 0x200, true);
        aes128XtsDecrypt(&crypto, reinterpret_cast<u8*>(&header) + offset, reinterpret_cast<const u8*>(&header) + offset, 0x200);
    }
    require(header.magic == nca::NCA3_MAGIC && header.content_type == nca::ContentType_Program &&
        header.program_id == titleId && header.size == size, "The registered forwarder NCA header does not agree with its application metadata.");
    size_t selected = 4;
    for (size_t i = 0; i < 4; ++i) {
        const auto& section = header.fs_table[i];
        if (!section.media_start_offset && !section.media_end_offset) continue;
        require(section.media_start_offset >= sizeof(header) / 0x200 && section.media_end_offset > section.media_start_offset &&
            u64(section.media_end_offset) * 0x200 <= size, "The installed forwarder NCA section is out of range.");
        std::array<u8, SHA256_HASH_SIZE> hash{};
        sha256CalculateHash(hash.data(), &header.fs_header[i], sizeof(header.fs_header[i]));
        require(std::memcmp(hash.data(), header.fs_header_hash[i], hash.size()) == 0, "The installed forwarder NCA filesystem-header hash is invalid.");
        if (header.fs_header[i].fs_type == nca::FileSystemType_RomFS) {
            require(selected == 4, "The installed forwarder has ambiguous RomFS sections."); selected = i;
        }
    }
    if (selected == 4) return {};
    const auto& fs = header.fs_header[selected];
    if (fs.version != 2 || fs.encryption_type != nca::EncryptionType_None || fs.hash_type != nca::HashType_HierarchicalIntegrity) return {};
    const auto& section = header.fs_table[selected];
    RomReader reader(file, size, u64(section.media_start_offset) * 0x200,
        u64(section.media_end_offset - section.media_start_offset) * 0x200, fs.hash_data.integrity_meta_info);
    return readRoot(reader);
}
}
