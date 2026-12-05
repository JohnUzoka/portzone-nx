// Narrowly adapted from Sphaira yati/nx/ns.cpp (GPL-3.0), pinned in third_party/forwarder/NOTICE.
#include "nx.hpp"

namespace pz::forwarder::nx
{
Result pushRecord(Service* manager, const ContentStorageRecord& record)
{
    const struct { u8 event; u8 padding[7]; u64 titleId; } in = {3, {}, record.key.id};
    // ApplicationRecordType_Installed = 3. See upstream ns.hpp.
    return serviceDispatchIn(manager, 16, in,
        .buffer_attrs = {SfBufferAttr_HipcMapAlias | SfBufferAttr_In},
        .buffers = {{&record, sizeof(record)}});
}
Result listRecords(Service* manager, u64 titleId, ContentStorageRecord* out, u32 count, s32* written)
{
    const struct { u64 offset, titleId; } in = {0, titleId};
    return serviceDispatchInOut(manager, 17, in, *written,
        .buffer_attrs = {SfBufferAttr_HipcMapAlias | SfBufferAttr_Out},
        .buffers = {{out, sizeof(*out) * count}});
}
Result deleteRecord(Service* manager, u64 titleId) { return serviceDispatchIn(manager, 27, titleId); }
Result invalidateControl(Service* manager, u64 titleId) { return serviceDispatchIn(manager, 404, titleId); }
} // namespace pz::forwarder::nx
