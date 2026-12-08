#include "nova/world/event_bus.hpp"

#include <algorithm>
#include <utility>

namespace nova::world {

bool EventBus::publish(Event e) {
    if (queue_.size() >= kMaxQueued) {
        ++dropped_;
        return false;
    }
    queue_.push_back(std::move(e));
    return true;
}

SubscriptionId EventBus::subscribe(TypeKey key, PluginId owner, Handler fn) {
    if (!fn) return 0;
    Sub s{next_id_++, key, owner, std::move(fn), true};
    const SubscriptionId id = s.id;
    if (dispatching_) pending_subs_.push_back(std::move(s));
    else subs_.push_back(std::move(s));
    return id;
}

bool EventBus::unsubscribe(SubscriptionId id) {
    if (id == 0) return false;
    for (auto* list : {&subs_, &pending_subs_}) {
        for (auto& s : *list) {
            if (s.id == id && s.alive) {
                s.alive = false;
                needs_compact_ = true;
                if (!dispatching_) flush_subscription_changes();
                return true;
            }
        }
    }
    return false;
}

usize EventBus::unsubscribe_owner(PluginId owner) {
    usize n = 0;
    for (auto* list : {&subs_, &pending_subs_}) {
        for (auto& s : *list) {
            if (s.alive && s.owner == owner) {
                s.alive = false;
                ++n;
            }
        }
    }
    if (n != 0) {
        needs_compact_ = true;
        if (!dispatching_) flush_subscription_changes();
    }
    return n;
}

usize EventBus::subscriber_count() const noexcept {
    usize n = 0;
    for (const auto& s : subs_) n += s.alive ? 1u : 0u;
    for (const auto& s : pending_subs_) n += s.alive ? 1u : 0u;
    return n;
}

void EventBus::flush_subscription_changes() {
    for (auto& s : pending_subs_) subs_.push_back(std::move(s));
    pending_subs_.clear();
    if (needs_compact_) {
        std::erase_if(subs_, [](const Sub& s) { return !s.alive; });
        needs_compact_ = false;
    }
}

EventBus::DispatchResult EventBus::dispatch(u32 max_waves) {
    DispatchResult r{};
    if (dispatching_) return r; // a handler calling dispatch() is ignored, not recursed
    dispatching_ = true;
    while (!queue_.empty() && r.waves < max_waves) {
        wave_.swap(queue_);
        queue_.clear();
        ++r.waves;
        for (const Event& e : wave_) {
            // Index loop over a size fixed per event: subs_ never grows during dispatch (see pending_subs_).
            const usize n = subs_.size();
            for (usize i = 0; i < n; ++i) {
                Sub& s = subs_[i];
                if (!s.alive) continue;
                if (s.key.valid() && !(s.key == e.key)) continue;
                s.fn(e);
                ++r.delivered;
            }
            // Subscriptions made while handling this event take part from the next event on.
            if (!pending_subs_.empty()) {
                for (auto& s : pending_subs_) subs_.push_back(std::move(s));
                pending_subs_.clear();
            }
        }
        wave_.clear();
    }
    r.deferred = queue_.size();
    dispatching_ = false;
    flush_subscription_changes();
    return r;
}

} // namespace nova::world
