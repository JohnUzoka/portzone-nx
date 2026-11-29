#include "installer.hpp"

#include <algorithm>
#include <chrono>
#include <deque>
#include <future>
#include <fstream>
#include <map>
#include <set>
#include <sstream>

#include <borealis/core/i18n.hpp>
#include <borealis/core/thread.hpp>
#ifdef __SWITCH__
#include <switch.h>
#endif
#include <json.hpp>
#include <miniz.h>
#include <picosha2.h>

#include "config.hpp"
#include "files.hpp"
#include "http.hpp"
#include "threads.hpp"

namespace pz
{

using nlohmann::json;
using namespace brls::literals;

namespace
{

    std::mutex jobsMutex;
    std::map<std::string, std::shared_ptr<Job>> jobs;

    fs::path recordPath(const std::string& id) { return dataDir() / "installed" / (id + ".json"); }

    // A download's speed over the last few seconds, for its progress line: "  ·  4.2 MB/s".
    class DownloadSpeed
    {
      public:
        // `done` bytes so far; "" until the first bytes have arrived and there is half a second to measure.
        std::string text(uint64_t done)
        {
            const auto now = std::chrono::steady_clock::now();
            if (samples.empty() || now - samples.back().first > std::chrono::milliseconds(250))
                samples.emplace_back(now, done);
            while (samples.size() > 1 && now - samples.front().first > std::chrono::seconds(3))
                samples.pop_front();
            const double seconds = std::chrono::duration<double>(now - samples.front().first).count();
            if (done == 0 || seconds < 0.5 || done < samples.front().second)
                return "";
            return "  ·  " + formatSize(uint64_t(double(done - samples.front().second) / seconds)) + "/s";
        }

      private:
        std::deque<std::pair<std::chrono::steady_clock::time_point, uint64_t>> samples;
    };

    bool startsWithNoCase(const std::string& text, const std::string& prefix)
    {
        return text.size() >= prefix.size() && lower(text.substr(0, prefix.size())) == lower(prefix);
    }

    // A zip entry or record path that stays inside its folder.
    bool safeRelative(const std::string& path)
    {
        if (path.empty() || path.front() == '/' || path.find('\\') != std::string::npos || path.find(':') != std::string::npos)
            return false;
        std::istringstream parts(path);
        std::string part;
        while (std::getline(parts, part, '/'))
            if (part == "..")
                return false;
        return true;
    }

    std::string sha256Of(const fs::path& path, Job& job)
    {
        std::ifstream file(path, std::ios::binary);
        const uint64_t total = fs::file_size(path);
        uint64_t done        = 0;
        picosha2::hash256_one_by_one hasher;
        std::vector<char> buffer(1 << 20);
        while (file)
        {
            file.read(buffer.data(), std::streamsize(buffer.size()));
            hasher.process(buffer.begin(), buffer.begin() + file.gcount());
            done += uint64_t(file.gcount());
            job.fraction = 0.8f + 0.05f * float(done) / float(std::max<uint64_t>(total, 1));
        }
        hasher.finish();
        return picosha2::get_hash_hex_string(hasher);
    }

    void saveRecord(const InstallRecord& record)
    {
        json out = { { "id", record.id }, { "tag", record.tag }, { "asset", record.asset }, { "target", record.target },
            { "files", record.files } };
        std::error_code ec;
        fs::create_directories(recordPath(record.id).parent_path(), ec);
        std::ofstream(recordPath(record.id)) << out.dump(2) << "\n";
    }

    // Whether a file is the player's save: an existing one is never replaced by a release zip's, nor deleted.
    bool isSave(const std::string& relative)
    {
        size_t start = 0;
        while (start < relative.size())
        {
            size_t end = relative.find('/', start);
            if (end == std::string::npos)
                break; // the file's own name doesn't count
            const std::string part = lower(relative.substr(start, end - start));
            if (part == "save" || part == "saves" || part == "savedata")
                return true;
            start = end + 1;
        }
        return false;
    }

