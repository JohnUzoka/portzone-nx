#include "ui/browse.hpp"

#include <algorithm>
#include <map>
#include <set>

#include "clock.hpp"
#include "port_updates.hpp"
#include "settings.hpp"
#include "state.hpp"
#include "ui/port_page.hpp"
#include "ui/update_page.hpp"
#include "update.hpp"

using namespace brls::literals;

namespace pz::ui
{

namespace
{

    constexpr int GRID_COLUMNS = 4;
    constexpr float GRID_TILE  = 176;
    constexpr float GRID_GAP   = 16;

    // "All", then every Section in its order. Functions: the translations are loaded after static initialisation.
    constexpr int FILTER_COUNT = 5;
    std::string filterName(int filter) { return filter == 0 ? "portzone/browse/all"_i18n : sectionName(Section(filter - 1)); }

    std::string sortName(int order)
    {
        switch (order)
        {
        case 1:
            return "portzone/browse/sort_name_za"_i18n;
        case 2:
            return "portzone/browse/sort_system"_i18n;
        case 3:
            return "portzone/browse/sort_updated"_i18n;
        case 4:
            return "portzone/browse/sort_added"_i18n;
        default:
            return "portzone/browse/sort_name_az"_i18n;
        }
    }
    constexpr int SORT_COUNT = 5;

    bool matches(const Port& port, int filter)
    {
        return filter == 0 || port.section() == Section(filter - 1);
    }

    // Whether `port` runs on `console` ("" for any console).
    bool runsOnConsole(const Port& port, const std::string& console)
    {
        if (console.empty())
            return true;
        const auto consoles = port.runsOn();
        return std::find(consoles.begin(), consoles.end(), console) != consoles.end();
    }

    std::string consoleName(const std::string& console) { return console == "switch2" ? "Switch 2" : "Switch"; }

    // `query` is already lower case.
    bool searched(const Port& port, const std::string& query)
    {
        if (query.empty())
            return true;
        for (const std::string* field : { &port.info.title, &port.info.author, &port.info.id })
            if (lower(*field).find(query) != std::string::npos)
                return true;
        return lower(port.originalPlatform()).find(query) != std::string::npos;
    }

    std::string trimmed(const std::string& text)
    {
        const auto first = text.find_first_not_of(" \t\r\n");
        return first == std::string::npos ? "" : text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1);
    }

    void openPort(const std::string& id)
    {
        // No fade: the page's parts come in at different times, and fading them in over the list looked muddled.
        if (Catalog::get().find(id))
            brls::Application::pushActivity(new PortActivity(id), brls::TransitionAnimation::NONE);
    }

    // Browse and Installed views on screen, told when the update check finishes.
    std::set<BrowseView*>& liveViews()
    {
        static std::set<BrowseView*> views;
        return views;
    }

    // Whether a list should read its cards' states again. willAppear arrives once for every addView above it while a
    // tab is built (several in one frame); one read is enough then. Later (another tab, a game's page, which may
    // have installed something) it reads again.
    bool refreshDue(std::chrono::steady_clock::time_point& last)
    {
        const auto now = std::chrono::steady_clock::now();
        if (now - last < std::chrono::milliseconds(250))
            return false;
        last = now;
        return true;
    }

    // 2 for a favorite, 1 for a port the player opened, 0 otherwise.
    int markOf(const std::string& id)
    {
        return settings().favorites.count(id) ? 2 : settings().seen.count(id) ? 1 : 0;
    }

} // namespace

