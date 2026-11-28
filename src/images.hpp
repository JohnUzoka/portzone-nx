#pragma once

#include <memory>
#include <string>
#include <vector>

namespace pz::images
{

// An image decoded to RGBA, 4 bytes a pixel, rows top to bottom.
struct Pixels
{
    int width  = 0;
    int height = 0;
    std::vector<unsigned char> rgba;
};
using Picture = std::shared_ptr<const Pixels>;

// The PNG or JPEG at `url` (from the SD card cache, fresh for a week, else the network; at most `maxBytes`),
// decoded and scaled down to at most `px` pixels on its longer side. The ones made last are kept in memory (a few
// MB), so a list scrolled back shows them at once. Blocking; call off the UI thread. nullptr when it cannot be had.
Picture get(const std::string& url, size_t maxBytes, int px);

} // namespace pz::images