    // Removes `relative` (under the SD root), then its parent folders while they are empty.
    // Never the SD root, the top switch/ folder or a file in a save folder: reinstalling or removing a port keeps the
    // player's saves, even ones its release zip shipped.
    void removeWithEmptyParents(const std::string& relative)
    {
        if (isSave(relative))
            return;
        std::error_code ec;
        fs::remove(config().sdRoot / relative, ec);
        fs::path parent = fs::path(relative).parent_path();
        while (!parent.empty() && lower(parent.string()) != "switch")
        {
            const fs::path real = config().sdRoot / parent;
            if (!fs::is_directory(real, ec) || !fs::is_empty(real, ec) || !fs::remove(real, ec))
                break;
            parent = parent.parent_path();
        }
    }

    // Extracts `step`'s zip. Normally everything under `from` goes into `dest`, keeping the zip's folders. A manual
    // install (guessLayout) does what Sphaira does instead: a switch/ folder goes to the SD root (loose files are
    // left out); otherwise everything goes to `dest`, without a single shared top folder. Into the SD card's root,
    // loose files (a README, a licence, an .nsp) are always left out, and an existing file in a save folder is kept.
    std::string extract(const fs::path& zipPath, const PlanStep& step, Job& job, float start, float end,
        std::vector<std::string>& files)
    {
        mz_zip_archive zip {};
        if (!mz_zip_reader_init_file(&zip, zipPath.string().c_str(), 0))
            return brls::getStr("portzone/jobs/not_zip", step.asset.name);

        const mz_uint count = mz_zip_reader_get_num_files(&zip);
        std::vector<std::string> names;
        uint64_t totalSize = 0;
        for (mz_uint i = 0; i < count; i++)
        {
            mz_zip_archive_file_stat stat;
            mz_zip_reader_file_stat(&zip, i, &stat);
            // Some zips are made on Windows with \ between folders.
            std::string name = stat.m_filename;
            std::replace(name.begin(), name.end(), '\\', '/');
            names.push_back(std::move(name));
            totalSize += stat.m_uncomp_size;
        }

        std::string strip = step.from;
        // "*/..." : the zip's one top folder, whatever its name (it often carries the version).
        if (strip.rfind("*/", 0) == 0)
        {
            std::string top;
            for (const auto& name : names)
            {
                const auto slash = name.find('/');
                const std::string first = slash == std::string::npos ? std::string() : name.substr(0, slash);
                if (first.empty() || (!top.empty() && first != top))
                {
                    top.clear();
                    break;
                }
                top = first;
            }
            if (top.empty())
            {
                mz_zip_reader_end(&zip);
                return brls::getStr("portzone/jobs/no_folder", step.asset.name, step.from);
            }
            strip = top + strip.substr(1);
        }
        bool sdRoot       = false;
        if (step.guessLayout)
        {
            std::string root;
            bool shared = !names.empty();
            for (const auto& name : names)
            {
                const auto slash = name.find('/');
                if (slash == std::string::npos || slash == 0 || (!root.empty() && name.substr(0, slash) != root))
                {
                    shared = false;
                    break;
                }
                root = name.substr(0, slash);
            }
            if (shared && lower(root) != "switch")
                strip = root + "/";
            for (const auto& name : names)
                sdRoot |= startsWithNoCase(name, strip) && startsWithNoCase(name.substr(strip.size()), "switch/");
        }

        const std::string destShown = sdRoot ? "" : sdShown(step.dest);
        uint64_t done               = 0;
        size_t extracted            = 0;
        std::string error;
        for (mz_uint i = 0; i < count && error.empty(); i++)
        {
            mz_zip_archive_file_stat stat;
            mz_zip_reader_file_stat(&zip, i, &stat);
            const std::string& name = names[i];
            done += stat.m_uncomp_size;
            if (stat.m_is_directory || name.empty() || name.back() == '/' || !startsWithNoCase(name, strip))
                continue;
            const std::string rest = name.substr(strip.size());
            if (rest.empty() || !safeRelative(rest) || (sdRoot && !startsWithNoCase(rest, "switch/")))
                continue;
            if (destShown.empty() && rest.find('/') == std::string::npos)
                continue; // a loose file for the SD card's root

            const std::string relative = destShown.empty() ? rest : destShown + "/" + rest;
            const fs::path out         = config().sdRoot / relative;
            std::error_code ec;
            if (isSave(relative) && fs::exists(out, ec))
                continue;
            fs::create_directories(out.parent_path(), ec);
            job.setStage(brls::getStr("portzone/jobs/extracting", rest));
            if (!mz_zip_reader_extract_to_file(&zip, i, out.string().c_str(), 0))
                error = brls::getStr("portzone/jobs/could_not_extract", rest);
            else
            {
                files.push_back(relative);
                extracted++;
            }
            job.fraction = start + (end - start) * float(done) / float(std::max<uint64_t>(totalSize, 1));
        }
        mz_zip_reader_end(&zip);
        if (error.empty() && extracted == 0)
            error = step.from.empty() ? brls::getStr("portzone/jobs/nothing_to_install", step.asset.name) :
                                        brls::getStr("portzone/jobs/no_folder", step.asset.name, step.from);
        return error;
    }

