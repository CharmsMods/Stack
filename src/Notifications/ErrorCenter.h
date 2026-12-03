#pragma once
#include "ErrorHistory.h"
#include <imgui.h>

namespace Stack::Notifications {
struct PresentationContext;
class ErrorCenter {
  public:
    explicit ErrorCenter(std::filesystem::path path) : history(std::move(path)) {
    }
    void Open() {
        requested_ = true;
        history.Refresh();
    }
    bool Draw(const PresentationContext &);
    ImVec4 LogoInk(ImVec4 normal);
    ErrorHistory history;

  private:
    bool requested_ = false, open_ = false;
    std::uint64_t seen_ = 0, pulseSequence_ = 0;
    double pulseStart_ = 0;
    std::shared_ptr<const ErrorSnapshot> snapshot_;
    struct RowLabel {
        size_t end;
        std::string occurrences;
    };
    std::vector<RowLabel> labels_;
    std::string detailsHeader_;
    int selected_ = 0;
};
}
