#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace pz::forwarder::target {

struct Target {
    std::string nroPath;
    std::string argv;
};

// Returns an absolute, ASCII-case-folded SD path, or empty for invalid input.
// Only terminal CR/LF/NUL config padding is removed; Unicode bytes are unchanged.
std::string canonicalNroPath(std::string_view path);

// Recognizes bounded permanent-loader fields. argv is retained byte-for-byte
// after terminal padding removal, so arguments can be rechecked before launch.
std::optional<Target> parse(std::string_view pathText, std::string_view argvText);

} // namespace pz::forwarder::target
