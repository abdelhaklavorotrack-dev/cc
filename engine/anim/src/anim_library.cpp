#include "nova/anim/anim_library.hpp"

#include <algorithm>
#include <cmath>

namespace nova::anim {

Action& AnimLibrary::ensure_action(u64 owner_guid, std::string_view owner_name) {
    if (AnimData* b = find_binding(owner_guid)) {
        if (Action* a = find_action(b->action_id)) return *a;
    }
    Action a;
    a.id = next_action_id++;
    a.name = std::string(owner_name) + "Action";
    actions.push_back(std::move(a));
    const u64 id = actions.back().id;
    if (AnimData* b = find_binding(owner_guid)) {
        b->action_id = id;
    } else {
        AnimData b2;
        b2.owner_guid = owner_guid;
        b2.action_id = id;
        bindings.push_back(b2);
    }
    ++revision;
    return actions.back();
}

bool insert_key(AnimLibrary& lib, const PropertyRegistry& reg, u64 owner_guid, std::string_view owner_name,
                void* owner, u32 prop_id, u8 component, Frame frame) {
    const PropDesc* d = reg.get(prop_id);
    if (!d || !d->get || owner == nullptr || component >= d->components) return false;
    Action& act = lib.ensure_action(owner_guid, owner_name);
    FCurve* c = act.find(prop_id, component);
    if (!c) {
        FCurve nc;
        nc.prop_id = prop_id;
        nc.array_index = component;
        nc.group = d->group;
        act.curves.push_back(std::move(nc));
        c = &act.curves.back();
    }
    const f32 v = d->get(owner, component);
    c->insert(frame, v, d->discrete ? Interp::Constant : Interp::Bezier);
    ++lib.revision;
    return true;
}

bool delete_key(AnimLibrary& lib, u64 owner_guid, u32 prop_id, u8 component, Frame frame) {
    AnimData* b = lib.find_binding(owner_guid);
    if (!b) return false;
    Action* act = lib.find_action(b->action_id);
    if (!act) return false;
    FCurve* c = act->find(prop_id, component);
    if (!c) return false;
    const i32 idx = c->find_key(frame);
    if (idx < 0) return false;
    c->remove_key(idx);
    if (c->keys.empty()) {
        const usize pos = static_cast<usize>(c - act->curves.data());
        act->curves.erase(act->curves.begin() + static_cast<std::ptrdiff_t>(pos));
    }
    ++lib.revision;
    return true;
}

KeyState key_state(const AnimLibrary& lib, u64 owner_guid, u32 prop_id, u8 component, Frame frame) noexcept {
    const AnimData* b = lib.find_binding(owner_guid);
    if (!b) return KeyState::None;
    const Action* act = lib.find_action(b->action_id);
    if (!act) return KeyState::None;
    const FCurve* c = act->find(prop_id, component);
    if (!c || c->keys.empty()) return KeyState::None;
    return c->find_key(frame) >= 0 ? KeyState::KeyedHere : KeyState::Animated;
}

EvalStats evaluate(const AnimLibrary& lib, const PropertyRegistry& reg, Frame frame, OwnerResolver resolver) noexcept {
    EvalStats st;
    if (resolver.fn == nullptr) return st;
    for (const AnimData& b : lib.bindings) {
        if (b.mute || b.action_id == 0) continue;
        const Action* act = lib.find_action(b.action_id);
        if (!act) continue;
        void* owner = resolver.fn(resolver.ctx, b.owner_guid);
        if (owner == nullptr) continue;
        for (const FCurve& c : act->curves) {
            if (c.mute || c.keys.empty()) continue;
            const PropDesc* d = reg.get(c.prop_id);
            if (!d || !d->set || !d->get || c.array_index >= d->components) continue;
            ++st.curves;
            f32 v = c.eval(frame);
            if (d->discrete) v = std::round(v);
            if (b.influence < 1.0f - 1e-6f || b.blend != AnimData::Blend::Replace) {
                const f32 cur = d->get(owner, c.array_index);
                switch (b.blend) {
                    case AnimData::Blend::Replace:  v = cur + (v - cur) * b.influence; break;
                    case AnimData::Blend::Add:      v = cur + v * b.influence; break;
                    case AnimData::Blend::Subtract: v = cur - v * b.influence; break;
                    case AnimData::Blend::Multiply: v = cur * (1.0f - b.influence) + cur * v * b.influence; break;
                    case AnimData::Blend::Combine:  v = cur + v * b.influence; break;
                }
            }
            if (std::abs(d->get(owner, c.array_index) - v) > 1e-7f) {
                d->set(owner, c.array_index, v);
                ++st.written;
            }
        }
    }
    return st;
}

void euler_filter(FCurve& c) {
    constexpr f32 kTwoPi = 6.28318530717958647692f;
    constexpr f32 kPi = 3.14159265358979323846f;
    for (usize i = 1; i < c.keys.size(); ++i) {
        const f32 prev = c.keys[i - 1].co.y;
        f32& cur = c.keys[i].co.y;
        const f32 d = cur - prev;
        if (std::abs(d) > kPi) {
            const f32 shift = std::round(d / kTwoPi) * kTwoPi;
            cur -= shift;
            c.keys[i].handle_left.y -= shift;
            c.keys[i].handle_right.y -= shift;
        }
    }
    c.recalc_handles();
}

} // namespace nova::anim
