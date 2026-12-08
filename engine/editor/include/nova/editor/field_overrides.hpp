#pragma once

// Per-field prefab overrides for a plain struct: which fields a scene instance changed on purpose.
//
// The mask is sticky: once a field differs from its prefab it stays overridden (even if later set back to the
// prefab value) until reverted explicitly. Fields that are not overridden follow the prefab whenever it changes.
// Field keys are persisted in scene files, so they must never be renamed.

#include "nova/core/types.hpp"

#include <span>
#include <string>
#include <string_view>

namespace nova::editor {

using OverrideMask = u64;
inline constexpr usize kMaxOverrideFields = 64;

template <class T>
struct OverrideField {
    std::string_view key;   // stable on-disk name
    std::string_view label; // UI name
    bool (*same)(const T& a, const T& b);
    void (*copy)(T& dst, const T& src);
};

[[nodiscard]] constexpr OverrideMask override_bit(usize i) noexcept { return OverrideMask{1} << i; }

// Adds every field where `inst` differs from `prefab` to `mask`.
template <class T>
[[nodiscard]] OverrideMask detect_overrides(std::span<const OverrideField<T>> fields, const T& inst, const T& prefab,
                                            OverrideMask mask) {
    for (usize i = 0; i < fields.size() && i < kMaxOverrideFields; ++i) {
        if (!fields[i].same(inst, prefab)) mask |= override_bit(i);
    }
    return mask;
}

// Copies every non-overridden field from `prefab` into `inst`; returns how many values actually changed.
template <class T>
usize merge_from_prefab(std::span<const OverrideField<T>> fields, T& inst, const T& prefab, OverrideMask mask) {
    usize changed = 0;
    for (usize i = 0; i < fields.size() && i < kMaxOverrideFields; ++i) {
        if ((mask & override_bit(i)) != 0u) continue;
        if (!fields[i].same(inst, prefab)) {
            fields[i].copy(inst, prefab);
            ++changed;
        }
    }
    return changed;
}

template <class T>
void revert_override(std::span<const OverrideField<T>> fields, T& inst, const T& prefab, OverrideMask& mask, usize i) {
    if (i >= fields.size() || i >= kMaxOverrideFields) return;
    fields[i].copy(inst, prefab);
    mask &= ~override_bit(i);
}

// "key_a,key_b" in table order.
template <class T>
[[nodiscard]] std::string override_mask_to_keys(std::span<const OverrideField<T>> fields, OverrideMask mask) {
    std::string out;
    for (usize i = 0; i < fields.size() && i < kMaxOverrideFields; ++i) {
        if ((mask & override_bit(i)) == 0u) continue;
        if (!out.empty()) out.push_back(',');
        out.append(fields[i].key);
    }
    return out;
}

// Unknown keys (fields removed in a newer build) are ignored.
template <class T>
[[nodiscard]] OverrideMask override_keys_to_mask(std::span<const OverrideField<T>> fields, std::string_view keys) {
    OverrideMask mask = 0;
    while (!keys.empty()) {
        const usize comma = keys.find(',');
        const std::string_view k = keys.substr(0, comma);
        for (usize i = 0; i < fields.size() && i < kMaxOverrideFields; ++i) {
            if (fields[i].key == k) {
                mask |= override_bit(i);
                break;
            }
        }
        if (comma == std::string_view::npos) break;
        keys.remove_prefix(comma + 1);
    }
    return mask;
}

[[nodiscard]] constexpr usize override_count(OverrideMask mask) noexcept {
    usize n = 0;
    for (; mask != 0u; mask &= mask - 1u) ++n;
    return n;
}

} // namespace nova::editor