BrowseView::BrowseView(bool installedOnly)
    : brls::Box(brls::Axis::COLUMN)
    , installedOnly(installedOnly)
{
    setGrow(1);
    liveViews().insert(this);
    const ListFilters& saved = installedOnly ? settings().installedFilters : settings().browseFilters;
    filter                   = saved.kind >= 0 && saved.kind < FILTER_COUNT ? saved.kind : 0;
    systemFilter             = saved.system;
    consoleFilter            = saved.console;
    favoritesOnly            = saved.favorites;
    if (!systemFilter.empty() && !Catalog::get().ports.empty() &&
        std::none_of(Catalog::get().ports.begin(), Catalog::get().ports.end(),
            [this](const Port& port) { return port.originalPlatform() == systemFilter; }))
        systemFilter.clear(); // a system the store no longer lists
    auto* frame = new brls::ScrollingFrame();
    frame->setGrow(1);
    // Each press moves to the next port and scrolls it into view. borealis' default ("natural") scrolls only while
    // the button is held, and takes focus back from a port that is not fully on screen yet.
    frame->setScrollingBehavior(brls::ScrollingBehavior::CENTERED);
    auto* content = new brls::Box(brls::Axis::COLUMN);
    content->setAlignItems(brls::AlignItems::STRETCH);
    content->setPadding(28, 48, 32, 48);

    // A new PortZone (until the player says Later) and new releases of installed games.
    banner = new brls::Box(brls::Axis::COLUMN);
    banner->setAlignItems(brls::AlignItems::STRETCH);
    content->addView(banner);
    fillBanner();

    // One line: what is shown, and the button (or X) that opens the filter menu.
    auto* toolbar = new brls::Box(brls::Axis::ROW);
    toolbar->setAlignItems(brls::AlignItems::CENTER);
    toolbar->setMarginBottom(4);
    summary = label("", 18, mutedColor());
    summary->setGrow(1);
    summary->setShrink(1);
    toolbar->addView(summary);
    resetButton = button("portzone/browse/reset"_i18n, [this] { resetFilters(); });
    resetButton->setCornerRadius(20);
    toolbar->addView(resetButton);
    searchButton = button("portzone/browse/search"_i18n, [this] { openSearch(); });
    searchButton->setCornerRadius(20);
    toolbar->addView(searchButton);
    filtersButton = button("portzone/browse/filter_and_view"_i18n, [this] { openFilters(); });
    filtersButton->setMarginRight(0);
    filtersButton->setCornerRadius(20);
    toolbar->addView(filtersButton);
    content->addView(toolbar);

    list = new brls::Box(brls::Axis::COLUMN);
    list->setAlignItems(brls::AlignItems::STRETCH);
    content->addView(list);

    frame->setContentView(content);
    addView(frame);
    registerAction("portzone/browse/filter"_i18n, brls::BUTTON_X, [this](brls::View*) {
        openFilters();
        return true;
    });
    registerAction("portzone/browse/search"_i18n, brls::BUTTON_BACK, [this](brls::View*) {
        openSearch();
        return true;
    });
#ifndef __SWITCH__
    // On a PC keyboard, borealis maps no key to X: the X key filters, F searches. Not on a Switch, where a USB
    // keyboard's keys would act twice (Ryujinx also hands the PC's keyboard to the console: X is its B button).
    registerAction(brls::BrlsKeyCombination(brls::BRLS_KBD_KEY_X), [this](brls::View*) {
        openFilters();
        return true;
    });
    registerAction(brls::BrlsKeyCombination(brls::BRLS_KBD_KEY_F), [this](brls::View*) {
        openSearch();
        return true;
    });
#endif
    apply();
}

void BrowseView::fillBanner()
{
    if (clockBehind())
    {
        auto* row = card(brls::Axis::COLUMN);
        row->setMarginBottom(16);
        row->setBorderColor(badColor());
        row->setBorderThickness(2);
        row->addView(textBlock(brls::getStr("portzone/browse/clock_wrong", consoleDate()), 20, badColor()));
        row->addView(textBlock("portzone/browse/clock_fix"_i18n, 16, mutedColor()));
        banner->addView(row);
    }
    fillPortUpdates();
    const update::Status& status = update::current();
    if (installedOnly || !status.available || status.dismissed)
        return;
    auto* row = card(brls::Axis::ROW);
    row->setAlignItems(brls::AlignItems::CENTER);
    row->setMarginBottom(16);
    row->setBorderColor(accentColor());
    row->setBorderThickness(2);
    auto* logo = new brls::Image();
    logo->setImageFromRes("icon/icon.png");
    logo->setWidth(48);
    logo->setHeight(48);
    logo->setMarginRight(16);
    row->addView(logo);
    auto* text = new brls::Box(brls::Axis::COLUMN);
    text->setGrow(1);
    text->setShrink(1);
    text->addView(textBlock(brls::getStr("portzone/browse/portzone_available", status.tag), 20));
    text->addView(textBlock(brls::getStr("portzone/browse/you_have", PORTZONE_VERSION), 16, mutedColor()));
    row->addView(text);
    row->addView(button("portzone/common/see_update"_i18n, [] { brls::Application::pushActivity(new UpdateActivity()); }, true));
    auto* later = button("portzone/browse/later"_i18n, [this] {
        update::current().dismissed = true;
        rebuild(banner, filtersButton, [this](brls::Box*) { fillPortUpdates(); });
    });
    later->setMarginRight(0);
    row->addView(later);
    banner->addView(row);
}

