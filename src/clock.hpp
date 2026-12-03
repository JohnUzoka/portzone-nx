#pragma once

#include <ctime>
#include <string>

namespace pz
{

// Whether the console's clock is clearly wrong: more than a day before this build of PortZone was made. A clock reset
// to January (a reboot with Nintendo's servers blocked, so nothing sets it again) makes every website's certificate
// "not yet valid": secure downloads (the store, icons, updates) all fail.
bool clockBehind();

// The console's date as it stands, "2026-01-01".
std::string consoleDate();

} // namespace pz
