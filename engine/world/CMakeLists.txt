# NOVA world core: event bus, component registry and the data-driven actor runtime.
# No renderer / Vulkan dependency, so it builds and is tested in every configuration (ADR 0014).
nova_add_module(world
    SOURCES
        src/event_bus.cpp
        src/component_registry.cpp
        src/actor_runtime.cpp
        src/actor_behaviors.cpp
        src/terrain_sculpt.cpp
        src/game_flow.cpp
        src/world_streaming.cpp
    PUBLIC_DEPS
        Nova::core
        Nova::math
        Nova::actor
    PRIVATE_DEPS
        nlohmann_json::nlohmann_json)
# nlohmann is used only through its non-throwing API (game saves); see engine/actor.
target_compile_definitions(nova_world PRIVATE JSON_NOEXCEPTION=1)