    // Puts the downloaded file in place (a rename: it is on the same SD card).
    std::string copyFile(const fs::path& download, const PlanStep& step, std::vector<std::string>& files)
    {
        const std::string folder   = sdShown(step.dest);
        const std::string fileName = step.name.empty() ? step.asset.name : step.name;
        const std::string relative = folder.empty() ? fileName : folder + "/" + fileName;
        if (const std::string error = moveFile(download, config().sdRoot / relative); !error.empty())
            return brls::getStr("portzone/jobs/could_not_write", relative, error);
        files.push_back(relative);
        return "";
    }

    void runInstall(const InstallPlan& plan, Job& job)
    {
        std::error_code ec;
        const fs::path tmp = dataDir() / "tmp";
        fs::create_directories(tmp, ec);
        std::vector<fs::path> downloads;
        auto cleanUp = [&downloads] {
            std::error_code ignored;
            for (const auto& path : downloads)
                fs::remove(path, ignored);
        };

        // Every file first, so a failed or cancelled download leaves the SD card as it was.
        uint64_t total = 0, before = 0;
        for (const auto& step : plan.steps)
            total += step.asset.size;
        for (size_t i = 0; i < plan.steps.size(); i++)
        {
            const auto& asset = plan.steps[i].asset;
            downloads.push_back(tmp / (plan.id + "." + std::to_string(i) + ".download"));
            DownloadSpeed speed;
            const auto response = http::download(asset.url, downloads.back(), [&](uint64_t done, uint64_t) {
                job.fraction = 0.8f * float(before + done) / float(std::max<uint64_t>(total, 1));
                job.setStage(brls::getStr("portzone/jobs/downloading", asset.name, formatSize(done), formatSize(asset.size)) +
                    speed.text(done));
                return !job.cancel.load();
            });
            if (!response.ok())
            {
                cleanUp();
                job.fail(response.error == "cancelled" ? "portzone/jobs/cancelled"_i18n :
                    brls::getStr("portzone/jobs/download_failed", asset.name,
                        response.error.empty() ? "HTTP " + std::to_string(response.status) : response.error));
                return;
            }
            before += asset.size;
            if (!asset.sha256.empty())
            {
                job.setStage(brls::getStr("portzone/jobs/checking", asset.name));
                if (sha256Of(downloads.back(), job) != lower(asset.sha256))
                {
                    cleanUp();
                    job.fail(brls::getStr("portzone/jobs/checksum", asset.name));
                    return;
                }
            }
        }

        std::vector<std::string> files;
        for (size_t i = 0; i < plan.steps.size(); i++)
        {
            const PlanStep& step = plan.steps[i];
            const float start    = 0.85f + 0.15f * float(i) / float(plan.steps.size());
            const float end      = 0.85f + 0.15f * float(i + 1) / float(plan.steps.size());
            job.setStage(brls::getStr(step.unzip ? "portzone/jobs/extracting" : "portzone/jobs/copying", step.asset.name));
            const std::string error = step.unzip ? extract(downloads[i], step, job, start, end, files) :
                                                   copyFile(downloads[i], step, files);
            if (!error.empty())
            {
                cleanUp();
                // What earlier steps wrote stays on the card: record it, so Remove can take it away.
                if (!files.empty())
                    saveRecord({ plan.id, plan.tag + " (incomplete)", plan.steps.front().asset.name, plan.steps.front().dest, files });
                job.fail(error);
                return;
            }
            job.fraction = end;
        }
        cleanUp();

        // One entry per file, though a later step may have overwritten an earlier one's.
        std::set<std::string> seen;
        std::vector<std::string> unique;
        for (const auto& file : files)
            if (seen.insert(lower(file)).second)
                unique.push_back(file);

        // Files the previous version had and this one does not.
        if (const auto previous = loadRecord(plan.id))
            for (const auto& old : previous->files)
                if (!seen.count(lower(old)) && safeRelative(old))
                    removeWithEmptyParents(old);

        saveRecord({ plan.id, plan.tag, plan.steps.front().asset.name, plan.steps.front().dest, unique });
        job.fraction = 1;
        job.setStage(brls::getStr("portzone/jobs/installed", plan.tag));
    }

