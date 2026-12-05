#include "ui/forwarder_page.hpp"

#include <exception>
#include <utility>

#include "catalog.hpp"
#include "config.hpp"
#include "launch.hpp"

using namespace brls::literals;

namespace pz::ui
{

ForwarderActivity::ForwarderActivity(std::string id) : id(std::move(id))
{
    if (const Port* port = Catalog::get().find(this->id))
    {
        title = port->info.title;
        author = port->info.author;
        binaries = launch::binaries(*port);
    }
}

ForwarderActivity::~ForwarderActivity()
{
    *alive = false;
}

brls::View* ForwarderActivity::createContentView()
{
    auto* content = new brls::Box(brls::Axis::COLUMN);
    content->setAlignItems(brls::AlignItems::STRETCH);
    content->setPadding(24, 48, 48, 48);
    intro = card(brls::Axis::COLUMN);
    intro->setFocusable(true);
    intro->setHideHighlightBackground(true);
    intro->addView(textBlock("portzone/forwarder/hint"_i18n, 20));
    intro->addView(textBlock("portzone/forwarder/settings_hint"_i18n, 18, mutedColor()));
    content->addView(intro);
    options = new brls::Box(brls::Axis::COLUMN);
    options->setAlignItems(brls::AlignItems::STRETCH);
    options->setMarginTop(18);
    content->addView(options);
    auto* scroll = new brls::ScrollingFrame();
    scroll->setContentView(content);
    auto* frame = new brls::AppletFrame(scroll);
    frame->setTitle(title + " · " + "portzone/forwarder/title"_i18n);
    return frame;
}

void ForwarderActivity::onContentAvailable()
{
    job = jobFor(id);
    if (job && !job->finished)
    {
        loading = false;
        fill();
        poll();
    }
    else
        load();
}

void ForwarderActivity::load()
{
    loading = true;
    fill();
    using Loaded = std::pair<std::optional<forwarder::Record>, std::string>;
    background<Loaded>(alive, [id = id] {
        try
        {
            return Loaded { forwarder::installed(id), "" };
        }
        catch (const std::exception& e)
        {
            return Loaded { std::nullopt, e.what() };
        }
    }, [this](Loaded loaded) {
        record = std::move(loaded.first);
        if (!loaded.second.empty())
            message = std::move(loaded.second);
        loading = false;
        fill();
    });
}

void ForwarderActivity::fill()
{
    rebuild(options, intro, [this](brls::Box* box) {
        if (loading || (job && !job->finished))
        {
            box->addView(textBlock(loading ? "portzone/forwarder/checking"_i18n : job->stage(), 20, accentColor()));
            return;
        }
        if (!message.empty())
            box->addView(textBlock(message, 18, badColor()));
        if (!forwarder::supported())
        {
            box->addView(textBlock("portzone/forwarder/unsupported"_i18n, 20, mutedColor()));
            return;
        }
        if (record)
        {
            if (record->pending)
                box->addView(textBlock("portzone/forwarder/interrupted"_i18n, 20, badColor()));
            else
                box->addView(textBlock(brls::getStr("portzone/forwarder/installed", sdShown(record->nroPath),
                    record->addressBits, record->cpuCores), 20));
            box->addView(button("portzone/forwarder/remove"_i18n, [this] { confirm(true); }));
            box->addView(textBlock("portzone/forwarder/replace_hint"_i18n, 18, mutedColor()));
            return;
        }
        if (binaries.empty())
        {
            box->addView(textBlock("portzone/forwarder/no_binary"_i18n, 20, mutedColor()));
            return;
        }
        box->addView(button(brls::getStr("portzone/forwarder/binary", sdShown(binaries[binaryIndex])), [this] {
            binaryIndex = (binaryIndex + 1) % binaries.size();
            fill();
        }));
        box->addView(button(brls::getStr("portzone/forwarder/address", addressBits), [this] {
            addressBits = addressBits == 36 ? 39 : addressBits == 39 ? 32 : 36;
            fill();
        }));
        box->addView(button(brls::getStr("portzone/forwarder/cores", cpuCores), [this] {
            if (cpuCores == 4)
            {
                cpuCores = 3;
                fill();
                return;
            }
            auto* dialog = new brls::Dialog("portzone/forwarder/four_cores_warning"_i18n);
            dialog->addButton("portzone/common/cancel"_i18n, [] {});
            dialog->addButton("portzone/forwarder/enable_four"_i18n, [this] {
                cpuCores = 4;
                fill();
            });
            dialog->open();
        }));
        box->addView(button("portzone/forwarder/create"_i18n, [this] { confirm(false); }, true));
    });
}

void ForwarderActivity::confirm(bool removing)
{
    auto* dialog = new brls::Dialog(removing ? "portzone/forwarder/remove_confirm"_i18n
        : brls::getStr("portzone/forwarder/create_confirm", title, addressBits, cpuCores));
    dialog->addButton("portzone/common/cancel"_i18n, [] {});
    dialog->addButton(removing ? "portzone/forwarder/remove"_i18n : "portzone/forwarder/create"_i18n,
        [this, removing] { start(removing); });
    dialog->open();
}

void ForwarderActivity::start(bool removing)
{
    forwarder::Options selected;
    selected.portId = id;
    selected.title = title;
    selected.author = author;
    selected.addressBits = addressBits;
    selected.cpuCores = cpuCores;
    if (!removing)
        selected.nroPath = binaries[binaryIndex];
    const std::string working = removing ? "portzone/forwarder/removing"_i18n : "portzone/forwarder/creating"_i18n;
    const std::string done = removing ? "portzone/forwarder/removed"_i18n : "portzone/forwarder/created"_i18n;
    auto started = startJob(id, [selected = std::move(selected), removing, working, done](Job& running) {
        running.setStage(working);
        const std::string error = removing ? forwarder::remove(selected.portId) : forwarder::create(selected);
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
    message.clear();
    job = std::move(started);
    fill();
    poll();
}

void ForwarderActivity::poll()
{
    brls::delay(200, [this, alive = alive] {
        if (!*alive)
            return;
        if (!job->finished)
        {
            poll();
            return;
        }
        message = job->error();
        brls::Application::notify(message.empty() ? job->stage() : message);
        load();
    });
}

} // namespace pz::ui
