#pragma once

#include "nova/rhi/rhi.hpp"

#include <chrono>

namespace nova::renderer {

// Holds the render-target extent steady while the window or the editor viewport is being dragged, so the
// renderer reallocates its full-resolution targets ONCE when the size settles instead of on every frame.
// Each reallocation means 40+ full-res textures, a DLSS feature re-creation and a full history reset; doing it
// per frame during a drag thrashes VRAM and stalls the GPU. The final present samples by UV, so the held image
// is simply stretched into the new viewport for the ~0.2 s the drag lasts.
class ResizeDebounce {
public:
    // wanted: the extent the viewport asks for this frame. have_targets: the renderer already owns targets.
    // bypass: apply `wanted` immediately (captures, first frame). Returns the extent to allocate/render at.
    rhi::Extent update(rhi::Extent wanted, bool have_targets, bool bypass) noexcept {
        const auto now = std::chrono::steady_clock::now();
        if (bypass || !have_targets || stable_.width == 0u || stable_.height == 0u) {
            stable_ = pending_ = wanted;
            since_ = now;
            return wanted;
        }
        if (same(wanted, stable_)) {
            pending_ = wanted;
            return stable_;
        }
        if (!same(wanted, pending_)) {
            pending_ = wanted;
            since_ = now;
        }
        if (now - since_ >= kSettle) {
            stable_ = wanted;
        }
        return stable_;
    }
    [[nodiscard]] bool settling() const noexcept { return !same(pending_, stable_); }

private:
    static bool same(rhi::Extent a, rhi::Extent b) noexcept { return a.width == b.width && a.height == b.height; }
    static constexpr std::chrono::milliseconds kSettle{200};
    rhi::Extent stable_{};
    rhi::Extent pending_{};
    std::chrono::steady_clock::time_point since_{};
};

} // namespace nova::renderer
