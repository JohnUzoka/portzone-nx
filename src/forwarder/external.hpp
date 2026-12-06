#pragma once
#include "nx.hpp"

namespace pz::forwarder::nx
{
// Caller holds transactionMutex and has opened NCM, NS and the application manager.
std::vector<ExternalShortcut> discoverExternal(Service* manager, const std::vector<std::string>& nroPaths);
// Failed launch checks retire only recognition data, never ownership or installed content.
void invalidateExternal(u64 titleId);
// Never consults the recognition cache. Throws an actionable error on any failed revalidation.
void verifyExternal(Service* manager, const ExternalShortcut& shortcut);
} // namespace pz::forwarder::nx