void BrowseView::fillPortUpdates()
{
    std::vector<std::string> names;
    for (const auto& port : Catalog::get().ports)
        if (const std::string tag = portupdates::pending(port.info.id); !tag.empty())
            names.push_back(port.info.title + " " + tag);
    if (names.empty())
        return;
    auto* row = card(brls::Axis::COLUMN);
    row->setMarginBottom(16);
    row->setBorderColor(accentColor());
    row->setBorderThickness(2);
    std::string list;
    for (const auto& name : names)
        list += (list.empty() ? "" : "  ·  ") + name;
    row->addView(textBlock(brls::getStr(names.size() == 1 ? "portzone/browse/updates_one" : "portzone/browse/updates_other",
                               names.size()),
        20));
    row->addView(textBlock(list, 16, accentColor()));
    row->addView(textBlock(installedOnly ? "portzone/browse/open_to_update"_i18n : "portzone/browse/marked_below"_i18n,
        16, mutedColor()));
    banner->addView(row);
}

void BrowseView::portUpdatesFound()
{
    for (BrowseView* view : liveViews())
    {
        rebuild(view->banner, view->filtersButton, [view](brls::Box*) { view->fillBanner(); });
        view->apply();
    }
}

BrowseView::~BrowseView()
{
    liveViews().erase(this);
    *alive = false;
}

void BrowseView::willAppear(bool resetState)
{
    brls::Box::willAppear(resetState);
    rebuild(banner, filtersButton, [this](brls::Box*) { fillBanner(); });
    if (!refreshDue(statesRead))
        return;
    if (installedOnly)
    {
        // Hundreds of SD card checks: in the background, or moving through the sidebar stalls on this tab.
        using Ids = std::shared_ptr<std::set<std::string>>;
        ui::background<Ids>(alive,
            [probes = installProbes(Catalog::get().ports)] {
                return std::make_shared<std::set<std::string>>(installedIds(probes));
            },
            [this](Ids found) {
                installedNow = std::move(*found);
                if (wanted() != shown)
                    apply(); // something was installed or removed
                else
                    readStates(0);
            });
    }
    else if (favoritesOnly && wanted() != shown)
        apply(); // a game's page unstarred one
    else
        readStates(0);
}

void BrowseView::apply()
{
    std::string text = installedOnly ? "portzone/browse/installed"_i18n : "portzone/browse/all_ports"_i18n;
    if (filter != 0)
        text = installedOnly ? text + "  ·  " + filterName(filter) : filterName(filter);
    if (!systemFilter.empty())
        text += "  ·  " + brls::getStr("portzone/browse/from_system", systemFilter);
    if (!consoleFilter.empty())
        text += "  ·  " + brls::getStr("portzone/browse/for_console", consoleName(consoleFilter));
    if (favoritesOnly)
        text += "  ·  " + "portzone/browse/favorites"_i18n;
    text += "  ·  " + sortName(settings().sortOrder);
    summary->setText(text);
    searchButton->setText(search.empty() ? "portzone/browse/search"_i18n : brls::getStr("portzone/browse/search_quoted", search));
    searchButton->setStyle(search.empty() ? &brls::BUTTONSTYLE_BORDERED : &brls::BUTTONSTYLE_PRIMARY);
    filtersButton->setStyle(filter != 0 || !systemFilter.empty() || !consoleFilter.empty() || favoritesOnly ?
            &brls::BUTTONSTYLE_PRIMARY : &brls::BUTTONSTYLE_BORDERED);
    resetButton->setVisibility(filtered() ? brls::Visibility::VISIBLE : brls::Visibility::GONE);
    rebuild(list, filtersButton, [this](brls::Box*) { fillList(); });
}

void BrowseView::openSearch()
{
    brls::Application::getImeManager()->openForText([this](std::string text) {
        search = trimmed(text);
        apply();
    }, "portzone/browse/search_title"_i18n, "portzone/browse/search_hint"_i18n, 40, search);
}

bool BrowseView::filtered() const
{
    return filter != 0 || !systemFilter.empty() || !consoleFilter.empty() || favoritesOnly || !search.empty();
}

