#include "nova/physics/jolt_buoyancy.hpp"

#include <algorithm>

namespace nova::physics {
namespace {
math::Vec3 to_nova(JPH::Vec3 v) { return {v.GetX(), v.GetY(), v.GetZ()}; }
} // namespace

BuoyancyHull make_hull_from_box(const math::Vec3& h) {
    BuoyancyHull hull;
    for (int i = 0; i < 8; ++i)
        hull.vertices.push_back({(i & 1) ? h.x : -h.x, (i & 2) ? h.y : -h.y, (i & 4) ? h.z : -h.z});
    // Outward CCW quads: +x, -x, +y, -y, +z, -z.
    const u32 q[6][4] = {{1, 3, 7, 5}, {0, 4, 6, 2}, {2, 6, 7, 3}, {0, 1, 5, 4}, {4, 5, 7, 6}, {0, 2, 3, 1}};
    for (const auto& f : q) hull.indices.insert(hull.indices.end(), {f[0], f[1], f[2], f[0], f[2], f[3]});
    return hull;
}

BuoyancyHull make_hull(std::span<const math::Vec3> vertices, std::span<const u32> indices) {
    BuoyancyHull hull;
    hull.vertices.assign(vertices.begin(), vertices.end());
    hull.indices.assign(indices.begin(), indices.end());
    return hull;
}

JoltBuoyancy::JoltBuoyancy(JPH::BodyInterface& bodies, BuoyancyParams params) : bodies_(bodies), solver_(params) {}

void JoltBuoyancy::add_body(JPH::BodyID id, BuoyancyHull hull) {
    for (Entry& e : entries_)
        if (e.id == id) { e.hull = std::move(hull); return; }
    entries_.push_back({id, std::move(hull), {}});
}

void JoltBuoyancy::remove_body(JPH::BodyID id) {
    const auto it = std::find_if(entries_.begin(), entries_.end(), [&](const Entry& e) { return e.id == id; });
    if (it == entries_.end()) return;
    solver_.forget(id.GetIndexAndSequenceNumber());
    entries_.erase(it);
}

const BuoyancyResult* JoltBuoyancy::last_result(JPH::BodyID id) const noexcept {
    for (const Entry& e : entries_)
        if (e.id == id) return &e.last;
    return nullptr;
}

void JoltBuoyancy::apply(const WaterSurfaceQuery& water, f32 dt) {
    for (Entry& e : entries_) {
        BuoyancyBodyState st;
        JPH::RVec3 pos;
        JPH::Quat rot;
        bodies_.GetPositionAndRotation(e.id, pos, rot);
        st.position = to_nova(pos);
        st.rotation = {rot.GetX(), rot.GetY(), rot.GetZ(), rot.GetW()};
        st.center_of_mass = to_nova(bodies_.GetCenterOfMassPosition(e.id));
        st.linear_velocity = to_nova(bodies_.GetLinearVelocity(e.id));
        st.angular_velocity = to_nova(bodies_.GetAngularVelocity(e.id));

        e.last = solver_.compute(e.hull, st, water, dt, e.id.GetIndexAndSequenceNumber());
        if (e.last.submerged_triangles == 0) continue;
        bodies_.AddForceAndTorque(e.id, JPH::Vec3(e.last.force.x, e.last.force.y, e.last.force.z),
                                  JPH::Vec3(e.last.torque.x, e.last.torque.y, e.last.torque.z),
                                  JPH::EActivation::Activate);
    }
}

} // namespace nova::physics
