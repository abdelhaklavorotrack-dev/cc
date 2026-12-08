#include "nova/gameplay/actor/actor_asset.hpp"

namespace nova::gameplay::actor {

namespace {

void add_fvar(ActorAsset& a, std::string name, std::string label, std::string unit, f32 v, f32 mn, f32 mx) {
    ActorVariable av{};
    av.name = std::move(name);
    av.label = std::move(label);
    av.unit = std::move(unit);
    av.type = ActorVarType::Float;
    av.f_val = v;
    av.f_min = mn;
    av.f_max = mx;
    av.exposed = true;
    a.variables.push_back(std::move(av));
}

void add_bvar(ActorAsset& a, std::string name, std::string label, bool v) {
    ActorVariable av{};
    av.name = std::move(name);
    av.label = std::move(label);
    av.type = ActorVarType::Bool;
    av.b_val = v;
    av.exposed = true;
    a.variables.push_back(std::move(av));
}

} // namespace

void ActorInstanceOverrides::apply_to(ActorAsset& dst) const {
    for (const auto& [k, v] : float_overrides) {
        if (auto* var = dst.find_var(k)) var->f_val = v;
        if (k == "max_health" && dst.health) dst.health->max_health = v;
        else if (k == "blast_radius" && dst.health) dst.health->blast_radius = v;
        else if (k == "blast_tnt_kg" && dst.health) dst.health->blast_tnt_kg = v;
        else if (k == "open_amount" && dst.motion) dst.motion->open_amount = v;
        else if (k == "open_speed" && dst.motion) dst.motion->open_speed = v;
        else if (k == "trigger_radius" && dst.interaction) dst.interaction->trigger_radius = v;
        else if (k == "pickup_heal" && dst.interaction) dst.interaction->pickup_heal = v;
        else if (k == "scan_arc_deg" && dst.ai) dst.ai->scan_arc_deg = v;
        else if (k == "scan_range" && dst.ai) dst.ai->scan_range = v;
    }
    for (const auto& [k, v] : bool_overrides) {
        if (auto* var = dst.find_var(k)) var->b_val = v;
        if (k == "locked" && dst.interaction) dst.interaction->locked = v;
        else if (k == "auto_trigger" && dst.interaction) dst.interaction->auto_trigger = v;
        else if (k == "one_shot" && dst.interaction) dst.interaction->one_shot = v;
        else if (k == "cover_slot" && dst.ai) dst.ai->cover_slot = v;
        else if (k == "vaultable" && dst.ai) dst.ai->vaultable = v;
    }
    for (const auto& [k, v] : string_overrides) {
        if (auto* var = dst.find_var(k)) var->s_val = v;
        if (k == "prompt" && dst.interaction) dst.interaction->prompt = v;
        else if (k == "script_path" && dst.script) dst.script->script_path = v;
    }
}

const std::vector<std::string_view>& builtin_actor_template_ids() noexcept {
    static const std::vector<std::string_view> kIds = {
        "explosive_barrel",
        "interactive_door",
        "tactical_cover",
        "security_turret",
        "keypad_switch",
        "trigger_zone",
        "enemy_guard",
        "medkit_pickup",
        "elevator_platform",
    };
    return kIds;
}

ActorAsset make_actor_template(std::string_view template_id) {
    ActorAsset a{};
    a.template_id = std::string(template_id);

    if (template_id == "explosive_barrel") {
        a.name = "Explosive_Barrel";
        a.category = "Hazard";
        a.visual = VisualComponent{{VisualPart{"BarrelMesh", "smart_barrel", {}, {}, {}, {}, {1, 1, 1}, false}}, true, true};
        a.physics = PhysicsComponent{true, 2, 2, 3, 34.0f};
        a.health = HealthComponent{45.0f, true, true, 8.5f, 5.5f};
        a.audio = AudioComponent{{{"hit", "ping_metal", 0.9f, 1.15f}, {"explode", "boom_tnt", 1.0f, 1.0f}}};
        a.vfx = VfxComponent{{{"hit", "crack_burst", 0.8f}, {"blast", "tnt_plume", 1.0f}}};
        a.ui_widget = UiWidgetComponent{false, true, false, {}};
        add_fvar(a, "max_health", "Health", "HP", 45.0f, 10.0f, 300.0f);
        add_fvar(a, "blast_radius", "Blast Radius", "m", 8.5f, 2.0f, 22.0f);
        add_fvar(a, "blast_tnt_kg", "Blast TNT", "kg", 5.5f, 0.5f, 25.0f);
        a.graph.add_rule(ActorEvent::OnDamaged, ActorCommand::PlaySound, "hit");
        a.graph.add_rule(ActorEvent::OnDamaged, ActorCommand::PlayFX, "hit");
        a.graph.add_rule(ActorEvent::OnDeath, ActorCommand::Detonate);
        a.graph.add_rule(ActorEvent::OnDeath, ActorCommand::PlayFX, "blast");
        a.graph.add_rule(ActorEvent::OnDeath, ActorCommand::PlaySound, "explode");
        // Blowing it up can fire its Inspector wiring (e.g. a generator that opens a blast door).
        a.graph.add_rule(ActorEvent::OnDeath, ActorCommand::EmitSignal, std::string(kInspectorWiringSignal));
    } else if (template_id == "interactive_door") {
        a.name = "Interactive_Door";
        a.category = "Architecture";
        a.visual = VisualComponent{{VisualPart{"DoorPanel", "smart_door", {}, {}, {}, {}, {1, 1, 1}, false}}, true, true};
        a.physics = PhysicsComponent{true, 1, 0, 3, 0.0f};
        a.motion = MotionComponent{MotionMode::Hinge, 95.0f, 3.6f, false};
        a.interaction = InteractionComponent{true, "Open Door", 2.8f, false, false, false, 0.0f, 0.0f};
        a.audio = AudioComponent{{{"open", "door_open", 0.9f, 1.15f}, {"close", "door_close", 0.85f, 0.85f}}};
        a.ui_widget = UiWidgetComponent{true, false, false, {}};
        add_bvar(a, "locked", "Locked", false);
        add_bvar(a, "auto_trigger", "Auto-Open", false);
        add_fvar(a, "open_amount", "Open Angle", "deg", 95.0f, 30.0f, 150.0f);
        add_fvar(a, "open_speed", "Open Speed", "x", 3.6f, 0.8f, 10.0f);
        a.graph.add_rule(ActorEvent::OnInteract, ActorCommand::Toggle);
        a.graph.add_rule(ActorEvent::OnMoveStart, ActorCommand::PlaySound, "open");
    } else if (template_id == "tactical_cover") {
        a.name = "Tactical_Cover_Barrier";
        a.category = "Combat";
        a.visual = VisualComponent{{VisualPart{"CoverWall", "smart_cover", {}, {}, {}, {}, {1, 1, 1}, false}}, true, true};
        a.physics = PhysicsComponent{true, 0, 0, 1, 0.0f};
        a.health = HealthComponent{180.0f, true, false, 0.0f, 0.0f};
        a.ai = AiComponent{false, true, true, false, 0.0f, 0.0f, 0.0f};
        a.ui_widget = UiWidgetComponent{false, true, false, {}};
        add_fvar(a, "max_health", "Cover HP", "HP", 180.0f, 20.0f, 500.0f);
        add_bvar(a, "cover_slot", "AI Cover", true);
        add_bvar(a, "vaultable", "Vaultable", true);
        // Cover slot + vault are components (always on); the graph decides how hits and destruction look.
        a.graph.add_rule(ActorEvent::OnDamaged, ActorCommand::PlaySound, "hit");
        a.graph.add_rule(ActorEvent::OnDamaged, ActorCommand::PlayFX, "hit");
        a.graph.add_rule(ActorEvent::OnDeath, ActorCommand::PlayFX, "debris");
    } else if (template_id == "security_turret") {
        a.name = "Security_Turret";
        a.category = "Security";
        VisualPart pod{"TurretPod", "smart_turret", {}, {}, {}, {}, {1, 1, 1}, false};
        VisualPart lamp{"BeaconLight", "light", {}, {}, {0.0f, 0.62f, -0.36f}, {}, {1, 1, 1}, true, {1.0f, 0.16f, 0.12f}, 9.0f, 6.5f};
        a.visual = VisualComponent{{pod, lamp}, true, true};
        a.physics = PhysicsComponent{true, 1, 0, 3, 0.0f};
        a.health = HealthComponent{75.0f, true, true, 5.0f, 2.4f};
        a.interaction = InteractionComponent{true, "Hack Turret", 2.5f, false, false, false, 0.0f, 0.0f};
        a.ai = AiComponent{false, false, false, true, 60.0f, 15.0f, 1.15f};
        a.audio = AudioComponent{{{"alert", "turret_alarm", 1.0f, 1.55f}, {"explode", "boom_tnt", 0.9f, 1.1f}}};
        a.ui_widget = UiWidgetComponent{true, true, true, {}};
        add_fvar(a, "scan_arc_deg", "Scan Arc", "deg", 60.0f, 15.0f, 160.0f);
        add_fvar(a, "scan_range", "Scan Range", "m", 15.0f, 4.0f, 35.0f);
        a.graph.add_rule(ActorEvent::OnSpotted, ActorCommand::AlertAI, {}, 38.0f);
        a.graph.add_rule(ActorEvent::OnSpotted, ActorCommand::PlaySound, "alert");
        a.graph.add_rule(ActorEvent::OnSpotted, ActorCommand::EmitSignal, std::string(kInspectorWiringSignal));
        a.graph.add_rule(ActorEvent::OnInteract, ActorCommand::Toggle); // [E] hacks / re-enables the turret
        a.graph.add_rule(ActorEvent::OnDeath, ActorCommand::Detonate);
        a.graph.add_rule(ActorEvent::OnDeath, ActorCommand::EmitSignal, std::string(kInspectorWiringSignal));
    } else if (template_id == "keypad_switch") {
        a.name = "Keypad_Switch";
        a.category = "Logic";
        VisualPart body{"KeypadBody", "smart_keypad", {}, {}, {}, {}, {1, 1, 1}, false};
        VisualPart glow{"KeypadGlow", "light", {}, {}, {0.0f, 1.18f, -0.14f}, {}, {1, 1, 1}, true, {0.16f, 0.88f, 1.0f}, 4.5f, 3.2f};
        a.visual = VisualComponent{{body, glow}, true, true};
        a.physics = PhysicsComponent{true, 0, 0, 3, 0.0f};
        a.interaction = InteractionComponent{true, "Activate Keypad", 2.4f, false, false, false, 0.0f, 0.0f};
        a.audio = AudioComponent{{{"interact", "keypad_beep", 0.9f, 1.38f}}};
        a.ui_widget = UiWidgetComponent{true, false, false, {}};
        add_fvar(a, "trigger_radius", "Interact Dist", "m", 2.4f, 1.0f, 6.0f);
        a.graph.add_rule(ActorEvent::OnInteract, ActorCommand::PlaySound, "interact");
        // Fires the Inspector wiring (Link Target + Link Action + Delay) instead of a fixed UnlockAndOpen.
        a.graph.add_rule(ActorEvent::OnInteract, ActorCommand::EmitSignal, std::string(kInspectorWiringSignal));
    } else if (template_id == "trigger_zone") {
        a.name = "Trigger_Zone";
        a.category = "Logic";
        a.visual = VisualComponent{{VisualPart{"TriggerProxy", "smart_trigger", {}, {}, {}, {}, {1, 1, 1}, false}}, false, false};
        a.interaction = InteractionComponent{false, {}, 3.2f, true, false, true, 0.0f, 0.0f};
        add_fvar(a, "trigger_radius", "Trigger Radius", "m", 3.2f, 1.0f, 15.0f);
        add_bvar(a, "one_shot", "One-Shot", true);
        // One-shot is the zone's own setting (Interaction.one_shot), applied before OnEnter is raised.
        a.graph.add_rule(ActorEvent::OnEnter, ActorCommand::EmitSignal, std::string(kInspectorWiringSignal));
    } else if (template_id == "enemy_guard") {
        a.name = "Enemy_Guard";
        a.category = "Characters";
        a.visual = VisualComponent{{VisualPart{"GuardProxy", "smart_guard", {}, {}, {}, {}, {1, 1, 1}, false}}, false, false};
        a.health = HealthComponent{100.0f, true, false, 0.0f, 0.0f};
        a.animator = AnimatorComponent{"Animations/TPS_Locomotion/tps_locomotion_manifest.json", "Idle", true};
        a.ragdoll = RagdollComponent{true, 0.40f, 0.0f};
        a.ai = AiComponent{true, false, false, false, 70.0f, 24.0f, 1.0f};
        a.audio = AudioComponent{{{"hit", "flesh_hit", 0.9f, 1.0f}, {"alert", "voice_alert", 1.0f, 1.0f}}};
        a.ui_widget = UiWidgetComponent{false, true, true, {}};
        add_fvar(a, "max_health", "Guard HP", "HP", 100.0f, 25.0f, 400.0f);
        // Play start spawns the guard pawn. A guard held as a Trigger Zone ambush target waits for that trigger
        // (the SpawnAmbushAI it receives); the host skips SpawnAI for it.
        a.graph.add_rule(ActorEvent::OnSpawn, ActorCommand::SpawnAI);
        a.graph.add_rule(ActorEvent::OnDeath, ActorCommand::StartRagdoll);
        a.graph.add_rule(ActorEvent::OnDeath, ActorCommand::HideWidget, "hp");
    } else if (template_id == "medkit_pickup") {
        a.name = "Medkit_Pickup";
        a.category = "Pickups";
        VisualPart box{"MedkitBox", "smart_medkit", {}, {}, {}, {}, {1, 1, 1}, false};
        VisualPart glow{"MedkitGlow", "light", {}, {}, {0.0f, 0.55f, 0.0f}, {}, {1, 1, 1}, true, {0.16f, 0.96f, 0.56f}, 4.5f, 3.0f};
        a.visual = VisualComponent{{box, glow}, true, true};
        a.motion = MotionComponent{MotionMode::Spin, 42.0f, 2.4f, true};
        a.interaction = InteractionComponent{false, {}, 1.45f, true, false, false, 40.0f, 10.0f};
        a.audio = AudioComponent{{{"pickup", "medkit_chime", 1.0f, 1.48f}}};
        add_fvar(a, "pickup_heal", "Heal Amount", "HP", 40.0f, 10.0f, 100.0f);
        a.graph.add_rule(ActorEvent::OnPickup, ActorCommand::Heal, {}, 40.0f);
        a.graph.add_rule(ActorEvent::OnPickup, ActorCommand::PlaySound, "pickup");
    } else if (template_id == "elevator_platform") {
        a.name = "Elevator_Platform";
        a.category = "Architecture";
        a.visual = VisualComponent{{VisualPart{"ElevatorDeck", "smart_elevator", {}, {}, {}, {}, {1, 1, 1}, false}}, true, true};
        a.physics = PhysicsComponent{true, 1, 0, 3, 0.0f};
        a.motion = MotionComponent{MotionMode::Lift, 4.2f, 1.6f, false};
        a.interaction = InteractionComponent{true, "Ride Elevator", 2.0f, false, false, false, 0.0f, 0.0f};
        a.audio = AudioComponent{{{"open", "lift_hum", 0.85f, 0.92f}}};
        a.ui_widget = UiWidgetComponent{true, false, false, {}};
        add_bvar(a, "auto_trigger", "Auto-Ride", false);
        add_fvar(a, "open_amount", "Lift Height", "m", 4.2f, 1.0f, 18.0f);
        add_fvar(a, "open_speed", "Lift Speed", "m/s", 1.6f, 0.5f, 8.0f);
        a.graph.add_rule(ActorEvent::OnInteract, ActorCommand::Toggle);
        a.graph.add_rule(ActorEvent::OnMoveStart, ActorCommand::PlaySound, "open");
    } else {
        a.name = "Custom_Actor";
        a.visual = VisualComponent{{VisualPart{"Body", "crate", {}, {}, {}, {}, {1, 1, 1}, false}}, true, true};
    }

    return a;
}

} // namespace nova::gameplay::actor
