#pragma once

// Instance overrides: what a scene instance changed relative to the asset it came from.
//
//   overrides = compute_property_overrides(old_asset, instance_view)
//   instance' = apply_property_overrides(new_asset, overrides)
//
// When the asset is edited and re-synced, fields the instance overrode keep the instance's value and every other
// field takes the new asset value (Unity/Unreal prefab semantics). Works on the JSON form of components, so all
// built-in components and unknown/plugin components are covered without per-field code.
//
// Paths are "<comp tag>.<key>" (e.g. "health.max_hp", "stealth.NoiseEmitter.radius"); values are JSON text.
// Scope: single-record components. Multi-record parts/slots (visual_part, audio_slot, vfx_slot), adding or
// removing whole components, identity and graph rules are not overridable per instance.

#include "nova/gameplay/actor/actor_asset.hpp"

#include <map>
#include <string>
#include <string_view>

namespace nova::gameplay::actor {

struct ActorPropertyOverrides {
    std::map<std::string, std::string> values; // ordered => deterministic files and diffs

    [[nodiscard]] bool empty() const noexcept { return values.empty(); }
    [[nodiscard]] usize size() const noexcept { return values.size(); }
    [[nodiscard]] bool has(std::string_view path) const { return values.contains(std::string(path)); }
};

[[nodiscard]] ActorPropertyOverrides compute_property_overrides(const ActorAsset& base, const ActorAsset& instance);

// Overrides whose component is missing from `base`, or whose value type no longer matches, are skipped and
// counted in `out_dropped`.
[[nodiscard]] ActorAsset apply_property_overrides(const ActorAsset& base, const ActorPropertyOverrides& overrides,
                                                  usize* out_dropped = nullptr);

// Compact JSON object text, for storing overrides with a scene instance.
[[nodiscard]] std::string serialize_property_overrides(const ActorPropertyOverrides& overrides);
[[nodiscard]] bool parse_property_overrides(std::string_view text, ActorPropertyOverrides& out);

} // namespace nova::gameplay::actor
