#include "nova/editor/snapshot_history.hpp"

#include <utility>

namespace nova::editor {

void SnapshotHistory::reset(std::string initial) {
    undo_.clear();
    redo_.clear();
    current_ = std::move(initial);
    extending_ = false;
}

bool SnapshotHistory::observe(std::string_view current, std::string_view label) {
    if (current == current_) {
        extending_ = false;
        return false;
    }
    if (extending_ && !undo_.empty()) {
        undo_.back().after.assign(current);
    } else {
        undo_.push_back(Step{std::string(label), current_, std::string(current)});
        if (undo_.size() > max_depth_) undo_.erase(undo_.begin());
    }
    redo_.clear();
    current_.assign(current);
    extending_ = true;
    return true;
}

std::optional<std::string> SnapshotHistory::undo() {
    if (undo_.empty()) return std::nullopt;
    Step s = std::move(undo_.back());
    undo_.pop_back();
    current_ = s.before;
    extending_ = false;
    std::string out = s.before;
    redo_.push_back(std::move(s));
    return out;
}

std::optional<std::string> SnapshotHistory::redo() {
    if (redo_.empty()) return std::nullopt;
    Step s = std::move(redo_.back());
    redo_.pop_back();
    current_ = s.after;
    extending_ = false;
    std::string out = s.after;
    undo_.push_back(std::move(s));
    return out;
}

} // namespace nova::editor