    void runRemove(const std::string& id, Job& job)
    {
        const auto record = loadRecord(id);
        if (!record)
        {
            job.fail("portzone/jobs/no_record"_i18n);
            return;
        }
        job.setStage("portzone/jobs/removing"_i18n);
        for (size_t i = 0; i < record->files.size(); i++)
        {
            if (safeRelative(record->files[i]))
                removeWithEmptyParents(record->files[i]);
            job.fraction = float(i + 1) / float(record->files.size());
        }
        std::error_code ec;
        fs::remove(recordPath(id), ec);
        job.setStage("portzone/jobs/removed"_i18n);
    }

    // Puts the downloaded .nro where the running one is. PortZone's built-in files (fonts, translations, images) are
    // read from inside its own .nro, which stays open while they are mounted, and the console won't rename an open
    // file: they are unmounted for the swap, then mounted again from the new file. "" when done, else why not.
    std::string swapSelf(const fs::path& self, const fs::path& fresh, const fs::path& old)
    {
#ifdef __SWITCH__
        romfsExit();
#endif
        std::string error;
        std::error_code ec;
        // FAT cannot rename over a file: move the old one aside, put the new one in, then drop the old one.
        fs::remove(old, ec);
        fs::rename(self, old, ec);
        if (ec)
            error = brls::getStr("portzone/jobs/move_aside", ec.message());
        else
        {
            fs::rename(fresh, self, ec);
            if (ec)
            {
                error = brls::getStr("portzone/jobs/put_in_place", ec.message());
                std::error_code ignored;
                fs::rename(old, self, ignored);
            }
            else
                fs::remove(old, ec);
        }
#ifdef __SWITCH__
        romfsInit();
#endif
        if (!error.empty())
        {
            std::error_code ignored;
            fs::remove(fresh, ignored);
        }
        return error;
    }

