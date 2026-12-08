# Module layer table (ADR 0017). Lower layers never depend on higher ones.
include(NovaLayerCheck)

# 0 — foundation
nova_set_layer(core 0)
# 1 — runtime services and math
nova_set_layer(memory 1)
nova_set_layer(jobs 1)
nova_set_layer(platform 1)
nova_set_layer(math 1)
# 2 — CPU-side domain systems and the GPU abstraction; no rendering
nova_set_layer(rhi 2)
nova_set_layer(physics 2)
nova_set_layer(audio 2)
nova_set_layer(scripting 2)
nova_set_layer(rig 2)
nova_set_layer(anim 2)
nova_set_layer(actor 2)
nova_set_layer(editor 2)
# 3 — composition: rendering and the world runtime
nova_set_layer(renderer 3)
nova_set_layer(world 3)
# 4 — game framework
nova_set_layer(gameplay 4)

nova_forbid_dependency(core * REASON "core is the root of the graph")
nova_forbid_dependency(actor renderer REASON "actor data must load without a GPU")
nova_forbid_dependency(world renderer REASON "the world runtime must run headless (servers, tests)")
nova_forbid_dependency(editor renderer REASON "editor services are UI-agnostic; the Studio app owns drawing")
nova_forbid_dependency(gameplay renderer WARN_ONLY
    REASON "known violation, removed by P1-01 (engine/model split)")
