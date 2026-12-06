#pragma once
// Narrowed from Sphaira 245e6f35f96cb874e0aa42e2b9f4d36c329c1de7 (GPL-3.0).
// Provenance and licenses: third_party/forwarder/NOTICE.
#include <switch.h>
#include <array>
#include <vector>

namespace pz::forwarder::nx
{
struct ContentStorageRecord
{
    NcmContentMetaKey key;
    u8 storage_id;
    u8 padding[7];
};
static_assert(sizeof(ContentStorageRecord) == 0x18);

struct MetaData
{
    NcmContentMetaHeader header;
    NcmApplicationMetaExtendedHeader extended;
    NcmContentInfo infos[3];
};

struct Content
{
    std::vector<u8> data;
    NcmContentId id{};
    std::array<u8, SHA256_HASH_SIZE> hash{};
    NcmContentType type;
};

struct Package
{
    std::array<Content, 3> contents;
    NcmContentMetaKey key{};
    ContentStorageRecord record{};
    MetaData metadata{};
};

namespace npdm
{
struct Meta
{
    u32 magic, signature_key_generation, reserved8;
    u8 flags, reservedD, main_thread_priority, main_thread_core_num;
    u32 reserved10, sys_resource_size, version, main_thread_stack_size;
    char title_name[0x10], product_code[0x10];
    u8 reserved40[0x30];
    u32 aci0_offset, aci0_size, acid_offset, acid_size;
};
struct Acid
{
    u8 rsa_sig[0x100], rsa_pub[0x100];
    u32 magic, size;
    u8 version, reserved209[3];
    u32 flags;
    u64 program_id_min, program_id_max;
    u32 fac_offset, fac_size, sac_offset, sac_size, kac_offset, kac_size;
    u8 reserved238[8];
};
struct Aci0
{
    u32 magic;
    u8 reserved4[0xC];
    u64 program_id;
    u8 reserved18[8];
    u32 fac_offset, fac_size, sac_offset, sac_size, kac_offset, kac_size;
    u8 reserved38[8];
};
static_assert(sizeof(Meta) == 0x80 && sizeof(Acid) == 0x240 && sizeof(Aci0) == 0x40);
}

namespace nca
{
constexpr u32 NCA3_MAGIC = 0x3341434E;
enum ContentType { ContentType_Program = 0, ContentType_Meta = 1, ContentType_Control = 2 };
enum DistributionType { DistributionType_System = 0 };
enum FileSystemType { FileSystemType_RomFS = 0, FileSystemType_PFS0 = 1 };
enum HashType { HashType_HierarchicalSha256 = 2, HashType_HierarchicalIntegrity = 3 };
enum EncryptionType { EncryptionType_None = 1 };
struct SectionTableEntry
{
    u32 media_start_offset, media_end_offset;
    u8 _0x8[4], _0xC[4];
};
struct LayerRegion { u64 offset, size; };
struct HierarchicalSha256Data
{
    u8 master_hash[0x20];
    u32 block_size, layer_count;
    LayerRegion hash_layer, pfs0_layer, unused_layers[3];
    u8 reserved78[0x80];
};
#pragma pack(push, 1)
struct IntegrityLevel { u64 logical_offset, hash_data_size; u32 block_size, reserved14; };
#pragma pack(pop)
struct InfoLevelHash
{
    u32 max_layers;
    IntegrityLevel levels[6];
    u8 signature_salt[0x20];
};
struct IntegrityMetaInfo
{
    u32 magic, version, master_hash_size;
    InfoLevelHash info_level_hash;
    u8 master_hash[0x20], reservedE0[0x18];
};
struct FsHeader
{
    u16 version;
    u8 fs_type, hash_type, encryption_type, metadata_hash_type, reserved6[2];
    union
    {
        HierarchicalSha256Data hierarchical_sha256_data;
        IntegrityMetaInfo integrity_meta_info;
    } hash_data;
    u8 reserved100[0x100];
};
struct Header
{
    u8 rsa_fixed_key[0x100], rsa_npdm[0x100];
    u32 magic;
    u8 distribution_type, content_type, old_key_gen, kaek_index;
    u64 size, program_id;
    u32 context_id, sdk_version;
    u8 key_gen, sig_key_gen, reserved222[0xE];
    FsRightsId rights_id;
    SectionTableEntry fs_table[4];
    u8 fs_header_hash[4][0x20], key_area[4][0x10], reserved340[0xC0];
    FsHeader fs_header[4];
};
static_assert(sizeof(HierarchicalSha256Data) == 0xF8 && sizeof(IntegrityMetaInfo) == 0xF8);
static_assert(sizeof(FsHeader) == 0x200 && sizeof(Header) == 0xC00);
}
} // namespace pz::forwarder::nx