    void runSelfUpdate(const github::Asset& asset, const std::string& tag, Job& job)
    {
        const fs::path self = config().selfPath;
        if (self.empty())
        {
            job.fail("portzone/jobs/self_unknown"_i18n);
            return;
        }
        // Next to the old .nro, so the swap is a rename on the same card.
        const fs::path fresh = self.string() + ".download";
        const fs::path old   = self.string() + ".old";
        std::error_code ec;

        DownloadSpeed speed;
        const auto response = http::download(asset.url, fresh, [&](uint64_t done, uint64_t total) {
            job.fraction = 0.9f * float(done) / float(std::max<uint64_t>(total, 1));
            job.setStage(brls::getStr("portzone/jobs/downloading_portzone", tag, formatSize(done), formatSize(total)) +
                speed.text(done));
            return !job.cancel.load();
        });
        if (!response.ok())
        {
            fs::remove(fresh, ec);
            job.fail(response.error == "cancelled" ? "portzone/jobs/cancelled"_i18n :
                brls::getStr("portzone/jobs/self_download_failed",
                    response.error.empty() ? "HTTP " + std::to_string(response.status) : response.error));
            return;
        }
        if (!asset.sha256.empty() && sha256Of(fresh, job) != lower(asset.sha256))
        {
            fs::remove(fresh, ec);
            job.fail("portzone/jobs/self_checksum"_i18n);
            return;
        }

        // The swap runs on the UI thread, which is the only reader of PortZone's built-in files once it has started.
        std::promise<std::string> swapped;
        auto result = swapped.get_future();
        brls::sync([&] { swapped.set_value(swapSelf(self, fresh, old)); });
        if (const std::string error = result.get(); !error.empty())
        {
            job.fail(error);
            return;
        }
        job.fraction = 1;
        job.setStage(brls::getStr("portzone/jobs/updated_to", tag));
    }

} // namespace

std::shared_ptr<Job> startJob(const std::string& id, std::function<void(Job&)> work)
{
    std::lock_guard<std::mutex> lock(jobsMutex);
    const auto running = jobs.find(id);
    if (running != jobs.end() && !running->second->finished)
        return nullptr;
    auto job = std::make_shared<Job>();
    jobs[id] = job;
    runInBackground([job, work = std::move(work)] {
        // Anything thrown (a full card, a file system error) fails the job: uncaught, it would end PortZone.
        try
        {
            work(*job);
        }
        catch (const std::exception& e)
        {
            job->fail(e.what());
        }
        job->finished = true;
    });
    return job;
}

std::string Job::stage() const
{
    std::lock_guard<std::mutex> lock(mutex);
    return stageText;
}

std::string Job::error() const
{
    std::lock_guard<std::mutex> lock(mutex);
    return errorText;
}

void Job::setStage(std::string text)
{
    std::lock_guard<std::mutex> lock(mutex);
    stageText = std::move(text);
}

void Job::fail(std::string text)
{
    std::lock_guard<std::mutex> lock(mutex);
    errorText = std::move(text);
}

std::optional<InstallRecord> loadRecord(const std::string& id)
{
    std::ifstream file(recordPath(id));
    if (!file)
        return std::nullopt;
    try
    {
        const json in = json::parse(file);
        InstallRecord record;
        record.id     = in.value("id", id);
        record.tag    = in.value("tag", "");
        record.asset  = in.value("asset", "");
        record.target = in.value("target", "");
        record.files  = in.value("files", std::vector<std::string>());
        return record;
    }
    catch (const std::exception&)
    {
        return std::nullopt;
    }
}

std::shared_ptr<Job> startInstall(InstallPlan plan)
{
    const std::string id = plan.id;
    return startJob(id, [plan = std::move(plan)](Job& job) { runInstall(plan, job); });
}

std::shared_ptr<Job> startRemove(const std::string& id)
{
    return startJob(id, [id](Job& job) { runRemove(id, job); });
}

std::shared_ptr<Job> startSelfUpdate(github::Asset asset, std::string tag)
{
    // "@" cannot start a port id, so this never meets a port's job.
    return startJob("@portzone", [asset = std::move(asset), tag = std::move(tag)](Job& job) { runSelfUpdate(asset, tag, job); });
}

std::shared_ptr<Job> jobFor(const std::string& id)
{
    std::lock_guard<std::mutex> lock(jobsMutex);
    const auto found = jobs.find(id);
    return found == jobs.end() ? nullptr : found->second;
}

} // namespace pz