void BrowseView::saveFilters() const
{
    ListFilters& saved = installedOnly ? settings().installedFilters : settings().browseFilters;
    saved.kind         = filter;
    saved.system       = systemFilter;
    saved.console      = consoleFilter;
    saved.favorites    = favoritesOnly;
    saveSettings();
}

void BrowseView::resetFilters()
{
    filter = 0;
    systemFilter.clear();
    consoleFilter.clear();
    favoritesOnly = false;
    search.clear();
    saveFilters();
    apply();
    brls::Application::giveFocus(filtersButton);
}

void BrowseView::openFilters()
{
    std::vector<std::string> items = {
        brls::getStr("portzone/browse/menu_kind", filterName(filter)),
        brls::getStr("portzone/browse/menu_system", systemFilter.empty() ? "portzone/browse/all"_i18n : systemFilter),
        brls::getStr("portzone/browse/menu_console", consoleFilter.empty() ? "portzone/browse/all"_i18n : consoleName(consoleFilter)),
        brls::getStr("portzone/browse/menu_favorites",
            favoritesOnly ? "portzone/common/on"_i18n : "portzone/common/off"_i18n),
        brls::getStr("portzone/browse/menu_sort", sortName(settings().sortOrder)),
        brls::getStr("portzone/browse/menu_view",
            settings().gridView ? "portzone/browse/view_grid"_i18n : "portzone/browse/view_cards"_i18n),
    };
    if (filtered())
        items.push_back("portzone/browse/show_everything"_i18n);
    // Each choice opens its own list once this one has closed.
    auto* menu = new brls::Dropdown("portzone/browse/filter_and_view"_i18n, items, [](int) {}, 0, [this](int chosen) {
        if (chosen == 0)
            chooseKind();
        else if (chosen == 1)
            chooseSystem();
        else if (chosen == 2)
            chooseConsole();
        else if (chosen == 3)
        {
            favoritesOnly = !favoritesOnly;
            saveFilters();
            apply();
        }
        else if (chosen == 4)
            chooseSort();
        else if (chosen == 5)
            chooseView();
        else if (chosen == 6)
            resetFilters();
    });
    brls::Application::pushActivity(new brls::Activity(menu));
}

void BrowseView::chooseConsole()
{
    // The consoles a port's release runs on (runs_on): a port for both counts for each.
    const std::vector<std::string> consoles = { "", "switch", "switch2" };
    std::vector<std::string> names;
    int selected = 0;
    for (size_t i = 0; i < consoles.size(); i++)
    {
        size_t count = 0;
        for (const auto& port : Catalog::get().ports)
            count += runsOnConsole(port, consoles[i]);
        names.push_back((consoles[i].empty() ? "portzone/browse/all"_i18n : consoleName(consoles[i])) + "  " +
            std::to_string(count));
        if (consoles[i] == consoleFilter)
            selected = int(i);
    }
    auto* dropdown = new brls::Dropdown("portzone/browse/console_title"_i18n, names, [](int) {}, selected,
        [this, consoles](int chosen) {
            if (chosen < 0 || chosen >= int(consoles.size()))
                return;
            consoleFilter = consoles[size_t(chosen)];
            saveFilters();
            apply();
        });
    brls::Application::pushActivity(new brls::Activity(dropdown));
}

void BrowseView::chooseKind()
{
    std::vector<std::string> names;
    for (int i = 0; i < FILTER_COUNT; i++)
    {
        size_t count = 0;
        for (const auto& port : Catalog::get().ports)
            count += matches(port, i);
        names.push_back(filterName(i) + "  " + std::to_string(count));
    }
    auto* dropdown = new brls::Dropdown("portzone/browse/kind"_i18n, names, [](int) {}, filter, [this](int chosen) {
        if (chosen < 0 || chosen >= FILTER_COUNT)
            return;
        filter = chosen;
        saveFilters();
        apply();
    });
    brls::Application::pushActivity(new brls::Activity(dropdown));
}

void BrowseView::chooseSystem()
{
    // The systems the ports came from, with how many of each.
    std::map<std::string, size_t> counts;
    for (const auto& port : Catalog::get().ports)
        if (!port.originalPlatform().empty())
            counts[port.originalPlatform()]++;
    std::vector<std::string> systems { "" };
    std::vector<std::string> names { "portzone/browse/all_systems"_i18n + "  " + std::to_string(Catalog::get().ports.size()) };
    int selected = 0;
    for (const auto& [system, count] : counts)
    {
        if (system == systemFilter)
            selected = int(systems.size());
        systems.push_back(system);
        names.push_back(system + "  " + std::to_string(count));
    }
    auto* dropdown = new brls::Dropdown("portzone/browse/system"_i18n, names, [](int) {}, selected, [this, systems](int chosen) {
        if (chosen < 0 || chosen >= int(systems.size()))
            return;
        systemFilter = systems[size_t(chosen)];
        saveFilters();
        apply();
    });
    brls::Application::pushActivity(new brls::Activity(dropdown));
}

