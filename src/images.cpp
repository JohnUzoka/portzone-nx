#include "images.hpp"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <list>
#include <map>
#include <mutex>

#include <borealis/extern/nanovg/stb_image.h> // built into borealis' nanovg

#include "config.hpp"
#include "http.hpp"

namespace pz::images
{

namespace
{

    // Two downloads at a time: a homebrew started from the Album gets two network sessions.
    std::mutex gateMutex;
    std::condition_variable gateFree;
    int downloading = 0;

    struct Gate
    {
        Gate()
        {
            std::unique_lock<std::mutex> lock(gateMutex);
            gateFree.wait(lock, [] { return downloading < 2; });
            downloading++;
        }
        ~Gate()
        {
            std::lock_guard<std::mutex> lock(gateMutex);
            downloading--;
            gateFree.notify_one();
        }
    };

    bool isImage(const std::vector<unsigned char>& data)
    {
        static const unsigned char png[]  = { 0x89, 'P', 'N', 'G' };
        static const unsigned char jpeg[] = { 0xFF, 0xD8, 0xFF };
        return (data.size() > 4 && std::equal(png, png + 4, data.begin())) ||
            (data.size() > 3 && std::equal(jpeg, jpeg + 3, data.begin()));
    }

    fs::path cachePath(const std::string& url)
    {
        uint64_t hash = 1469598103934665603ull; // FNV-1a
        for (unsigned char c : url)
            hash = (hash ^ c) * 1099511628211ull;
        char name[32];
        std::snprintf(name, sizeof(name), "%016llx.img", static_cast<unsigned long long>(hash));
        return dataDir() / "cache" / "images" / name;
    }

    std::vector<unsigned char> readFile(const fs::path& path)
    {
        std::ifstream file(path, std::ios::binary);
        return std::vector<unsigned char>(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    }

    // The file's bytes: the SD card cache when fresh, else the network (saved to the cache), else a stale cache.
    std::vector<unsigned char> fetch(const std::string& url, size_t maxBytes)
    {
        const fs::path cached = cachePath(url);
        std::error_code ec;
        const bool haveCache = fs::exists(cached, ec);
        const bool fresh =
            haveCache && fs::file_time_type::clock::now() - fs::last_write_time(cached, ec) < std::chrono::hours(24 * 7);

        std::vector<unsigned char> data;
        if (fresh)
            data = readFile(cached);
        if (!isImage(data))
        {
            http::Response response;
            {
                Gate gate;
                response = http::get(url);
            }
            if (response.ok() && response.body.size() <= maxBytes)
            {
                data.assign(response.body.begin(), response.body.end());
                if (isImage(data))
                {
                    fs::create_directories(cached.parent_path(), ec);
                    std::ofstream(cached, std::ios::binary).write(response.body.data(), std::streamsize(response.body.size()));
                }
            }
            else if (haveCache)
                data = readFile(cached); // offline: a stale copy beats none
        }
        if (!isImage(data) || data.size() > maxBytes)
            data.clear();
        return data;
    }

    // Each output pixel averages the source pixels it covers.
    Pixels shrink(const unsigned char* rgba, int width, int height, int px)
    {
        const float scale = std::min(1.0f, float(px) / float(std::max(width, height)));
        Pixels out;
        out.width  = std::max(1, int(float(width) * scale + 0.5f));
        out.height = std::max(1, int(float(height) * scale + 0.5f));
        out.rgba.resize(size_t(out.width) * size_t(out.height) * 4);
        if (scale == 1.0f)
        {
            std::copy(rgba, rgba + out.rgba.size(), out.rgba.begin());
            return out;
        }
        for (int y = 0; y < out.height; y++)
        {
            const int y0 = y * height / out.height, y1 = std::max(y0 + 1, (y + 1) * height / out.height);
            for (int x = 0; x < out.width; x++)
            {
                const int x0 = x * width / out.width, x1 = std::max(x0 + 1, (x + 1) * width / out.width);
                unsigned sum[4] = {};
                for (int sy = y0; sy < y1; sy++)
                    for (const unsigned char* p = rgba + (size_t(sy) * width + x0) * 4; p < rgba + (size_t(sy) * width + x1) * 4; p += 4)
                        for (int c = 0; c < 4; c++)
                            sum[c] += p[c];
                const unsigned count = unsigned((y1 - y0) * (x1 - x0));
                unsigned char* q = &out.rgba[(size_t(y) * out.width + x) * 4];
                for (int c = 0; c < 4; c++)
                    q[c] = (unsigned char)(sum[c] / count);
            }
        }
        return out;
    }

    // The pictures made last, up to MEMORY_BYTES, most recent first.
    constexpr size_t MEMORY_BYTES = 24 << 20;
    std::mutex memoryMutex;
    std::list<std::pair<std::string, Picture>> recent;
    std::map<std::string, std::list<std::pair<std::string, Picture>>::iterator> byKey;
    size_t memoryBytes = 0;
    // One maker per key at a time, so two views of one image (an owner's avatar) don't both fetch it.
    std::map<std::string, std::weak_ptr<std::mutex>> making;

    Picture remembered(const std::string& key)
    {
        std::lock_guard<std::mutex> lock(memoryMutex);
        const auto hit = byKey.find(key);
        if (hit == byKey.end())
            return nullptr;
        recent.splice(recent.begin(), recent, hit->second);
        return hit->second->second;
    }

    void remember(const std::string& key, Picture picture)
    {
        std::lock_guard<std::mutex> lock(memoryMutex);
        if (byKey.count(key))
            return;
        memoryBytes += picture->rgba.size();
        recent.emplace_front(key, std::move(picture));
        byKey[key] = recent.begin();
        while (memoryBytes > MEMORY_BYTES && recent.size() > 1)
        {
            memoryBytes -= recent.back().second->rgba.size();
            byKey.erase(recent.back().first);
            recent.pop_back();
        }
    }

} // namespace

Picture get(const std::string& url, size_t maxBytes, int px)
{
    if (url.empty())
        return nullptr;
    const std::string key = std::to_string(px) + " " + url;
    if (Picture picture = remembered(key))
        return picture;

    std::shared_ptr<std::mutex> turn;
    {
        std::lock_guard<std::mutex> lock(memoryMutex);
        turn = making[key].lock();
        if (!turn)
            making[key] = turn = std::make_shared<std::mutex>();
    }
    Picture picture;
    {
        std::lock_guard<std::mutex> mine(*turn);
        picture = remembered(key); // made while this one waited
        if (!picture)
        {
            const std::vector<unsigned char> data = fetch(url, maxBytes);
            int width = 0, height = 0, channels = 0;
            if (unsigned char* rgba = data.empty() ? nullptr :
                    stbi_load_from_memory(data.data(), int(data.size()), &width, &height, &channels, 4))
            {
                picture = std::make_shared<const Pixels>(shrink(rgba, width, height, px));
                stbi_image_free(rgba);
                remember(key, picture);
            } // else not remembered: the next view tries again
        }
    }
    std::lock_guard<std::mutex> lock(memoryMutex);
    if (const auto it = making.find(key); it != making.end() && it->second.lock() == turn)
        making.erase(it);
    return picture;
}

} // namespace pz::images
