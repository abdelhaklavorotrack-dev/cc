# NOVA Actor data model: assets, components, event graph and .nova.actor.json IO.
# Depends only on core + math so it builds, tests and loads without the renderer or Vulkan (ADR 0013).
# Public include path stays nova/gameplay/actor/... for source compatibility.
nova_add_module(actor
    SOURCES
        src/actor_graph.cpp
        src/actor_templates.cpp
        src/actor_io.cpp
        src/actor_overrides.cpp
        src/vfx_asset.cpp
        src/cutscene_asset.cpp
        src/localization.cpp
    PUBLIC_DEPS
        Nova::core
        Nova::math
    PRIVATE_DEPS
        nlohmann_json::nlohmann_json)
# nlohmann is used only through its non-throwing API; with exceptions disabled a throw would become abort().
target_compile_definitions(nova_actor PRIVATE JSON_NOEXCEPTION=1)
