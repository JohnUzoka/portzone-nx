#pragma once
#include "nx.hpp"
#include "target.hpp"

namespace pz::forwarder::nx
{
enum class ProgramTargetState { Unrecognized, Transient, Recognized };
struct ProgramTarget
{
    ProgramTargetState state = ProgramTargetState::Unrecognized;
    target::Target target;
};
// Reads only the registered NCA's header and integrity-checked, plaintext forwarder configuration.
// The caller owns the content-storage file and SPL-derived header key. Unsupported formats never match.
ProgramTarget readProgramTarget(FsFile& file, u64 size, u64 titleId, const std::array<u8, 32>& headerKey);
}
