#pragma once

// Canonical names for the engine's own log channels (spec P1-11). Use these instead of string literals in
// engine modules so NOVA_LOG specs and per-channel levels have a stable vocabulary. Apps may use their own
// names; channel levels are case-insensitive either way.

#include <string_view>

namespace nova::log::channel {

inline constexpr std::string_view Core = "Core";
inline constexpr std::string_view Memory = "Memory";
inline constexpr std::string_view Jobs = "Jobs";
inline constexpr std::string_view Platform = "Platform";
inline constexpr std::string_view Rhi = "RHI";
inline constexpr std::string_view Renderer = "Renderer";
inline constexpr std::string_view Physics = "Physics";
inline constexpr std::string_view Audio = "Audio";
inline constexpr std::string_view Scripting = "Lua";
inline constexpr std::string_view Animation = "Anim";
inline constexpr std::string_view Assets = "Assets";
inline constexpr std::string_view World = "World";
inline constexpr std::string_view Editor = "Editor";
inline constexpr std::string_view Ui = "UI";

} // namespace nova::log::channel
