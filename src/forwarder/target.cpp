#include "target.hpp"

namespace pz::forwarder::target {
namespace {

constexpr std::size_t PathLimit = 768;
constexpr std::size_t ArgvLimit = 2048;

char asciiLower(char c)
{
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : c;
}

bool isPadding(char c)
{
    return c == '\0' || c == '\r' || c == '\n';
}

std::string_view withoutPadding(std::string_view text)
{
    while (!text.empty() && isPadding(text.back()))
        text.remove_suffix(1);
    return text;
}

bool samePath(std::string_view left, std::string_view right)
{
    if (left.size() != right.size())
        return false;
    for (std::size_t i = 0; i < left.size(); ++i)
        if (asciiLower(left[i]) != asciiLower(right[i]))
            return false;
    return true;
}

// Returns a validated view without allocating or changing the caller's bytes.
std::optional<std::string_view> validPath(std::string_view text)
{
    if (text.size() >= PathLimit)
        return std::nullopt;
    text = withoutPadding(text);
    // The actual loader strips exactly this lowercase device prefix.
    if (text.substr(0, 6) == "sdmc:/")
        text.remove_prefix(5);
    if (text.size() < 5 || text.front() != '/' ||
        !samePath(text.substr(text.size() - 4), ".nro"))
        return std::nullopt;

    std::size_t componentStart = 1;
    for (std::size_t i = 1; i <= text.size(); ++i)
    {
        if (i == text.size() || text[i] == '/')
        {
            const auto component = text.substr(componentStart, i - componentStart);
            // FAT trailing dots/spaces are ambiguous aliases, not distinct paths.
            if (component.empty() || component == "." || component == ".." ||
                component.back() == '.' || component.back() == ' ')
                return std::nullopt;
            componentStart = i + 1;
            continue;
        }
        const auto c = static_cast<unsigned char>(text[i]);
        if (c < 0x20 || c == 0x7f || c == ':' || c == '\\' || c == '"' ||
            c == '*' || c == '?' || c == '<' || c == '>' || c == '|')
            return std::nullopt;
    }
    return text;
}

std::string canonical(std::string_view path)
{
    std::string result(path);
    for (auto& c : result)
        c = asciiLower(c);
    return result;
}

bool validArgv(std::string_view args, std::string_view path)
{
    if (args.empty())
        return true;
    for (const unsigned char c : args)
        if (c < 0x20 || c == 0x7f)
            return false;

    // libnx runtime/argv.c recognizes only a leading double quote. It has no
    // shell escaping, single-quote syntax, or concatenated quoted fragments.
    // Accept a strict subset: whole nonempty quoted tokens or unquoted tokens,
    // separated by spaces. Reject empty quotes and adjacent fragments rather
    // than relying on libnx's surprising handling of malformed input.
    std::size_t cursor = 0;
    bool first = true;
    while (cursor < args.size())
    {
        while (cursor < args.size() && args[cursor] == ' ')
            ++cursor;
        if (cursor == args.size())
            break;
        const bool quoted = args[cursor] == '"';
        const std::size_t start = cursor + (quoted ? 1 : 0);
        cursor = start;
        while (cursor < args.size() && args[cursor] != (quoted ? '"' : ' '))
        {
            if (!quoted && args[cursor] == '"')
                return false;
            ++cursor;
        }
        const auto token = args.substr(start, cursor - start);
        if (quoted)
        {
            if (cursor == args.size() || token.empty())
                return false;
            ++cursor;
            if (cursor < args.size() && args[cursor] != ' ')
                return false;
        }
        if (first)
        {
            const auto argvPath = validPath(token);
            if (!argvPath || !samePath(*argvPath, path))
                return false;
            first = false;
        }
    }
    return !first;
}

} // namespace

std::string canonicalNroPath(std::string_view path)
{
    const auto validated = validPath(path);
    return validated ? canonical(*validated) : std::string{};
}

std::optional<Target> parse(std::string_view pathText, std::string_view argvText)
{
    const auto path = validPath(pathText);
    if (!path || argvText.size() > ArgvLimit)
        return std::nullopt;
    const auto args = withoutPadding(argvText);
    if (!validArgv(args, *path))
        return std::nullopt;
    return Target{canonical(*path), std::string(args)};
}

} // namespace pz::forwarder::target