void BrowseView::chooseSort()
{
    auto* dropdown = new brls::Dropdown("portzone/browse/sort"_i18n,
        { sortName(0), sortName(1), sortName(2), sortName(3), sortName(4) }, [](int) {},
        settings().sortOrder, [this](int chosen) {
            if (chosen < 0 || chosen >= SORT_COUNT)
                return;
            settings().sortOrder = chosen;
            saveSettings();
            apply();
        });
    brls::Application::pushActivity(new brls::Activity(dropdown));
}

void BrowseView::chooseView()
{
    auto* dropdown = new brls::Dropdown("portzone/browse/view"_i18n,
        { "portzone/browse/view_cards"_i18n, "portzone/browse/view_grid"_i18n }, [](int) {}, settings().gridView ? 1 : 0,
        [this](int chosen) {
            if (chosen < 0 || chosen > 1)
                return;
            settings().gridView = chosen == 1;
            saveSettings();
            apply();
        });
    brls::Application::pushActivity(new brls::Activity(dropdown));
}

std::vector<std::string> BrowseView::wanted() const
{
    // The catalog is already A-Z by title.
    const std::string query = lower(search);
    const std::set<std::string> installed = !installedOnly ? std::set<std::string>() :
        installedNow                                       ? *installedNow :
                                                             installedIds(Catalog::get().ports);
    std::vector<const Port*> ports;
    for (const auto& port : Catalog::get().ports)
        if (matches(port, filter) && (systemFilter.empty() || port.originalPlatform() == systemFilter) &&
            runsOnConsole(port, consoleFilter) && (!favoritesOnly || settings().favorites.count(port.info.id)) &&
            (!installedOnly || installed.count(port.info.id)) && searched(port, query))
            ports.push_back(&port);
    if (settings().sortOrder == 1)
        std::reverse(ports.begin(), ports.end());
    else if (settings().sortOrder == 2)
        std::stable_sort(ports.begin(), ports.end(), [](const Port* a, const Port* b) {
            const std::string& x = a->originalPlatform();
            const std::string& y = b->originalPlatform();
            return x.empty() != y.empty() ? y.empty() : lower(x) < lower(y); // ports with no system last
        });
    else if (settings().sortOrder == 3 || settings().sortOrder == 4)
    {
        // Newest first; ports with no date last; the catalog's A-Z order decides between equal dates.
        const bool updated = settings().sortOrder == 3;
        std::stable_sort(ports.begin(), ports.end(), [updated](const Port* a, const Port* b) {
            return updated ? a->updated > b->updated : a->added > b->added;
        });
    }
    std::vector<std::string> ids;
    for (const Port* port : ports)
        ids.push_back(port->info.id);
    return ids;
}

void BrowseView::fillList()
{
    shown = wanted();
    built = 0;
    lastRow.clear();
    cards.clear();
    generation++;

    if (shown.empty())
    {
        const bool plain = search.empty() && filter == 0 && systemFilter.empty() && consoleFilter.empty();
        std::string message = plain && favoritesOnly ? "portzone/browse/no_favorites"_i18n :
            installedOnly && plain                   ? "portzone/browse/nothing_installed"_i18n :
                                                       "portzone/browse/no_match"_i18n;
        if (!search.empty())
            message = brls::getStr("portzone/browse/no_match_search", search);
        list->addView(textRow(message, 20, mutedColor()));
        return;
    }
    addPage();
}

