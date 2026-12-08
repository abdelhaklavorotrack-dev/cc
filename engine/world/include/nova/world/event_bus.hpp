#pragma once

// Deferred, owner-scoped event bus: the single channel between actors, components, graph rules, Lua and plugins.
//
// Rules (tested in tests/world_tests.cpp):
//  - publish() never calls a handler; dispatch() delivers in FIFO waves. Events published by a handler go to the
//    next wave, so there is no recursion and delivery order is deterministic.
//  - Subscribing / unsubscribing inside a handler is safe. New subscribers start with the next event;
//    an unsubscribed handler is never called again, even later in the same wave.
//  - dispatch() runs at most `max_waves` waves; anything left (e.g. a ping-pong loop) stays queued for the next
//    call instead of spinning forever. The queue is capped; overflowing publishes are dropped and counted.
//  - unsubscribe_owner(plugin) removes everything a plugin registered in one call.

#include "nova/math/math.hpp"
#include "nova/world/type_key.hpp"

#include <functional>
#include <string>
#include <vector>

namespace nova::world {

struct Event {
    TypeKey key{};
    PersistentId source = 0;
    PersistentId target = 0; // 0 = not addressed to a specific entity
    std::string tag{};
    f32 value = 0.0f;
    math::Vec3 pos{0.0f, 0.0f, 0.0f};
    math::Vec3 dir{0.0f, 0.0f, 0.0f};
};

using SubscriptionId = u64;

class EventBus {
public:
    using Handler = std::function<void(const Event&)>;
    static constexpr usize kMaxQueued = 1u << 16;

    struct DispatchResult {
        u32 waves = 0;
        u32 delivered = 0;   // handler invocations
        usize deferred = 0;  // events left queued because max_waves was reached
    };

    // Returns false (and counts a drop) when the queue is full.
    bool publish(Event e);

    // key == TypeKey{} subscribes to every event.
    SubscriptionId subscribe(TypeKey key, PluginId owner, Handler fn);
    bool unsubscribe(SubscriptionId id);
    usize unsubscribe_owner(PluginId owner);

    DispatchResult dispatch(u32 max_waves = 8);
    void clear_pending() noexcept { queue_.clear(); }

    [[nodiscard]] usize pending() const noexcept { return queue_.size(); }
    [[nodiscard]] usize subscriber_count() const noexcept;
    [[nodiscard]] u64 dropped() const noexcept { return dropped_; }

private:
    struct Sub {
        SubscriptionId id = 0;
        TypeKey key{};
        PluginId owner = kCorePlugin;
        Handler fn;
        bool alive = true;
    };

    void flush_subscription_changes();

    std::vector<Sub> subs_;
    std::vector<Sub> pending_subs_; // added during dispatch; merged afterwards (subs_ must not reallocate mid-call)
    std::vector<Event> queue_;
    std::vector<Event> wave_;
    SubscriptionId next_id_ = 1;
    u64 dropped_ = 0;
    bool dispatching_ = false;
    bool needs_compact_ = false;
};

} // namespace nova::world
