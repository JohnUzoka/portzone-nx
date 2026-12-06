#include "achievements.hpp"
#include "catalog.hpp"
#include "config.hpp"
#include "installer.hpp"
#include <cassert>
#include <fstream>
#include <iostream>

using namespace pz;

int main(int argc, char** argv)
{
    assert(argc == 2);
    config().sdRoot = argv[1];
    const auto folder = config().sdRoot / "switch/test/achievements";
    fs::create_directories(folder);
    auto put = [&](const std::string& file, const std::string& text) {
        std::ofstream out(folder / file);
        out << text;
        assert(out.good());
    };
    Port port;
    port.manifest = Manifest{};
    port.manifest->binary = "sdmc:/switch/test/test.nro";
    const std::string valid = "title_id = \"12345678\"\n[[achievements]]\nid = 0\ngamerscore = 10\n";
    std::string names = valid;
    const std::pair<const char*, const char*> languages[] = {
        {"en-US", "english"}, {"de", "german"}, {"fr", "french"}, {"es", "spanish"},
        {"it", "italian"}, {"ja", "japanese"}, {"pt-BR", "portuguese"},
        {"zh-Hans", "schinese"}, {"zh-Hant", "tchinese"}, {"ru", "russian"},
        {"pl", "polish"}, {"ko", "korean"}
    };
    for (const auto& language : languages)
        for (const auto* field : {"label_", "description_", "locked_"})
            names += std::string(field) + language.second + " = \"" + field + language.second + "\"\n";
    names += "[[achievements]]\nid = 4294967295\ngamerscore = 20\nlabel_english = \"maximum\"\n";
    for (const auto* id : {"-1", "4294967296", "\"0\"", "0.0"})
        names += std::string("[[achievements]]\nid = ") + id + "\ngamerscore = 999\n";
    names += "[[achievements]]\ngamerscore = 999\n";
    const std::string table = "[unlocked.0]\nfiletime = 133485408000000000\n"
        "[unlocked.4294967295]\nfiletime = 133485408000000000\n"
        "[unlocked.\"-1\"]\n[unlocked.\"4294967296\"]\n"
        "[unlocked.\"18446744073709551616\"]\n[unlocked.\"0junk\"]\n"
        "[unlocked.\"\"]\n[unlocked.\"+1\"]\n";
    const std::string array = "unlocked = [0, 4294967295, -1, 4294967296, \"0\", 0.0]\n";
    put("names.toml", names);
    for (const auto& unlocks : {table, array})
    {
        put("12345678.toml", unlocks);
        for (const auto& language : languages)
        {
            auto got = findAchievements(port, std::nullopt, language.first);
            assert(got && got->named && got->list.size() == 2 && got->unlocked == 2);
            assert(got->list[0].id == 0 && got->list[1].id == 4294967295U);
            assert(got->gamerscore == 30 && got->totalGamerscore == 30);
            assert(got->list[0].label == std::string("label_") + language.second);
            assert(got->list[0].description == std::string("description_") + language.second);
        }
    }
    put("12345678.toml", "unlocked = []\n");
    auto locked = findAchievements(port, std::nullopt, "ja");
    assert(locked && locked->unlocked == 0 && locked->list[0].description == "locked_japanese");
    put("names.toml", valid + "label_english = \"English fallback\"\n");
    assert(findAchievements(port, std::nullopt, "ja")->list[0].label == "English fallback");
    put("names.toml", valid + "label_polish = \"Any-language fallback\"\n");
    assert(findAchievements(port, std::nullopt, "ja")->list[0].label == "Any-language fallback");
    fs::remove(folder / "names.toml");
    for (const auto& unlocks : {table, array})
    {
        put("12345678.toml", unlocks);
        auto got = findAchievements(port, std::nullopt, "en-US");
        assert(got && !got->named && got->unlocked == 2 && got->list[0].id == 0);
    }
    std::cout << "PASS: ID 0 + uint32 maximum, malformed IDs rejected, both unlock formats, 12 locale mappings, locked text and both fallbacks.\n";
}