void BrowseView::addPage()
{
    LayoutBatch batch;
    PlainViews plain;
    const bool grid  = settings().gridView;
    // Four rows of tiles, or twelve cards: a screen and a half, so a tab opens quickly; the next page arrives as focus
    // nears the end.
    const size_t end = std::min(shown.size(), built + (grid ? GRID_COLUMNS * 4 : 12));
    std::vector<brls::View*> added;
    const size_t firstCard = cards.size();
    // One box a page: adding it lays out the page, and the list's other pages come from yoga's cache; laid out tile
    // by tile, every row the list had would be visited again each time.
    auto* page = new CulledBox(brls::Axis::COLUMN);
    page->setAlignItems(brls::AlignItems::STRETCH);

    if (!grid)
        for (size_t i = built; i < end; i++)
        {
            if (const Port* port = Catalog::get().find(shown[i]))
            {
                auto* row = new PortRow(*port);
                // Up and down between pages go card to card: brls entering a page's box would pick the card focused
                // there last.
                if (added.empty() && !lastRow.empty())
                {
                    row->setCustomNavigationRoute(brls::FocusDirection::UP, lastRow.front());
                    lastRow.front()->setCustomNavigationRoute(brls::FocusDirection::DOWN, row);
                }
                page->addView(row);
                added.push_back(row);
                cards.push_back(row);
            }
        }
    else
        // Rows of tiles; up and down keep to the same column.
        for (size_t i = built; i < end; i += GRID_COLUMNS)
        {
            auto* row = new CulledBox(brls::Axis::ROW);
            row->setMarginTop(GRID_GAP);
            std::vector<brls::View*> tiles;
            for (size_t j = i; j < std::min(end, i + GRID_COLUMNS); j++)
                if (const Port* port = Catalog::get().find(shown[j]))
                {
                    auto* tile = new PortTile(*port, GRID_TILE);
                    if (!tiles.empty())
                        tile->setMarginLeft(GRID_GAP);
                    row->addView(tile);
                    tiles.push_back(tile);
                    cards.push_back(tile);
                }
            if (tiles.empty())
            {
                delete row;
                continue;
            }
            for (size_t c = 0; c < tiles.size(); c++)
                if (!lastRow.empty())
                    tiles[c]->setCustomNavigationRoute(brls::FocusDirection::UP, lastRow[std::min(c, lastRow.size() - 1)]);
            for (size_t c = 0; c < lastRow.size(); c++)
                lastRow[c]->setCustomNavigationRoute(brls::FocusDirection::DOWN, tiles[std::min(c, tiles.size() - 1)]);
            page->addView(row);
            lastRow = tiles;
            added.insert(added.end(), tiles.begin(), tiles.end());
        }
    if (!grid && !added.empty())
        lastRow = { added.back() };
    if (added.empty())
        delete page;
    else
        list->addView(page);

    built = end;
    readStates(firstCard);
    if (built == shown.size())
        return;
    // Focus on the last two rows (or three cards) built brings the next page before the end is reached.
    const size_t near = grid ? GRID_COLUMNS * 2 : 3;
    for (size_t i = added.size() > near ? added.size() - near : 0; i < added.size(); i++)
        added[i]->getFocusEvent()->subscribe([this, end, alive = alive](brls::View*) {
            brls::sync([this, end, alive] {
                if (*alive && built == end)
                    addPage();
            });
        });
}

void BrowseView::readStates(size_t from)
{
    statesRead = std::chrono::steady_clock::now();
    if (from >= cards.size())
        return;
    // Copies: the catalog may be replaced (a reload) while the background reads.
    auto ports = std::make_shared<std::vector<Port>>();
    std::vector<size_t> which;
    for (size_t i = from; i < cards.size(); i++)
        if (const Port* port = Catalog::get().find(cards[i]->id))
        {
            ports->push_back(*port);
            which.push_back(i);
        }
    using States = std::shared_ptr<std::vector<PortState>>;
    ui::background<States>(alive,
        [ports] {
            auto states = std::make_shared<std::vector<PortState>>();
            for (const Port& port : *ports)
                states->push_back(portState(port));
            return states;
        },
        [this, which, read = generation](States states) {
            LayoutBatch batch;
            PlainViews plain;
            if (read != generation)
                return; // the list was rebuilt meanwhile
            for (size_t k = 0; k < which.size(); k++)
                if (const Port* port = Catalog::get().find(cards[which[k]]->id))
                    cards[which[k]]->showState(*port, (*states)[k]);
        });
}

