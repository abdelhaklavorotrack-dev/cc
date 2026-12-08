#include "nova/physics/fracture_bridge.hpp"

namespace nova::physics {

FractureBridge::FractureBridge(FractureSystem& system, FractureBodyBackend& backend) noexcept
    : system_(&system), backend_(&backend) {}

FractureBodyHandle FractureBridge::body_of(FractureClusterId cluster) const noexcept {
    const auto it = bodies_.find(cluster);
    return it == bodies_.end() ? kInvalidFractureBody : it->second;
}

FractureClusterId FractureBridge::cluster_of(FractureBodyHandle body) const noexcept {
    const auto it = clusters_.find(body);
    return it == clusters_.end() ? kInvalidFractureCluster : it->second;
}

void FractureBridge::update() {
    struct Parent {
        math::Vec3 linear, angular, com;
    };
    std::map<FractureClusterId, Parent> parents;
    for (const auto& [cluster, body] : bodies_) {
        math::Vec3 p, v, w;
        math::Quat q;
        backend_->get_transform(body, p, q);
        system_->set_cluster_transform(cluster, p, q);
        backend_->get_velocity(body, v, w);
        parents[cluster] = {v, w, {}};
    }
    // World COM must reflect the transforms just pulled in, so read it after the sync loop.
    for (auto& [cluster, par] : parents) par.com = system_->cluster_world_com(cluster);

    system_->update();

    for (const FractureClusterChange& change : system_->cluster_changes()) {
        const Parent* parent = nullptr;
        if (change.removed != kInvalidFractureCluster) {
            const auto bi = bodies_.find(change.removed);
            if (bi != bodies_.end()) {
                const auto pi = parents.find(change.removed);
                if (pi != parents.end()) parent = &pi->second;
                backend_->destroy_body(bi->second);
                clusters_.erase(bi->second);
                bodies_.erase(bi);
            }
        }
        for (FractureClusterId id : change.created) {
            const FractureCluster* c = system_->cluster(id);
            const FractureAsset* asset = system_->asset_of(change.instance);
            if (!c || !asset) continue;
            FractureBodyCreateInfo info;
            info.cluster = id;
            info.is_static = c->anchored;
            info.position = c->position;
            info.rotation = c->rotation;
            info.mass_kg = c->mass_kg;
            info.center_of_mass = c->mass.center_of_mass;
            const f64 density = asset->material.density;
            for (usize k = 0; k < 9; ++k) info.inertia[k] = c->mass.inertia[k] * density;
            info.friction = asset->material.friction;
            info.restitution = asset->material.restitution;
            info.pieces.reserve(c->pieces.size());
            for (u32 p : c->pieces) info.pieces.push_back(&asset->pieces[p]);
            if (parent && !c->anchored) {
                const math::Vec3 child_com = system_->cluster_world_com(id);
                info.linear_velocity = inherited_velocity(parent->linear, parent->angular, parent->com, child_com);
                info.angular_velocity = parent->angular;
            }
            const FractureBodyHandle h = backend_->create_body(info);
            if (h == kInvalidFractureBody) continue;
            bodies_[id] = h;
            clusters_[h] = id;
        }
    }
    // Blast / impact momentum, applied after the split so every new piece gets its own share.
    for (const FractureClusterImpulse& imp : system_->cluster_impulses()) {
        const FractureCluster* c = system_->cluster(imp.cluster);
        if (!c || c->anchored) continue;
        const auto bi = bodies_.find(imp.cluster);
        if (bi != bodies_.end()) backend_->add_impulse(bi->second, imp.linear, imp.angular);
    }
}

} // namespace nova::physics
