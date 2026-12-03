#include "clock.hpp"

#include <cstdio>
#include <cstring>

namespace pz
{

namespace
{

    // Days since 1970-01-01 for a date in the Gregorian calendar (Howard Hinnant's days_from_civil).
    long long daysFromCivil(long long y, unsigned m, unsigned d)
    {
        y -= m <= 2;
        const long long era = (y >= 0 ? y : y - 399) / 400;
        const unsigned yoe  = unsigned(y - era * 400);
        const unsigned doy  = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
        const unsigned doe  = yoe * 365 + yoe / 4 - yoe / 100 + doy;
        return era * 146097 + (long long)doe - 719468;
    }

    // When this file was compiled, from __DATE__ ("Dec  3 2026"), as Unix time at midnight UTC; 0 if unreadable.
    std::time_t buildTime()
    {
        static const char* months = "JanFebMarAprMayJunJulAugSepOctNovDec";
        const char* date          = __DATE__;
        char month[4] = {};
        int day = 0, year = 0;
        if (std::sscanf(date, "%3s %d %d", month, &day, &year) != 3)
            return 0;
        const char* found = std::strstr(months, month);
        if (!found)
            return 0;
        return std::time_t(daysFromCivil(year, unsigned((found - months) / 3 + 1), unsigned(day)) * 86400);
    }

} // namespace

bool clockBehind()
{
    const std::time_t built = buildTime();
    return built != 0 && std::time(nullptr) < built - 86400;
}

std::string consoleDate()
{
    const std::time_t now = std::time(nullptr);
    char text[16]         = {};
    if (const std::tm* local = std::localtime(&now))
        std::strftime(text, sizeof text, "%Y-%m-%d", local);
    return text;
}

} // namespace pz
