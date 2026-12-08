#pragma once

// Undo history for any document that can be captured as a string (e.g. a serialized ActorAsset).
// The host calls observe(current) once per frame after its UI ran; the history detects changes by value, so
// every widget, present and future, is covered without per-widget undo calls.
//
// Rules (tests/editor_tests.cpp):
//  - Changes on consecutive frames extend one step (a slider drag = one undo step); a frame without change ends it.
//  - undo()/redo() return the state to apply; applying it and observing it again records nothing.
//  - A new change after undo() discards the redo branch. Depth is bounded (oldest steps dropped).

#include "nova/core/types.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace nova::editor {

class SnapshotHistory {
public:
    explicit SnapshotHistory(usize max_depth = 100) : max_depth_(max_depth == 0 ? 1 : max_depth) {}

    // New document: clears history and sets the baseline.
    void reset(std::string initial);

    // Returns true when a step was started or extended this frame.
    bool observe(std::string_view current, std::string_view label);

    [[nodiscard]] std::optional<std::string> undo();
    [[nodiscard]] std::optional<std::string> redo();

    [[nodiscard]] bool can_undo() const noexcept { return !undo_.empty(); }
    [[nodiscard]] bool can_redo() const noexcept { return !redo_.empty(); }
    [[nodiscard]] usize depth() const noexcept { return undo_.size(); }
    [[nodiscard]] std::string_view undo_label() const noexcept {
        return undo_.empty() ? std::string_view{} : std::string_view(undo_.back().label);
    }
    [[nodiscard]] std::string_view redo_label() const noexcept {
        return redo_.empty() ? std::string_view{} : std::string_view(redo_.back().label);
    }

private:
    struct Step {
        std::string label;
        std::string before;
        std::string after;
    };
    std::vector<Step> undo_;
    std::vector<Step> redo_;
    std::string current_;
    usize max_depth_;
    bool extending_ = false;
};

} // namespace nova::editor
