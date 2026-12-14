#include "ui/port_page.hpp"

#include <algorithm>
#include <ctime>
#include <memory>

#include "catalog.hpp"
#include "config.hpp"
#include "forwarder.hpp"
#include "languages.hpp"
#include "launch.hpp"
#include "markdown.hpp"
#include "port_updates.hpp"
#include "settings.hpp"
#include "state.hpp"
#include "ui/forwarder_page.hpp"
#include "ui/sdsearch_page.hpp"
#include "ui/transfer_page.hpp"

using namespace brls::literals;

namespace pz::ui
{

namespace
{

    constexpr float INDENT = 28;

    struct ShortcutLookup
    {
        bool owned = false;
        std::vector<forwarder::ExternalShortcut> external;
    };

    std::string join(const std::vector<std::string>& parts, const std::string& separator)
    {
        std::string out;
        for (const auto& part : parts)
            out += (out.empty() ? "" : separator) + part;
        return out;
    }

    std::string fileText(const FileSpec& file)
    {
        return file.match.empty() ? file.path : file.path + file.match;
    }

    std::string filesText(const Option& option)
    {
        std::vector<std::string> names;
        for (const auto& file : option.files)
            names.push_back(fileText(file));
        return join(names, ", ");
    }

    // A row of the layout tree: name, note, state.
    brls::Box* treeRow(const std::string& name, int depth, const std::string& note, const std::string& state, NVGcolor stateColor)
    {
        auto* row = new brls::Box(brls::Axis::ROW);
        row->setFocusable(true);
        row->setHideHighlightBackground(true);
        row->setAlignItems(brls::AlignItems::CENTER);
        row->setPadding(3, 8, 3, 8 + depth * INDENT);
        auto* nameLabel = label(name, 19);
        nameLabel->setWidth(std::max(180.0f, 360.0f - depth * INDENT));
        nameLabel->setSingleLine(true);
        row->addView(nameLabel);
        auto* noteLabel = label(note, 17, mutedColor());
        noteLabel->setGrow(1);
        noteLabel->setShrink(1);
        noteLabel->setMarginLeft(12);
        row->addView(noteLabel);
        auto* stateLabel = label(state, 17, stateColor);
        stateLabel->setWidth(220);
        stateLabel->setHorizontalAlign(brls::HorizontalAlign::RIGHT);
        row->addView(stateLabel);
        return row;
    }

    struct TreeNode
    {
        std::string name;
        bool folder = false;
        std::vector<std::unique_ptr<TreeNode>> children;
        bool hasEntry = false;
        std::string note, state;
        NVGcolor color {};
    };

    void insert(TreeNode& root, const std::string& path, const std::string& note, const std::string& state, NVGcolor color)
    {
        TreeNode* node = &root;
        size_t start   = 0;
        while (start < path.size())
        {
            size_t slash      = path.find('/', start);
            const bool last   = slash == std::string::npos || slash + 1 == path.size();
            const bool folder = slash != std::string::npos;
            if (slash == std::string::npos)
                slash = path.size();
            const std::string part = path.substr(start, slash - start);
            start                  = slash + 1;

            TreeNode* next = nullptr;
            for (auto& child : node->children)
                if (lower(child->name) == lower(part) && child->folder == folder)
                    next = child.get();
            if (!next)
            {
                node->children.push_back(std::make_unique<TreeNode>());
                next         = node->children.back().get();
                next->name   = part;
                next->folder = folder;
            }
            node = next;
            if (last && !node->hasEntry)
            {
                node->hasEntry = true;
                node->note     = note;
                node->state    = state;
                node->color    = color;
            }
        }
    }

    void render(const TreeNode& node, int depth, brls::Box* box)
    {
        for (const auto& child : node.children)
        {
            box->addView(treeRow(child->name + (child->folder ? "/" : ""), depth, child->note, child->state,
                child->hasEntry ? child->color : mutedColor()));
            render(*child, depth + 1, box);
        }
    }

    bool isNroOrZip(const std::string& name) { return endsWithNoCase(name, ".nro") || endsWithNoCase(name, ".zip"); }

    // Switch builds first, then the rest by name.
    int assetRank(const std::string& name)
    {
        const std::string n = lower(name);
        if (endsWithNoCase(n, ".nro"))
            return 0;
        if (n.find("switch") != std::string::npos || n.find("-nx") != std::string::npos || n.find("_nx") != std::string::npos)
            return 1;
        return 2;
    }

    std::vector<std::string> assetSuffixes(const Manifest& manifest)
    {
        std::vector<std::string> suffixes;
        for (const auto& step : manifest.installSteps)
            suffixes.push_back(step.asset);
        return suffixes;
    }

