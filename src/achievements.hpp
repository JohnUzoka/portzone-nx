#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "catalog.hpp"
#include "installer.hpp"

namespace pz
{

// One Xbox 360 achievement of a rexglue port.
struct Achievement
{
    uint32_t id         = 0;        // zero is a valid Xbox achievement ID
    uint32_t gamerscore = 0;
    std::string label, description; // the description to show: the locked text while it is locked
    int64_t unlockedAt = -1;        // Unix time; -1 while locked, 0 when unlocked at an unknown time
};

// What a rexglue port saved about achievements: in <its folder>/<subfolder>/achievements/, <TitleID>.toml holds the
// unlocks (the runtime writes it) and names.toml every achievement's name, gamerscore and texts (only some ports
// write it, each time they start).
struct Achievements
{
    std::string folder;             // where they were found, as players see the SD card
    bool named = false;             // names.toml was there: `list` holds every achievement, else only the unlocked
    std::vector<Achievement> list;  // unlocked first (newest first), then locked by id
    size_t unlocked     = 0;
    uint32_t gamerscore = 0, totalGamerscore = 0;
};

// Looks in `port`'s folders (where its .nro is, its game folder, where PortZone installed its .nro) for an
// achievements folder, in the folder itself or one folder below it (rexglue's "User" or "<app name>"). Texts are in
// `language` (a borealis locale: "de", "ja", "zh-Hans", ...) when available, else English, else any saved language.
// Nothing when the port saved none.
// Reads the SD card: any thread.
std::optional<Achievements> findAchievements(const Port& port, const std::optional<InstallRecord>& record,
    const std::string& language);

} // namespace pz
