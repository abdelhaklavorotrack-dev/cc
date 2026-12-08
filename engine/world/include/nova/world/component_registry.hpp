#pragma once

// Data-driven component catalogue. Every component type (the 12 built-in actor components and, later, plugin
// components) is described here once: name, owner, schema version and editable fields. Inspector, Actor Studio
// tabs, serialization and plugins read this instead of hard-coded lists.
//
// Rules (tested in tests/world_tests.cpp):
//  - Names are "<namespace>.<Name>" using [A-Za-z0-9_.]; "nova.*" is reserved for the engine (owner 0).
//  - Names and file tags are unique; a duplicate registration is rejected and changes nothing.
//  - unregister_owner(plugin) removes exactly that plugin's types and bumps epoch().
//  - list() is sorted by name, so every UI built from it is deterministic.

#include "nova/world/type_key.hpp"

#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace nova::world {

enum class FieldType : u8 { F32 = 0, Bool, Int, String, Vec3 };

struct FieldDesc {
    std::string name{};   // key in the component's JSON record
    std::string label{};  // UI label
    FieldType type = FieldType::F32;
    f32 min = 0.0f;       // numeric range for sliders (min == max: unbounded)
    f32 max = 0.0f;
    std::string unit{};   // "m", "kg", "s", "deg", "HP"
};

struct ComponentTypeInfo {
    std::string name{};      // "nova.Health"
    std::string file_tag{};  // "comp" value in .nova.actor.json ("health"); defaults to name
    std::string label{};     // UI label ("Health")
    std::string category{};  // UI grouping
    u32 schema_version = 1;
    PluginId owner = kCorePlugin;
    std::vector<FieldDesc> fields{};
    TypeKey key{};           // filled by register_type

    [[nodiscard]] const FieldDesc* field(std::string_view field_name) const noexcept {
        for (const auto& f : fields) if (f.name == field_name) return &f;
        return nullptr;
    }
};

enum class RegisterResult : u8 { Ok = 0, InvalidName, DuplicateName, DuplicateFileTag, ReservedNamespace };

[[nodiscard]] const char* register_result_name(RegisterResult r) noexcept;
[[nodiscard]] bool is_valid_type_name(std::string_view name) noexcept;

class ComponentRegistry {
public:
    RegisterResult register_type(ComponentTypeInfo info);
    usize unregister_owner(PluginId owner);

    [[nodiscard]] const ComponentTypeInfo* find(TypeKey key) const noexcept;
    [[nodiscard]] const ComponentTypeInfo* find(std::string_view name) const noexcept;
    [[nodiscard]] const ComponentTypeInfo* find_by_file_tag(std::string_view tag) const noexcept;
    [[nodiscard]] std::vector<const ComponentTypeInfo*> list() const;

    [[nodiscard]] usize size() const noexcept { return types_.size(); }
    [[nodiscard]] u64 epoch() const noexcept { return epoch_; } // changes on every (un)registration

private:
    std::unordered_map<TypeKey, ComponentTypeInfo, TypeKeyHash> types_;
    u64 epoch_ = 1;
};

} // namespace nova::world
