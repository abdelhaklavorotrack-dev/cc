#pragma once

// =====================================================================================
//  NOVA PRISM :: nova::gameplay::actor :: .nova.actor.json IO + Legacy Prefab Migration
//
//  Reading: NOVA_ACTOR files go through a real JSON parser (any formatting / key order). Files that are
//  not valid JSON fall back to the original line reader, and frozen legacy NOVA_SMART_ACTOR prefabs keep
//  their original migration path, so everything that loaded before still loads identically.
//  Unknown components and top-level sections are preserved (ActorAsset::unknown_*), never dropped.
// =====================================================================================

#include "nova/gameplay/actor/actor_asset.hpp"

#include <filesystem>
#include <string>
#include <string_view>

namespace nova::gameplay::actor {

inline constexpr u32 kActorFormatVersion = 2;

struct ActorLoadReport {
    u32 file_version = 0;
    bool used_json_parser = false;   // false = legacy line reader (old prefab or non-JSON file)
    bool newer_than_build = false;   // file_version > kActorFormatVersion: loaded best-effort
    usize unknown_components = 0;
    usize unknown_fields = 0;
    std::string error{};             // set when loading fails
};

[[nodiscard]] std::string serialize_actor_json(const ActorAsset& asset);
[[nodiscard]] bool deserialize_actor_json(std::string_view json, ActorAsset& out_asset);
[[nodiscard]] bool deserialize_actor_json(std::string_view json, ActorAsset& out_asset, ActorLoadReport* report);

[[nodiscard]] bool save_actor_file(const std::filesystem::path& path, const ActorAsset& asset);
[[nodiscard]] bool load_actor_file(const std::filesystem::path& path, ActorAsset& out_asset);
[[nodiscard]] bool load_actor_file(const std::filesystem::path& path, ActorAsset& out_asset, ActorLoadReport* report);

namespace detail {
// The original line-oriented reader. Still used for legacy prefabs and non-JSON input; exposed for tests.
[[nodiscard]] bool deserialize_actor_lines(std::string_view json, ActorAsset& out_asset);
} // namespace detail

} // namespace nova::gameplay::actor
