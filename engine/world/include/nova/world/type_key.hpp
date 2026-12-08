#pragma once

// Stable identities shared by the event bus, the component registry and plugins.

#include "nova/core/types.hpp"

#include <string_view>

namespace nova::world {

// Hashed name ("nova.Health", "nova.event.OnHit", "stealth.NoiseEmitter"). 64-bit FNV-1a: stable across runs,
// builds and platforms, so keys can be compared without strings and stored in files if needed.
struct TypeKey {
    u64 hash = 0; // 0 = invalid / "any"

    constexpr TypeKey() = default;
    constexpr explicit TypeKey(std::string_view name) noexcept : hash(fnv1a(name)) {}

    [[nodiscard]] static constexpr u64 fnv1a(std::string_view s) noexcept {
        u64 h = 1469598103934665603ull;
        for (char c : s) {
            h ^= static_cast<unsigned char>(c);
            h *= 1099511628211ull;
        }
        return h;
    }
    [[nodiscard]] constexpr bool valid() const noexcept { return hash != 0; }
    friend constexpr bool operator==(TypeKey, TypeKey) noexcept = default;
};

struct TypeKeyHash {
    [[nodiscard]] usize operator()(TypeKey k) const noexcept { return static_cast<usize>(k.hash); }
};

// Matches CraftEntity::guid / ActorCommandMessage::target_guid. 0 = none.
using PersistentId = u64;

// Owner of registrations and subscriptions. 0 = engine core; plugins get ids > 0 and are removed by owner.
using PluginId = u32;
inline constexpr PluginId kCorePlugin = 0u;

} // namespace nova::world