PortRow::PortRow(const Port& port)
    : CulledBox(brls::Axis::ROW)
    , PortCard(port.info.id)
{
    setFocusable(true);
    setAlignItems(brls::AlignItems::CENTER);
    setPadding(16, 20, 16, 16);
    setMarginTop(14);
    setCornerRadius(14);
    setBackgroundColor(cardColor());

    auto* icon = remoteIcon(port.iconUrl(), port.info.title, port.info.id, 76, alive);
    icon->setMarginRight(18);
    addView(icon);

    auto* text = new brls::Box(brls::Axis::COLUMN);
    text->setGrow(1);
    text->setShrink(1);
    text->setMarginRight(16);
    text->addView(textBlock(port.info.title, 24));
    const std::string& system = port.originalPlatform();
    text->addView(textBlock(brls::getStr("portzone/browse/by", port.info.author) + (system.empty() ? "" : "  ·  " + system),
        15, mutedColor()));
    auto* description = textBlock(port.description(), 17, mutedColor());
    description->setMarginTop(4);
    text->addView(description);
    addView(text);

    markSlot = new brls::Box(brls::Axis::ROW);
    markSlot->setShrink(0);
    addView(markSlot);
    showMark(port.info.id);

    statusSlot = new brls::Box(brls::Axis::ROW);
    statusSlot->setShrink(0);
    addView(statusSlot);

    registerClickAction([id = port.info.id](brls::View*) {
        openPort(id);
        return true;
    });
    addGestureRecognizer(new brls::TapGestureRecognizer(this)); // a tap runs the A action, as on a brls::Button
}

PortRow::~PortRow() { *alive = false; }

void PortRow::showMark(const std::string& id)
{
    const int mark = markOf(id);
    if (!markChanges(mark))
        return;
    markSlot->clearViews();
    if (mark)
    {
        auto* pillView = pill(mark == 2 ? "portzone/browse/favorite"_i18n : "portzone/browse/seen"_i18n,
            mark == 2 ? accentColor() : mutedColor());
        pillView->setMarginRight(8);
        markSlot->addView(pillView);
    }
}

void PortRow::showState(const Port& port, const PortState& state)
{
    showMark(port.info.id);
    const std::string tag  = portupdates::pending(port.info.id);
    const std::string text = tag.empty() ? stateSummary(port, state) : brls::getStr("portzone/browse/update_tag", tag);
    const NVGcolor color   = tag.empty() ? stateColor(stateGood(port, state), state.installed) : accentColor();
    if (!changes(text, color))
        return;
    statusSlot->clearViews();
    statusSlot->addView(pill(text, color));
}

PortTile::PortTile(const Port& port, float width)
    : brls::Box(brls::Axis::COLUMN)
    , PortCard(port.info.id)
{
    setFocusable(true);
    setWidth(width);
    setAlignItems(brls::AlignItems::CENTER);
    setPadding(14, 12, 14, 12);
    setCornerRadius(16);
    setBackgroundColor(cardColor());

    const float iconSize = width - 40;
    addView(remoteIcon(port.iconUrl(), port.info.title, port.info.id, iconSize, alive));

    // Two lines at most (a longer title ends in "…"), the same height on every tile so rows line up.
    title = label(fitLines(port.info.title, width - 24, 16, 2), 16);
    title->setHorizontalAlign(brls::HorizontalAlign::CENTER);
    title->setVerticalAlign(brls::VerticalAlign::TOP);
    title->setWidth(width - 24);
    title->setHeight(46);
    title->setMarginTop(10);
    addView(title);
    showMark(port.info.id);

    status = label("", 14, mutedColor());
    status->setSingleLine(true);
    status->setHorizontalAlign(brls::HorizontalAlign::CENTER);
    status->setWidth(width - 24);
    status->setMarginTop(4);
    addView(status);

    registerClickAction([id = port.info.id](brls::View*) {
        openPort(id);
        return true;
    });
    addGestureRecognizer(new brls::TapGestureRecognizer(this));
}

PortTile::~PortTile() { *alive = false; }

void PortTile::showMark(const std::string& id)
{
    const int mark = markOf(id);
    if (markChanges(mark))
        title->setTextColor(mark == 2 ? accentColor() : mark == 1 ? mutedColor() : textColor());
}

void PortTile::showState(const Port& port, const PortState& state)
{
    showMark(port.info.id);
    const std::string tag  = portupdates::pending(port.info.id);
    const std::string text = tag.empty() ? stateShort(port, state) : brls::getStr("portzone/browse/update_tag", tag);
    const NVGcolor color   = tag.empty() ? stateColor(stateGood(port, state), state.installed) : accentColor();
    if (!changes(text, color))
        return;
    status->setText(text);
    status->setTextColor(color);
}

} // namespace pz::ui
