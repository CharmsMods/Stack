#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace Stack::BurstEngine {
class WindowSession;
class ThumbnailCache;
struct WindowState;
struct SelectionResult;

// Holds only the editable draft of the currently shown preflight. No queue
// mutation until the user chooses to merge all, revise the set, or cancel.
class MergeSelectionReview {
public:
    void Draw(WindowSession&, ThumbnailCache&);
private:
    struct Row { std::string name, path, issue; };
    void Open(const WindowState&, const SelectionResult&);
    std::vector<Row> rows_;
    std::vector<bool> exclude_;
    std::string otherIssues_;
    std::uint64_t owner_ = 0;
    std::size_t inspect_ = 0, kept_ = 0;
    bool preview_ = false;
};
}
