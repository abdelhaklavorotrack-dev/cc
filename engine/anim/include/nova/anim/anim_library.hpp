#pragma once

// Property registry + library of Actions + evaluator. The core knows nothing about the editor: the
// editor registers accessors for its own data (CraftEntity, lights, camera...) and hands the
// evaluator a resolver that turns an owner GUID into an opaque pointer.

#include "nova/anim/anim_types.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace nova::anim {

enum class PropType : u8 { Float, Bool, Int, Vec3, Color3, Quat };

struct PropDesc {
    std::string path;    // "transform.location", "light.intensity"
    std::string label;   // "Location"
    std::string group;   // "Object Transforms" (F-Curve group in the Dope Sheet)
    PropType type = PropType::Float;
    u8 components = 1;   // 1..4
    f32 soft_min = 0.0f;
    f32 soft_max = 0.0f; // soft_min == soft_max -> unbounded
    bool is_angle = false; // curve values are RADIANS (Blender parity); Euler filter applies
    bool discrete = false; // Bool / Int / Enum: curve is forced to Constant interpolation
    // Accessors take the opaque owner the resolver returned (the editor passes its entity pointer).
    f32 (*get)(const void* owner, u8 index) = nullptr;
    void (*set)(void* owner, u8 index, f32 value) = nullptr;
    // Which owners may animate this property: 0 = any, otherwise the editor's own kind mask.
    u32 owner_mask = 0;
};

class PropertyRegistry {
public:
    // Returns the property id (index), stable for the session.
    u32 add(PropDesc d) {
        descs_.push_back(std::move(d));
        return static_cast<u32>(descs_.size() - 1);
    }
    [[nodiscard]] const PropDesc* get(u32 id) const noexcept { return id < descs_.size() ? &descs_[id] : nullptr; }
    [[nodiscard]] i32 find_id(std::string_view path) const noexcept {
        for (usize i = 0; i < descs_.size(); ++i) if (descs_[i].path == path) return static_cast<i32>(i);
        return -1;
    }
    [[nodiscard]] const std::vector<PropDesc>& all() const noexcept { return descs_; }
private:
    std::vector<PropDesc> descs_;
};

struct Marker {
    Frame frame = 1.0;
    std::string name;
    u64 camera_guid = 0;
    bool selected = false;
};

// One per animated owner.
struct AnimData {
    enum class Blend : u8 { Replace, Combine, Add, Subtract, Multiply };
    u64 owner_guid = 0; // CraftEntity::guid; 0 = the world (sky, sun)
    u64 action_id = 0;  // 0 = none
    f32 influence = 1.0f;
    Blend blend = Blend::Replace;
    bool mute = false;
};

struct AnimLibrary {
    std::vector<Action> actions;
    std::vector<AnimData> bindings;
    std::vector<Marker> markers;
    SceneTime time;
    u64 next_action_id = 1;
    u64 revision = 0; // bumped on every edit; used by Undo to skip unchanged snapshots

    [[nodiscard]] Action* find_action(u64 id) noexcept {
        for (Action& a : actions) if (a.id == id) return &a;
        return nullptr;
    }
    [[nodiscard]] const Action* find_action(u64 id) const noexcept {
        for (const Action& a : actions) if (a.id == id) return &a;
        return nullptr;
    }
    [[nodiscard]] AnimData* find_binding(u64 owner_guid) noexcept {
        for (AnimData& b : bindings) if (b.owner_guid == owner_guid) return &b;
        return nullptr;
    }
    [[nodiscard]] const AnimData* find_binding(u64 owner_guid) const noexcept {
        for (const AnimData& b : bindings) if (b.owner_guid == owner_guid) return &b;
        return nullptr;
    }
    // Binding + action for an owner, created on demand (name = "<owner_name>Action").
    Action& ensure_action(u64 owner_guid, std::string_view owner_name);
    void clear() { actions.clear(); bindings.clear(); markers.clear(); time = {}; next_action_id = 1; ++revision; }
    [[nodiscard]] bool empty() const noexcept { return actions.empty() && markers.empty(); }
};

// ---- Keying / reading --------------------------------------------------------------------------

// Insert a key on one component of one property at `frame` with the value `owner` currently has.
// Returns false when the property is unknown or has no accessors.
bool insert_key(AnimLibrary& lib, const PropertyRegistry& reg, u64 owner_guid, std::string_view owner_name,
                void* owner, u32 prop_id, u8 component, Frame frame);
// Remove the key of one component on `frame`. Drops the curve when it becomes empty.
bool delete_key(AnimLibrary& lib, u64 owner_guid, u32 prop_id, u8 component, Frame frame);

enum class KeyState : u8 { None, Animated, KeyedHere };
// State of one component of a property at `frame` (drives the Inspector field colour).
[[nodiscard]] KeyState key_state(const AnimLibrary& lib, u64 owner_guid, u32 prop_id, u8 component, Frame frame) noexcept;

// ---- Evaluation --------------------------------------------------------------------------------

struct OwnerResolver {
    void* ctx = nullptr;
    void* (*fn)(void* ctx, u64 owner_guid) = nullptr; // returns nullptr when the owner no longer exists
};

struct EvalStats {
    u32 curves = 0;
    u32 written = 0; // components whose value actually changed
};

// Evaluate every binding at `frame` and write the results through the registry accessors.
// Allocation free. Values equal to the current one are not written (cheap change detection).
EvalStats evaluate(const AnimLibrary& lib, const PropertyRegistry& reg, Frame frame, OwnerResolver resolver) noexcept;

// ---- Curve utilities used by the editor --------------------------------------------------------

// Make rotation keys continuous: shift each key by multiples of 2*pi so that it differs from the
// previous one by at most pi.
void euler_filter(FCurve& c);

} // namespace nova::anim
