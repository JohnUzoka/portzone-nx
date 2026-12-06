#include "forwarder/target.hpp"
#include <cassert>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

using pz::forwarder::target::canonicalNroPath;
using pz::forwarder::target::parse;

namespace {

void expectRejected(std::string_view path, std::string_view args = {})
{
    assert(!parse(path, args));
}

void matchingUsesTargetsNotNames()
{
    struct Shortcut {
        std::string_view name;
        std::string_view path;
        std::string_view args;
    };
    const Shortcut shortcuts[] = {
        {"Identical game name", "/switch/first/game.nro", "/switch/first/game.nro --Mode First"},
        {"Identical game name", "sdmc:/switch/second/game.nro", "sdmc:/switch/second/game.nro --Mode Second"},
        {"Different name", "sdmc:/SWITCH/FIRST/GAME.NRO", "sdmc:/SWITCH/FIRST/GAME.NRO --Mode Third"},
        {"Identical game name", "/switch/first/game.nro", "/switch/second/game.nro"}
    };
    const auto wanted = canonicalNroPath("sdmc:/switch/first/game.nro");
    std::vector<std::size_t> matches;
    for (std::size_t i = 0; i < 4; ++i)
    {
        const auto target = parse(shortcuts[i].path, shortcuts[i].args);
        if (target && target->nroPath == wanted)
            matches.push_back(i);
    }
    assert(shortcuts[0].name == shortcuts[1].name);
    assert((matches == std::vector<std::size_t>{0, 2}));
}

void normalizedArgumentsDetectRetargeting()
{
    const std::string path = "sdmc:/switch/My Game/Game.NRO";
    const std::string args = "\"sdmc:/switch/My Game/Game.NRO\" --Profile \"Case Sensitive\" --literal back\\slash  ";
    std::string paddedPath = path + "\r\n";
    paddedPath.append(2, '\0');
    std::string paddedArgs = args + "\r\n";
    paddedArgs.append(3, '\0');
    const auto initial = parse(path, args);
    const auto unchanged = parse(paddedPath, paddedArgs);
    assert(initial && unchanged);
    assert(initial->nroPath == "/switch/my game/game.nro");
    assert(initial->argv == args);
    assert(initial->nroPath == unchanged->nroPath && initial->argv == unchanged->argv);
    const auto changed = parse(path, "\"sdmc:/switch/My Game/Game.NRO\" --Profile \"case sensitive\" --literal back\\slash  ");
    assert(changed && changed->nroPath == initial->nroPath && changed->argv != initial->argv);
    const auto spacingChanged = parse(path, args + " ");
    assert(spacingChanged && spacingChanged->argv != initial->argv);
    const auto pathSpellingChanged = parse(path, "\"/switch/my game/game.nro\" --Profile \"Case Sensitive\"");
    assert(pathSpellingChanged && pathSpellingChanged->nroPath == initial->nroPath);
    assert(pathSpellingChanged->argv != initial->argv);
}

void acceptedSyntax()
{
    assert(canonicalNroPath("sdmc:/SWITCH/Game/GAME.NRO\r\n") == "/switch/game/game.nro");
    assert(canonicalNroPath("/.nro") == "/.nro");
    const std::string unicode = u8"/switch/Élan/遊戲.NRO";
    assert(canonicalNroPath(unicode) == u8"/switch/Élan/遊戲.nro");
    assert(canonicalNroPath(u8"/switch/Élan/game.nro") != canonicalNroPath(u8"/switch/élan/game.nro"));
    const auto fallback = parse("/switch/game.nro", {});
    assert(fallback && fallback->argv.empty());
    assert(parse("/switch/game.nro", "\r\n"));
    assert(parse("/switch/game.nro", std::string(4, '\0')));
    assert(parse("/switch/game.nro", "  sdmc:/SWITCH/GAME.NRO --Case KeepMe "));
    assert(parse("/switch/game.nro", "\"/switch/game.nro\" \"two words\" --literal 'single-quotes'"));
    assert(parse("/switch/My Game/game.nro", "\"/switch/My Game/game.nro\""));
}

void malformedSyntax()
{
    const std::string_view badPaths[] = {
        "", "/", "switch/game.nro", "./switch/game.nro", "sdmc:switch/game.nro",
        "SDMC:/switch/game.nro", "romfs:/switch/game.nro", "usb:/switch/game.nro",
        "sdmc://switch/game.nro", "//switch/game.nro", "/switch//game.nro",
        "/switch/./game.nro", "/switch/../game.nro", "/switch/game.nro/",
        "/switch/game", "/switch/game.nro.bak", "/switch/game.nrox", "/switch/game.nso",
        "/switch/game.nro ", "/switch./game.nro", "/switch /game.nro",
        "/switch\\game.nro", "/switch/game:other.nro", "/switch/game?.nro",
        "/switch/game*.nro", "/switch/game|.nro", "/switch/game<.nro", "/switch/game>.nro",
        "\"/switch/game.nro\"", "/switch/ga\tme.nro", "/switch/ga\rme.nro",
        "/switch/ga\nme.nro", "/switch/ga\x7fme.nro"
    };
    for (const auto path : badPaths)
    {
        assert(canonicalNroPath(path).empty());
        expectRejected(path);
    }
    const std::string_view badArgs[] = {
        " ", "/switch/other.nro", "romfs:/switch/game.nro", "switch/game.nro",
        "/switch/../switch/game.nro", "/switch/./game.nro", "/switch//game.nro",
        "'/switch/game.nro'", "\"/switch/game.nro", "\"/switch/game.nro\"suffix",
        "/switch/ga\"me.nro", "/switch/My Game/game.nro", "\"\" /switch/game.nro",
        "/switch/game.nro \"\"", "/switch/game.nro \"unclosed",
        "/switch/game.nro \"value\\\"tail\"", "/switch/game.nro \\\"shell-escape\\\"",
        "/switch/game.nro --option=\"fragment\"", "/switch/game.nro \"value\"suffix",
        "/switch/game.nro --value\tbad", "/switch/game.nro --value\nbad",
        "/switch/game.nro --value\rbad", "/switch/game.nro --value\x7f"
    };
    for (const auto args : badArgs)
        expectRejected("/switch/game.nro", args);
    std::string nulPath = "/switch/game.nro";
    nulPath.push_back('\0');
    nulPath += "\r\n/other.nro";
    assert(canonicalNroPath(nulPath).empty());
    expectRejected(nulPath);
    std::string nulArgs = "/switch/game.nro";
    nulArgs.push_back('\0');
    nulArgs += "\r\n--changed";
    expectRejected("/switch/game.nro", nulArgs);
    for (const char control : {'\x01', '\x1f', '\x7f'})
    {
        expectRejected(std::string("/switch/game") + control + ".nro");
        expectRejected("/switch/game.nro", std::string("/switch/game.nro --value") + control);
    }
}

void boundedFields()
{
    const std::string longestPath = "/" + std::string(762, 'a') + ".nro";
    assert(longestPath.size() == 767);
    assert(parse(longestPath, longestPath));
    expectRejected("/" + std::string(763, 'a') + ".nro");
    std::string paddedOverflow = longestPath;
    paddedOverflow.push_back('\0');
    expectRejected(paddedOverflow);
    const std::string path = "/switch/game.nro";
    const std::string longestArgs = path + " " + std::string(2048 - path.size() - 1, 'a');
    assert(longestArgs.size() == 2048 && parse(path, longestArgs));
    expectRejected(path, longestArgs + "a");
    expectRejected(path, std::string(2049, '\0'));
    expectRejected(std::string(768, '\0'));
}

} // namespace

int main()
{
    matchingUsesTargetsNotNames();
    normalizedArgumentsDetectRetargeting();
    acceptedSyntax();
    malformedSyntax();
    boundedFields();
    std::cout << "PASS: verified SD targets, name-independent matching, exact arguments, strict loader syntax, malformed fields and limits.\n";
}
