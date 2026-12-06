#pragma once
#include "formats.hpp"
#include "../forwarder.hpp"

namespace pz::forwarder::nx
{
// Caller holds the forwarder mutex and owns the service sessions.
std::string build(const Options& options, u64 titleId, Package& out);
Result deriveHeaderKey(std::array<u8, 32>& key);
Result pushRecord(Service* manager, const ContentStorageRecord& record);
Result listRecords(Service* manager, u64 titleId, ContentStorageRecord* out, u32 count, s32* written);
Result deleteRecord(Service* manager, u64 titleId);
Result invalidateControl(Service* manager, u64 titleId);
} // namespace pz::forwarder::nx
