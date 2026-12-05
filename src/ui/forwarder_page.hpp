#pragma once

#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <borealis.hpp>

#include "forwarder.hpp"
#include "installer.hpp"
#include "ui/widgets.hpp"

namespace pz::ui
{

class ForwarderActivity : public brls::Activity
{
  public:
    explicit ForwarderActivity(std::string id);
    ~ForwarderActivity() override;
    brls::View* createContentView() override;
    void onContentAvailable() override;

  private:
    void load();
    void fill();
    void confirm(bool removing);
    void start(bool removing);
    void poll();

    std::string id, title, author, message;
    std::vector<std::string> binaries;
    size_t binaryIndex = 0;
    int addressBits = 36;
    int cpuCores = 3;
    bool loading = true;
    AliveFlag alive = std::make_shared<bool>(true);
    std::optional<forwarder::Record> record;
    std::shared_ptr<Job> job;
    brls::Box* intro = nullptr;
    brls::Box* options = nullptr;
};

} // namespace pz::ui
