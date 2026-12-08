#pragma once

// GPU-independent LRU key tracker used by the thumbnail cache. Lives in its own header so editor code and
// tests can use it without pulling in renderer/RHI headers (thumbnail_cache.hpp needs both).

#include "nova/core/types.hpp"

#include <algorithm>
#include <list>
#include <unordered_map>
#include <vector>

namespace nova::editor {

class ThumbnailLruTracker {
public:
    explicit ThumbnailLruTracker(usize capacity = 128) : capacity_(std::max<usize>(1, capacity)) {}

    // Marks `key` as most-recently-used; returns evicted keys (if any) when exceeding capacity.
    std::vector<u64> touch_or_insert(u64 key) {
        std::vector<u64> evicted;
        if (const auto it = pos_.find(key); it != pos_.end()) {
            order_.splice(order_.begin(), order_, it->second);
            return evicted;
        }
        order_.push_front(key);
        pos_[key] = order_.begin();
        while (order_.size() > capacity_) {
            const u64 old_key = order_.back();
            order_.pop_back();
            pos_.erase(old_key);
            evicted.push_back(old_key);
        }
        return evicted;
    }

    void erase(u64 key) {
        if (const auto it = pos_.find(key); it != pos_.end()) {
            order_.erase(it->second);
            pos_.erase(it);
        }
    }

    void clear() {
        order_.clear();
        pos_.clear();
    }

    [[nodiscard]] usize size() const noexcept { return order_.size(); }
    [[nodiscard]] usize capacity() const noexcept { return capacity_; }
    [[nodiscard]] bool contains(u64 key) const noexcept { return pos_.contains(key); }

private:
    usize capacity_ = 128;
    std::list<u64> order_;
    std::unordered_map<u64, std::list<u64>::iterator> pos_;
};

} // namespace nova::editor
