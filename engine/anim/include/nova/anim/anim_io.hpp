#pragma once

// Compact JSON (de)serialisation of an AnimLibrary: the "animation" block of a .nova.json scene
// and standalone `.nova.anim.json` action files. Property paths, not ids, are stored so files
// survive changes to the registry; unknown paths are preserved (FCurve::unresolved_path).

#include "nova/anim/anim_library.hpp"

#include <string>
#include <string_view>

namespace nova::anim {

// Returns one JSON object ("{ ... }", no trailing newline) holding fps, range, markers, actions and bindings.
[[nodiscard]] std::string to_json(const AnimLibrary& lib, const PropertyRegistry& reg);

// Parses the object produced by to_json. On failure `lib` is left untouched and false is returned.
[[nodiscard]] bool from_json(std::string_view json, AnimLibrary& lib, const PropertyRegistry& reg);

// Finds the value of top-level key `"animation"` inside a whole scene document and returns the
// object text ("{...}") or an empty view. Brace matching is string-aware.
[[nodiscard]] std::string_view extract_animation_block(std::string_view scene_json) noexcept;

} // namespace nova::anim
