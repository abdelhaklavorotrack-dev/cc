#pragma once

// Index-based editor references (selection, Actor Studio binding, ...) break whenever the entity vector is
// rebuilt: delete, undo/redo, Play stop, scene reload. Capture the guids before the change and re-resolve after;
// a reference to an entity that no longer exists becomes -1 instead of silently pointing at a neighbour.

#include "nova/core/types.hpp"

#include <span>
#include <unordered_map>
#include <vector>

namespace nova::editor {

class GuidIndex {
public:
    GuidIndex() = default;
    explicit GuidIndex(std::span<const u64> guids) {
        map_.reserve(guids.size());
        for (usize i = 0; i < guids.size(); ++i) {
            if (guids[i] != 0u) map_.try_emplace(guids[i], static_cast<int>(i)); // first wins on duplicates
        }
    }
    [[nodiscard]] int index_of(u64 guid) const noexcept {
        if (guid == 0u) return -1;
        const auto it = map_.find(guid);
        return it == map_.end() ? -1 : it->second;
    }

private:
    std::unordered_map<u64, int> map_;
};

// Guid of `old_index` in `old_guids`, or 0 when out of range.
[[nodiscard]] inline u64 guid_at(std::span<const u64> old_guids, int old_index) noexcept {
    return (old_index >= 0 && static_cast<usize>(old_index) < old_guids.size()) ? old_guids[static_cast<usize>(old_index)] : 0u;
}

// New index of the entity that was at `old_index`, or -1 when it is gone.
[[nodiscard]] inline int remap_index(int old_index, std::span<const u64> old_guids, const GuidIndex& now) noexcept {
    return now.index_of(guid_at(old_guids, old_index));
}

} // namespace nova::editor
