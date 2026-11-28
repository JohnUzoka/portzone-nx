#pragma once

#include <chrono>
#include <map>
#include <memory>

#include <borealis.hpp>

#include "catalog.hpp"
#include "ui/widgets.hpp"

namespace pz::ui
{

// Tab contents kept while another tab is shown (LazyTab in home.cpp). It deletes the ones it holds; by the time it
// goes, every one of them has been taken out of its tab.
struct TabCache
{
    std::map<int, brls::View*> views; // by tab
    ~TabCache();
};

// The first screen: Browse, Installed and About in the sidebar. Y reloads the port list.
class HomeActivity : public brls::Activity
{
  public:
    ~HomeActivity() override;

    brls::View* createContentView() override;
    void onContentAvailable() override;
    // Back from a port's page: ports re-read the SD card, and an update check that missed some games runs again.
    void onResume() override;

  private:
    void load();
    void showCatalog(int tab);
    // New releases of the games PortZone installed, after the port list is shown. When GitHub didn't answer for some
    // (offline at start, its hourly limit), coming back to this screen tries again, at most every two minutes.
    void checkPortUpdates();
    // "Installed (2)" while games have updates.
    void markInstalledTab();
    void showError(const std::string& error);
    void chooseTheme();
    void recolorFrame();

    brls::AppletFrame* frame = nullptr;
    brls::TabFrame* tabs     = nullptr;
    std::shared_ptr<TabCache> tabCache;
    brls::Box* root          = nullptr;
    brls::Box* parking       = nullptr; // holds focus while root is rebuilt
    bool loading             = false;
    bool checkingPorts       = false;
    std::chrono::steady_clock::time_point retryPortCheck = std::chrono::steady_clock::time_point::max();
    AliveFlag alive          = std::make_shared<bool>(true);
};

} // namespace pz::ui
