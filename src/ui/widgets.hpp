#pragma once

#include <functional>
#include <memory>
#include <string>

#include <borealis.hpp>

#include "threads.hpp"

namespace pz::ui
{

// Writes PortZone's dark and light palettes into borealis' themes and picks one.
void applyTheme(bool light);

// Colours of the current palette.
NVGcolor textColor();
NVGcolor mutedColor();
NVGcolor goodColor();
NVGcolor badColor();
NVGcolor accentColor();
NVGcolor cardColor();
// Green when all set, red when installed but something is missing, grey otherwise.
NVGcolor stateColor(bool good, bool installed);

brls::Label* label(const std::string& text, float size = 20, NVGcolor color = textColor());

// `text` as it wraps at `width` in the default font at `size`, cut to `lines` lines ending in "…" when it is longer.
std::string fitLines(const std::string& text, float width, float size, int lines);

brls::Header* header(const std::string& title, const std::string& subtitle = "");

brls::Button* button(const std::string& text, std::function<void()> onClick, bool primary = false);

// A focusable row of text, so a controller can scroll through long text.
brls::Box* textRow(const std::string& text, float size = 20, NVGcolor color = textColor(), float indent = 0);

// Text for a column: a label inside a row, which measures wrapped text correctly.
brls::Box* textBlock(const std::string& text, float size = 20, NVGcolor color = textColor());

// A small rounded tag: "Ready to play", "Build on PC".
brls::Box* pill(const std::string& text, NVGcolor color);

// A square with the title's initials, tinted by `id`; stands in for a port's icon.
brls::Box* tile(const std::string& title, const std::string& id, float size);

// A rounded panel.
brls::Box* card(brls::Axis axis);

// A box that skips drawing itself and everything in it while it is scrolled out of sight. borealis only skips leaf
// views, so a long list of boxes would otherwise draw every entry each frame.
class CulledBox : public brls::Box
{
  public:
    using brls::Box::Box;
    void draw(NVGcontext* vg, float x, float y, float width, float height, brls::Style style,
        brls::FrameContext* ctx) override;
};

// A 1x1 focusable view with no highlight: where focus waits while a whole screen is rebuilt.
brls::Box* focusParking();

// Empties `box` and refills it. If focus was inside, it moves to `fallbackFocus` (which must live outside `box`)
// first, then to the first focusable view of the new content.
void rebuild(brls::Box* box, brls::View* fallbackFocus, const std::function<void(brls::Box*)>& fill);

// While one lives, views added or changed lay the screen out once, at its end, instead of each time (borealis lays
// the whole tree out after every change: adding 16 tiles to a long list did it 16 times). Not around focus changes,
// which scroll by the layout.
class LayoutBatch
{
  public:
    LayoutBatch() { brls::View::beginLayoutBatch(); }
    ~LayoutBatch() { brls::View::endLayoutBatch(); }
    LayoutBatch(const LayoutBatch&)            = delete;
    LayoutBatch& operator=(const LayoutBatch&) = delete;
};

// While one lives, new views skip registering their XML attributes (borealis registers about a hundred per view,
// most of what a Box or Label costs to make). Only around views built in code that are never given XML: no
// brls::Button, Header, Dropdown or other view inflated from XML.
class PlainViews
{
  public:
    PlainViews() { brls::View::registerXMLAttributes = false; }
    ~PlainViews() { brls::View::registerXMLAttributes = before; }
    PlainViews(const PlainViews&)            = delete;
    PlainViews& operator=(const PlainViews&) = delete;

  private:
    bool before = brls::View::registerXMLAttributes;
};

// Set to false when the owning view is deleted; callbacks from other threads check it.
using AliveFlag = std::shared_ptr<bool>;

// The initials tile, showing the image at `url` instead once it is ready. The image is fetched, decoded and shrunk
// on a background thread the first time the tile is drawn, so a long list only works on the icons that come on screen.
brls::Box* remoteIcon(const std::string& url, const std::string& title, const std::string& id, float size, AliveFlag alive);

// The image at `url`, `height` tall; a faint panel keeps its place while it loads, gone if there is none or it fails.
brls::Box* remoteBanner(const std::string& url, float height, AliveFlag alive);

// Runs `work` on a new thread, then `done` on the UI thread if `alive` is still true.
template <typename Result>
void background(AliveFlag alive, std::function<Result()> work, std::function<void(Result)> done)
{
    runInBackground([alive, work = std::move(work), done = std::move(done)] {
        Result result = work();
        brls::sync([alive, done, result = std::move(result)] {
            if (*alive)
                done(result);
        });
    });
}

// As background, on runQueued's few threads, newest first.
template <typename Result>
void queued(AliveFlag alive, std::function<Result()> work, std::function<void(Result)> done)
{
    runQueued([alive, work = std::move(work), done = std::move(done)] {
        Result result = work();
        brls::sync([alive, done, result = std::move(result)] {
            if (*alive)
                done(result);
        });
    });
}

} // namespace pz::ui