    // portzone.json's steps with the release's files.
    InstallPlan manifestPlan(const std::string& id, const Manifest& manifest, const github::Picked& picked)
    {
        InstallPlan plan { id, picked.release.tag, {} };
        for (size_t i = 0; i < manifest.installSteps.size(); i++)
        {
            const InstallStep& step = manifest.installSteps[i];
            PlanStep planned;
            planned.asset = picked.assets[i];
            planned.unzip = step.kind == InstallStep::Kind::Unzip;
            planned.dest  = step.dest;
            planned.from  = step.from;
            planned.name  = step.name;
            plan.steps.push_back(std::move(planned));
        }
        return plan;
    }

    // A file the player picked for a port without portzone.json: a zip is unzipped the way Sphaira would.
    InstallPlan manualPlan(const std::string& id, const github::Release& release, const github::Asset& asset,
        const std::string& dest)
    {
        PlanStep step;
        step.asset       = asset;
        step.unzip       = endsWithNoCase(asset.name, ".zip");
        step.dest        = dest;
        step.guessLayout = step.unzip;
        return { id, release.tag, { step } };
    }

} // namespace

PortActivity::PortActivity(std::string id)
    : id(std::move(id))
{
    if (settings().seen.insert(this->id).second)
        saveSettings();
}

PortActivity::~PortActivity() { *alive = false; }

const Port& PortActivity::port() const { return *Catalog::get().find(id); }

bool PortActivity::testBuilds() const
{
    const Port& p = port();
    return (p.manifest && p.manifest->prerelease) || settings().testBuilds.count(id) > 0;
}

brls::View* PortActivity::createContentView()
{
    const Port& p = port();

    auto* content = new brls::Box(brls::Axis::COLUMN);
    content->setAlignItems(brls::AlignItems::STRETCH);
    content->setPadding(24, 48, 48, 48);

    // Hero card: banner, icon, title, author, kind of setup, description.
    intro = card(brls::Axis::COLUMN);
    intro->setFocusable(true);
    intro->setHideHighlightBackground(true);
    auto* banner = remoteBanner(p.bannerUrl(), 300, alive);
    banner->setMarginBottom(18);
    intro->addView(banner);
    auto* top = new brls::Box(brls::Axis::ROW);
    top->setAlignItems(brls::AlignItems::CENTER);
    auto* icon = remoteIcon(p.iconUrl(), p.info.title, p.info.id, 96, alive);
    icon->setMarginRight(20);
    top->addView(icon);
    auto* heading = new brls::Box(brls::Axis::COLUMN);
    heading->setGrow(1);
    heading->setShrink(1);
    heading->addView(textBlock(p.info.title, 30));
    heading->addView(textBlock(brls::getStr("portzone/port/by_url", p.info.author, p.info.url.substr(8)), 16, mutedColor()));
    auto* tags = new brls::Box(brls::Axis::ROW);
    tags->setMarginTop(6);
    tags->addView(pill(p.section() == Section::Manual ? "portzone/port/manual_install"_i18n : sectionName(p.section()), accentColor()));
    if (!p.originalPlatform().empty())
    {
        const std::string& from = p.originalPlatform();
        auto* system            = pill(from == "Source" ? "portzone/port/built_from_source"_i18n :
                                                          brls::getStr("portzone/port/from_system", from),
            mutedColor());
        system->setMarginLeft(8);
        tags->addView(system);
    }
    if (!p.runsHere() || p.runsOn().size() > 1)
    {
        auto* consoles = pill(consolesLabel(p.runsOn()), p.runsHere() ? mutedColor() : badColor());
        consoles->setMarginLeft(8);
        tags->addView(consoles);
    }
    heading->addView(tags);
    top->addView(heading);
    intro->addView(top);
    auto* description = textBlock(p.description(), 20);
    description->setMarginTop(14);
    intro->addView(description);
    content->addView(intro);

    statusBox = new brls::Box(brls::Axis::COLUMN);
    statusBox->setAlignItems(brls::AlignItems::STRETCH);
    statusBox->setMarginTop(18);
    content->addView(statusBox);

    if (p.manifest)
    {
        if (p.manifest->gameData)
        {
            const std::string folder = sdShown(p.manifest->gameData->dir);
            content->addView(header("portzone/port/what_you_need"_i18n,
                folder.empty() ? "portzone/port/put_on_sd"_i18n : brls::getStr("portzone/port/put_in", folder)));
            needsBox = new brls::Box(brls::Axis::COLUMN);
            needsBox->setAlignItems(brls::AlignItems::STRETCH);
            content->addView(needsBox);

            content->addView(header("portzone/port/folder_layout"_i18n, folder.empty() ? "portzone/port/sd_card"_i18n : folder + "/"));
            layoutBox = new brls::Box(brls::Axis::COLUMN);
            layoutBox->setAlignItems(brls::AlignItems::STRETCH);
            content->addView(layoutBox);
        }

        content->addView(header("portzone/port/steps"_i18n));
        int n = 1;
        for (const auto& step : p.manifest->steps)
            content->addView(textRow(std::to_string(n++) + ".  " + step));

        std::vector<std::string> notes;
        if (p.manifest->fullMemory)
            notes.push_back("portzone/port/full_memory"_i18n);
        notes.insert(notes.end(), p.manifest->launchNotes.begin(), p.manifest->launchNotes.end());
        if (!notes.empty())
        {
            content->addView(header("portzone/port/launching"_i18n));
            for (const auto& note : notes)
                content->addView(textRow("•  " + note));
        }
    }
    else
    {
        content->addView(header("portzone/port/release_files"_i18n, "portzone/port/release_files_hint"_i18n));
        releaseBox = new brls::Box(brls::Axis::COLUMN);
        releaseBox->setAlignItems(brls::AlignItems::STRETCH);
        content->addView(releaseBox);
    }

    // Filled once the port's achievements are read from the SD card, if it saved any.
    achievementsBox = new brls::Box(brls::Axis::COLUMN);
    achievementsBox->setAlignItems(brls::AlignItems::STRETCH);
    content->addView(achievementsBox);

    // The README says where the player's files go whenever the install file doesn't list them.
    if (!p.manifest || !p.manifest->gameData)
    {
        content->addView(header("portzone/port/readme"_i18n, "portzone/port/readme_hint"_i18n));
        readmeBox = new brls::Box(brls::Axis::COLUMN);
        readmeBox->setAlignItems(brls::AlignItems::STRETCH);
        content->addView(readmeBox);
    }

    auto* scroll = new brls::ScrollingFrame();
    scroll->setContentView(content);
    auto* frame = new brls::AppletFrame(scroll);
    frame->setTitle(p.info.title);
    return frame;
}

void PortActivity::onContentAvailable()
{
    refresh();
    if (releaseBox)
        rebuild(releaseBox, intro, [this](brls::Box* box) { fillReleaseFiles(box); });
    if (readmeBox)
        rebuild(readmeBox, intro, [this](brls::Box* box) { fillReadme(box); });

    const Port& p = port();
    if (!p.manifest || !p.manifest->installSteps.empty())
        background<github::Releases>(alive, [url = p.info.url] { return github::fetchReleases(url); },
            [this](github::Releases result) {
                releases = std::move(result);
                refresh();
            });
    if (readmeBox)
        background<github::Readme>(alive, [url = p.info.url] { return github::fetchReadme(url); },
            [this](github::Readme result) {
                readme = std::move(result);
                rebuild(readmeBox, intro, [this](brls::Box* box) { fillReadme(box); });
            });
    background<std::shared_ptr<std::optional<Achievements>>>(alive,
        [copy = p, record = loadRecord(id), language = appLanguage(settings().language)] {
            return std::make_shared<std::optional<Achievements>>(findAchievements(copy, record, language));
        },
        [this](std::shared_ptr<std::optional<Achievements>> found) {
            achievements = std::move(*found);
            rebuild(achievementsBox, intro, [this](brls::Box* box) { fillAchievements(box); });
        });

    if (auto running = jobFor(id); running && !running->finished)
        watch(running);

    // manifests.json is up to a day old: a newer install file in the store rebuilds this page.
    background<std::shared_ptr<std::optional<Port>>>(alive,
        [copy = p] { return std::make_shared<std::optional<Port>>(Catalog::fresher(copy)); },
        [this, id = id](std::shared_ptr<std::optional<Port>> fresh) {
            if (!*fresh || (job && !job->finished))
                return;
            Catalog::get().replace(std::move(**fresh));
            brls::Application::popActivity(brls::TransitionAnimation::NONE,
                [id] { brls::Application::pushActivity(new PortActivity(id), brls::TransitionAnimation::NONE); });
        });
}

void PortActivity::refresh()
{
    const uint64_t generation = ++shortcutGeneration;
    shortcutInstalled.reset();
    externalShortcuts.clear();
    if (!forwarder::supported())
        shortcutInstalled = false;
    rebuild(statusBox, intro, [this](brls::Box* box) { fillStatus(box); });
    if (needsBox)
        rebuild(needsBox, intro, [this](brls::Box* box) { fillNeeds(box); });
    if (layoutBox)
        rebuild(layoutBox, intro, [this](brls::Box* box) { fillLayout(box); });
    if (releaseBox)
        rebuild(releaseBox, intro, [this](brls::Box* box) { fillReleaseFiles(box); });
    if (!shortcutInstalled)
        background<std::shared_ptr<ShortcutLookup>>(alive, [id = id, paths = launch::binaries(port())] {
            auto result = std::make_shared<ShortcutLookup>();
            result->owned = forwarder::installed(id).has_value();
            if (!result->owned && !paths.empty())
                result->external = forwarder::findExternal(paths);
            return result;
        }, [this, generation](std::shared_ptr<ShortcutLookup> result) {
            if (generation != shortcutGeneration)
                return;
            shortcutInstalled = result->owned;
            externalShortcuts = std::move(result->external);
            rebuild(statusBox, intro, [this](brls::Box* box) { fillStatus(box); });
        });
}

void PortActivity::fillStatus(brls::Box* box)
{
    LayoutBatch batch;
    const Port& p          = port();
    const PortState state  = portState(p);
    const bool busy        = job && !job->finished;
    const auto* releaseSet = releases ? &releases->releases : nullptr;

    if (!p.manifestError.empty())
        box->addView(textBlock(brls::getStr("portzone/port/manifest_error", p.manifestError), 18, badColor()));

    auto* stateRow = new brls::Box(brls::Axis::ROW);
    stateRow->setAlignItems(brls::AlignItems::CENTER);
    stateRow->addView(pill(stateSummary(p, state), stateColor(stateGood(p, state), state.installed)));
    std::string installedBy;
    if (state.record)
        installedBy = brls::getStr("portzone/port/installed_by", state.record->tag);
    else if (state.installed && p.manifest)
        installedBy = "portzone/port/installed_outside"_i18n;
    if (!installedBy.empty())
    {
        auto* note = label(installedBy, 16, mutedColor());
        note->setMarginLeft(14);
        stateRow->addView(note);
    }
    box->addView(stateRow);

    if (!p.runsHere())
    {
        auto* hint = textBlock(brls::getStr("portzone/port/other_console", consolesLabel(p.runsOn()),
                                   consolesLabel({ config().console })),
            18, mutedColor());
        hint->setMarginTop(10);
        box->addView(hint);
    }

    auto* actions = new brls::Box(brls::Axis::ROW);
    actions->setMarginTop(14);
    actions->setAlignItems(brls::AlignItems::CENTER);

    if (busy)
    {
        if (job->cancelable)
            actions->addView(button("portzone/port/cancel_download"_i18n, [this] {
                if (job)
                    job->cancel = true;
            }));
    }
    else if (p.runsHere() && p.manifest && !p.manifest->installSteps.empty())
    {
        const Manifest& manifest = *p.manifest;
        if (!releases)
            actions->addView(label("portzone/common/checking_releases"_i18n, 18, mutedColor()));
        else if (!releases->error.empty())
            actions->addView(label(releases->error, 18, badColor()));
        else if (auto picked = github::pickRelease(*releaseSet, assetSuffixes(manifest), testBuilds()))
        {
            const InstallPlan plan = manifestPlan(id, manifest, *picked);
            const std::string tag  = picked->release.tag;
            uint64_t bytes         = 0;
            for (const auto& asset : picked->assets)
                bytes += asset.size;
            const std::string size = formatSize(bytes);
            // The tag on the card: PortZone's record, or one the update check matched by the .nro's SHA-256.
            const std::string have = portupdates::installedTag(id);
            if (state.installed && have == tag)
                actions->addView(button(brls::getStr("portzone/port/reinstall", tag), [this, plan] { install(plan); }));
            else if (state.installed)
            {
                if (!have.empty())
                    portupdates::found()[id] = tag; // so Installed and the lists show it too
                actions->addView(button(brls::getStr("portzone/common/update_to_size", tag, size), [this, plan] { install(plan); }, true));
            }
            else
                actions->addView(button(brls::getStr("portzone/port/install_size", tag, size), [this, plan] { install(plan); }, true));
        }
        else
        {
            std::string names;
            for (const auto& suffix : assetSuffixes(manifest))
                names = names.empty() ? "\"" + suffix + "\"" : brls::getStr("portzone/common/list_and", names, "\"" + suffix + "\"");
            actions->addView(label(brls::getStr("portzone/port/no_release_files", names), 18, badColor()));
        }
    }
    else if (p.runsHere() && !p.manifest && state.record && releases && releases->error.empty())
    {
        if (const auto* latest = github::latest(*releaseSet, testBuilds()); latest && latest->tag != state.record->tag)
            for (const auto& asset : latest->assets)
                if (asset.name == state.record->asset)
                {
                    portupdates::found()[id] = latest->tag; // so Installed and the lists show it too
                    actions->addView(button(brls::getStr("portzone/common/update_to", latest->tag),
                        [this, plan = manualPlan(id, *latest, asset, state.record->target)] { install(plan); }, true));
                }
    }

    // A toggle only when there are test builds to take and the port doesn't already use them.
    const bool hasPrereleases = releaseSet && std::any_of(releaseSet->begin(), releaseSet->end(),
                                                  [](const github::Release& r) { return r.prerelease; });
    if (hasPrereleases && p.runsHere() && !busy && !(p.manifest && p.manifest->prerelease))
        actions->addView(button(brls::getStr("portzone/port/test_builds", testBuilds() ? "portzone/common/on"_i18n : "portzone/common/off"_i18n), [this] {
            auto& chosen = settings().testBuilds;
            if (!chosen.erase(id))
                chosen.insert(id);
            saveSettings();
            refresh();
        }));
    if (state.record && !busy)
        actions->addView(button("portzone/port/remove"_i18n, [this] { confirmRemove(); }));
    if (p.manifest && p.manifest->gameData && !busy)
        actions->addView(button("portzone/port/check_files_again"_i18n, [this] { refresh(); }));
    // Without game data PortZone can't tell where files go; the upload page lets the player put them where the README says.
    if (!(p.manifest && p.manifest->gameData))
        actions->addView(button("portzone/port/send_files"_i18n,
            [this] { brls::Application::pushActivity(new TransferActivity(id)); }));
    actions->addView(button(brls::getStr("portzone/port/favorite",
                                settings().favorites.count(id) ? "portzone/common/on"_i18n : "portzone/common/off"_i18n),
        [this] {
            auto& chosen = settings().favorites;
            if (!chosen.erase(id))
                chosen.insert(id);
            saveSettings();
            refresh();
        }));
    box->addView(actions);

    progress = label("", 18, accentColor());
    progress->setMarginTop(8);
    if (job)
    {
        const std::string error = job->error();
        if (!error.empty())
            progress->setTextColor(badColor());
        progress->setText(!error.empty() ? error : job->stage());
    }
    box->addView(progress);
    if (p.runsHere() && !busy)
    {
        if (!shortcutInstalled)
            box->addView(textBlock("portzone/forwarder/checking"_i18n, 18, mutedColor()));
        else
        {
            if (state.installed)
            {
                auto* play = button("portzone/port/launch"_i18n, [this] { chooseLaunch(); }, true);
                play->setMarginTop(12);
                box->addView(play);
            }
            if (!*shortcutInstalled && !externalShortcuts.empty())
            {
                auto* status = button("portzone/forwarder/external_installed"_i18n, [] {
                    auto* dialog = new brls::Dialog("portzone/forwarder/external_explanation"_i18n);
                    dialog->addButton("OK", [] {});
                    dialog->open();
                });
                status->setMarginTop(12);
                box->addView(status);
            }
            else
            {
                auto* shortcut = button(*shortcutInstalled ? "portzone/forwarder/remove"_i18n : "portzone/forwarder/create"_i18n,
                    [this] {
                        if (shortcutInstalled.value_or(false))
                            confirmShortcutRemove();
                        else
                            brls::Application::pushActivity(new ForwarderActivity(id));
                    });
                shortcut->setMarginTop(12);
                box->addView(shortcut);
            }
        }
    }
}

void PortActivity::fillNeeds(brls::Box* box)
{
    LayoutBatch batch;
    const GameData& data = *port().manifest->gameData;
    const DataCheck check = checkGameData(data);

    for (const auto& input : check.inputs)
    {
        std::string state = input.met ? "portzone/port/ready"_i18n :
                                        (input.input->required ? "portzone/port/missing"_i18n : "portzone/port/optional"_i18n);
        NVGcolor color    = input.met ? goodColor() : (input.input->required ? badColor() : mutedColor());
        if (input.metOption < 0 && input.met)
            state = "portzone/port/converted"_i18n;

        auto* row = new brls::Box(brls::Axis::ROW);
        row->setFocusable(true);
        row->setHideHighlightBackground(true);
        row->setPadding(8, 8, 2, 8);
        auto* title = label(input.input->label, 20);
        title->setGrow(1);
        title->setShrink(1);
        row->addView(title);
        auto* stateLabel = label(state, 18, color);
        stateLabel->setWidth(160);
        stateLabel->setHorizontalAlign(brls::HorizontalAlign::RIGHT);
        row->addView(stateLabel);
        box->addView(row);

        const bool several = input.options.size() > 1;
        if (several)
            box->addView(textRow("portzone/port/any_one_of"_i18n, 17, mutedColor(), INDENT));
        for (const auto& option : input.options)
        {
            std::string text = (several ? option.option->label + ":  " : "") + filesText(*option.option);
            std::vector<std::string> details;
            size_t found = 0;
            for (const auto& file : option.files)
            {
                found += file.found;
                if (!file.detail.empty())
                    details.push_back(file.detail);
            }
            if (option.met)
                details.push_back("portzone/port/found"_i18n);
            else if (found > 0)
                details.push_back(brls::getStr("portzone/port/found_count", found, option.files.size()));
            if (!details.empty())
                text += "  (" + join(details, ", ") + ")";
            box->addView(textRow("•  " + text, 18, option.met ? goodColor() : textColor(), INDENT));
            if (!option.option->url.empty())
                box->addView(textRow(brls::getStr("portzone/port/get_free", option.option->url), 16, mutedColor(), INDENT * 2));
        }
    }

    if (data.prepare)
    {
        const Prepare& prep = *data.prepare;
        std::string text    = prep.where == "pc" ? "portzone/port/on_pc"_i18n : "portzone/port/on_switch"_i18n;
        if (!prep.toolName.empty())
            text = brls::getStr("portzone/port/with_tool", text, prep.toolName, prep.toolUrl);
        box->addView(textRow(text + ": " + prep.summary, 18, textColor()));
        if (check.converted)
            box->addView(textRow(brls::getStr("portzone/port/already_done", join(prep.done, ", ")), 18, goodColor(), INDENT));
    }

    if (!data.inputs.empty())
    {
        auto* actions = new brls::Box(brls::Axis::ROW);
        actions->setMarginTop(14);
        actions->addView(button("portzone/common/send_from_phone"_i18n,
            [this] { brls::Application::pushActivity(new TransferActivity(id)); }, true));
        actions->addView(button("portzone/common/find_on_sd"_i18n, [this] { brls::Application::pushActivity(new SdSearchActivity(id)); }));
        box->addView(actions);
    }
}

void PortActivity::fillLayout(brls::Box* box)
{
    LayoutBatch batch;
    const Port& p         = port();
    const GameData& data  = *p.manifest->gameData;
    const DataCheck check = checkGameData(data);
    TreeNode root;

    const std::string dir = sdShown(data.dir).empty() ? "" : sdShown(data.dir) + "/";
    const std::string bin = sdShown(p.manifest->binary);
    if (lower(bin).rfind(lower(dir), 0) == 0)
    {
        std::error_code ec;
        const bool installed = fs::exists(sdPath(p.manifest->binary), ec);
        insert(root, bin.substr(dir.size()), "portzone/port/the_game"_i18n,
            installed ? "portzone/state/installed"_i18n : "portzone/state/not_installed"_i18n,
            installed ? goodColor() : badColor());
    }

    for (const auto& input : check.inputs)
    {
        const auto& shown = input.options[input.metOption >= 0 ? size_t(input.metOption) : 0];
        for (const auto& file : shown.files)
        {
            std::string note = file.spec->note.empty() ? shown.option->label : file.spec->note;
            if (!file.spec->match.empty())
                note = file.spec->match + "  " + note;
            if (input.options.size() > 1 && input.metOption < 0)
                note = brls::getStr("portzone/port/or_another", note);
            std::string state;
            NVGcolor color;
            if (file.found)
            {
                // A matched name (for *.3ds) is long: it goes with the note; counts ("41 files") stay short.
                const bool matchedName = file.spec->path.find_first_of("*?") != std::string::npos;
                if (matchedName && !file.detail.empty())
                    note += ": " + file.detail;
                state = file.detail.empty() || matchedName ? "portzone/port/found_state"_i18n :
                                                             brls::getStr("portzone/port/found_detail", file.detail);
                color = goodColor();
            }
            else if (input.met)
            {
                state = "portzone/port/not_needed"_i18n;
                color = mutedColor();
            }
            else if (!input.input->required)
            {
                state = "portzone/port/optional"_i18n;
                color = mutedColor();
            }
            else
            {
                state = file.detail.empty() ? "portzone/port/missing"_i18n : file.detail;
                color = badColor();
            }
            insert(root, file.spec->path, note, state, color);
        }
    }

    for (const auto& generated : data.generated)
    {
        const bool here = present(data, generated.path);
        insert(root, generated.path, generated.note, here ? "portzone/port/present"_i18n : "portzone/port/made_by_game"_i18n,
            mutedColor());
    }
    if (data.prepare)
        for (const auto& done : data.prepare->done)
        {
            const bool here = present(data, done);
            insert(root, done, "portzone/port/made_from_files"_i18n,
                here ? "portzone/port/present"_i18n : "portzone/port/made_on_start"_i18n, here ? goodColor() : mutedColor());
        }

    render(root, 0, box);
}

void PortActivity::fillReleaseFiles(brls::Box* box)
{
    LayoutBatch batch;
    if (!releases)
    {
        box->addView(textRow("portzone/common/checking_releases"_i18n, 18, mutedColor()));
        return;
    }
    if (!releases->error.empty())
    {
        box->addView(textRow(releases->error, 18, badColor()));
        return;
    }
    const github::Release* release = github::latest(releases->releases, testBuilds());
    if (!release)
    {
        box->addView(textRow("portzone/port/no_releases"_i18n, 18, mutedColor()));
        return;
    }

    const std::string title =
        release->tag + (release->name.empty() || release->name == release->tag ? "" : "  ·  " + release->name);
    box->addView(textRow(release->prerelease ? brls::getStr("portzone/port/prerelease", title) : title, 19));

    // A release for many systems: only the files that look like Switch builds.
    bool anySwitch = false;
    for (const auto& asset : release->assets)
        anySwitch |= isNroOrZip(asset.name) && assetRank(asset.name) < 2;
    std::vector<github::Asset> assets;
    size_t other = 0;
    for (const auto& asset : release->assets)
        if (isNroOrZip(asset.name) && (!anySwitch || assetRank(asset.name) < 2))
            assets.push_back(asset);
        else
            other++;
    std::stable_sort(assets.begin(), assets.end(), [](const auto& a, const auto& b) { return assetRank(a.name) < assetRank(b.name); });

    const bool busy = job && !job->finished;
    for (const auto& asset : assets)
    {
        auto* row = new brls::Box(brls::Axis::ROW);
        row->setAlignItems(brls::AlignItems::CENTER);
        row->setMarginTop(8);
        auto* name = label(asset.name + "  ·  " + formatSize(asset.size), 18);
        name->setGrow(1);
        name->setShrink(1);
        row->addView(name);
        if (!busy && port().runsHere())
        {
            const github::Release chosen = *release;
            row->addView(button("portzone/port/install"_i18n, [this, chosen, asset] {
                const std::string base                 = port().defaultFolder();
                const std::vector<std::string> targets = { base, "sdmc:/switch", "sdmc:/" };
                // Install once the dropdown has closed, so the page can rebuild without the dropdown's focus.
                auto* dropdown = new brls::Dropdown(
                    brls::getStr("portzone/port/where_go", asset.name),
                    { brls::getStr("portzone/port/suggested", sdShown(base)), "switch/", "portzone/port/sd_root"_i18n },
                    [](int) {}, 0,
                    [this, chosen, asset, targets](int selected) {
                        if (selected >= 0 && selected < int(targets.size()))
                            install(manualPlan(id, chosen, asset, targets[size_t(selected)]));
                    });
                brls::Application::pushActivity(new brls::Activity(dropdown));
            }));
        }
        box->addView(row);
    }
    if (assets.empty())
        box->addView(textRow("portzone/port/no_nro"_i18n, 18, mutedColor()));
    if (other)
        box->addView(textRow(brls::getStr(other == 1 ? "portzone/port/other_files_one" : "portzone/port/other_files_other", other),
            16, mutedColor()));
}

void PortActivity::fillReadme(brls::Box* box)
{
    // A long README is a hundred rows: laid out once, and made without XML attributes (rows of text only).
    LayoutBatch batch;
    PlainViews plain;
    if (!readme)
    {
        box->addView(textRow("portzone/port/loading_readme"_i18n, 18, mutedColor()));
        return;
    }
    if (!readme->error.empty())
    {
        box->addView(textRow(brls::getStr("portzone/port/readme_error", readme->error), 18, badColor()));
        return;
    }
    for (const auto& block : parseMarkdown(readme->text))
    {
        switch (block.kind)
        {
            case TextBlock::Kind::Heading:
            {
                auto* row = textRow(block.text, block.level <= 1 ? 26 : (block.level == 2 ? 23 : 21), accentColor());
                row->setMarginTop(14);
                box->addView(row);
                break;
            }
            case TextBlock::Kind::Paragraph:
                box->addView(textRow(block.text, 18));
                break;
            case TextBlock::Kind::Bullet:
                box->addView(textRow("•  " + block.text, 18, textColor(), INDENT * float(block.level + 1)));
                break;
            case TextBlock::Kind::Code:
            {
                auto* row = textRow(block.text, 16, mutedColor(), INDENT);
                row->setBackgroundColor(brls::Application::getTheme()["brls/sidebar/background"]);
                box->addView(row);
                break;
            }
        }
    }
}

void PortActivity::fillAchievements(brls::Box* box)
{
    if (!achievements)
        return;
    LayoutBatch batch;
    const Achievements& all = *achievements;
    box->addView(header("portzone/port/achievements"_i18n,
        all.named ? brls::getStr("portzone/port/achievements_named", all.unlocked, all.list.size(), all.gamerscore,
                        all.totalGamerscore) :
                    brls::getStr("portzone/port/achievements_unnamed", all.unlocked)));
    if (!all.named)
        box->addView(textRow(brls::getStr("portzone/port/achievements_no_names", all.folder), 17, mutedColor()));

    for (const auto& entry : all.list)
    {
        const bool unlocked = entry.unlockedAt >= 0;
        auto* row           = new brls::Box(brls::Axis::ROW);
        row->setFocusable(true);
        row->setHideHighlightBackground(true);
        row->setAlignItems(brls::AlignItems::CENTER);
        row->setPadding(8, 8, 2, 8);

        auto* text = new brls::Box(brls::Axis::COLUMN);
        text->setGrow(1);
        text->setShrink(1);
        text->addView(textBlock(entry.label.empty() ? brls::getStr("portzone/port/achievement_number", entry.id) : entry.label,
            20, unlocked ? textColor() : mutedColor()));
        if (!entry.description.empty())
            text->addView(textBlock(entry.description, 16, mutedColor()));
        row->addView(text);

        // "15 G  ·  2026-11-29": the gamerscore when the names say it, the day it was unlocked when the file does.
        std::vector<std::string> side;
        if (all.named)
            side.push_back(brls::getStr("portzone/port/gamerscore", entry.gamerscore));
        if (entry.unlockedAt > 0)
        {
            const std::time_t when = std::time_t(entry.unlockedAt);
            char day[16]           = {};
            if (const std::tm* local = std::localtime(&when))
                std::strftime(day, sizeof day, "%Y-%m-%d", local);
            side.push_back(day);
        }
        else if (unlocked)
            side.push_back("portzone/port/achievement_unlocked"_i18n);
        auto* sideLabel = label(join(side, "  ·  "), 16, unlocked ? goodColor() : mutedColor());
        sideLabel->setWidth(220);
        sideLabel->setHorizontalAlign(brls::HorizontalAlign::RIGHT);
        row->addView(sideLabel);
        box->addView(row);
    }
}

void PortActivity::install(InstallPlan plan)
{
    if (auto started = startInstall(std::move(plan)))
        watch(started);
    else
        brls::Application::notify("portzone/port/already_working"_i18n);
}

void PortActivity::confirmRemove()
{
    auto* dialog = new brls::Dialog(brls::getStr("portzone/port/remove_confirm", port().info.title));
    dialog->addButton("portzone/common/cancel"_i18n, [] {});
    dialog->addButton("portzone/port/remove"_i18n, [this] {
        if (auto started = startRemove(id))
            watch(started);
    });
    dialog->open();
}

void PortActivity::confirmShortcutRemove()
{
    auto* dialog = new brls::Dialog("portzone/forwarder/remove_confirm"_i18n);
    dialog->addButton("portzone/common/cancel"_i18n, [] {});
    dialog->addButton("portzone/forwarder/remove"_i18n, [this] {
        const std::string working = "portzone/forwarder/removing"_i18n;
        const std::string done = "portzone/forwarder/removed"_i18n;
        auto started = startJob(id, [id = id, working, done](Job& running) {
            running.setStage(working);
            const std::string error = forwarder::remove(id);
            if (!error.empty())
                running.fail(error);
            else
                running.setStage(done);
        });
        if (!started)
        {
            brls::Application::notify("portzone/port/already_working"_i18n);
            return;
        }
        started->cancelable = false;
        watch(std::move(started));
    });
    dialog->open();
}

void PortActivity::chooseExternalShortcut()
{
    if (externalShortcuts.empty())
        return;
    if (externalShortcuts.size() == 1)
    {
        launchExternalShortcut(externalShortcuts.front());
        return;
    }
    auto choices = std::make_shared<std::vector<forwarder::ExternalShortcut>>(externalShortcuts);
    std::vector<std::string> names;
    names.reserve(choices->size());
    for (const auto& shortcut : *choices)
        names.push_back(shortcut.name + " · " + fs::path(shortcut.nroPath).filename().string());
    auto* dropdown = new brls::Dropdown("portzone/forwarder/choose_existing"_i18n, names, [](int) {}, 0,
        [this, alive = alive, choices](int selected) {
            if (*alive && selected >= 0 && size_t(selected) < choices->size())
                launchExternalShortcut((*choices)[size_t(selected)]);
        });
    brls::Application::pushActivity(new brls::Activity(dropdown));
}

void PortActivity::launchExternalShortcut(const forwarder::ExternalShortcut& shortcut)
{
    const std::string error = launch::requestExternal(shortcut);
    if (!error.empty())
    {
        brls::Application::notify(error);
        refresh();
    }
}

void PortActivity::chooseLaunch()
{
    if (const auto shortcut = forwarder::installed(id))
    {
        if (shortcut->pending)
        {
            brls::Application::notify("portzone/forwarder/interrupted"_i18n);
            return;
        }
        const std::string error = launch::requestForwarder(id);
        if (!error.empty())
            brls::Application::notify(error);
        return;
    }
    if (!externalShortcuts.empty())
    {
        chooseExternalShortcut();
        return;
    }
    const auto paths = launch::binaries(port());
    if (paths.empty())
    {
        brls::Application::notify("portzone/forwarder/no_binary"_i18n);
        return;
    }
    if (paths.size() == 1)
    {
        launchBinary(paths.front());
        return;
    }
    std::vector<std::string> names;
    names.reserve(paths.size());
    for (const auto& path : paths)
        names.push_back(fs::path(path).filename().string());
    auto* dropdown = new brls::Dropdown("portzone/port/choose_binary"_i18n, names, [](int) {}, 0,
        [this, alive = alive, paths](int selected) {
            if (*alive && selected >= 0 && size_t(selected) < paths.size())
                launchBinary(paths[size_t(selected)]);
        });
    brls::Application::pushActivity(new brls::Activity(dropdown));
}

void PortActivity::launchBinary(const std::string& path)
{
    const bool needsMemory = port().manifest && port().manifest->fullMemory;
    const std::string error = launch::request(path, needsMemory);
    if (!error.empty())
        brls::Application::notify(error);
}

void PortActivity::watch(std::shared_ptr<Job> running)
{
    job = std::move(running);
    refresh();
    poll(job);
}

void PortActivity::poll(std::shared_ptr<Job> watched)
{
    brls::delay(200, [this, alive = alive, watched] {
        if (!*alive || job != watched)
            return;
        if (watched->finished)
        {
            refresh();
            const std::string error = watched->error();
            brls::Application::notify(error.empty() ? watched->stage() : error);
            return;
        }
        if (progress)
            progress->setText(brls::getStr("portzone/common/progress", watched->stage(), int(watched->fraction * 100)));
        poll(watched);
    });
}

} // namespace pz::ui
