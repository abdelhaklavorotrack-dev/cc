# Fixture for the layer check itself (ADR 0017). Configured by ctest with -DCASE=<ok|upward|cycle|forbid>;
# every case except "ok" must fail configure.
cmake_minimum_required(VERSION 3.25)
project(nova_layer_fixture LANGUAGES NONE)

list(APPEND CMAKE_MODULE_PATH "${NOVA_SOURCE_DIR}/cmake")
set(PROJECT_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}") # no engine/ dir here, so the "unlisted module" scan is empty
include(NovaLayerCheck)

add_library(nova_low INTERFACE)
add_library(nova_mid INTERFACE)
add_library(nova_high INTERFACE)
add_library(Nova::low ALIAS nova_low)
nova_set_layer(low 0)
nova_set_layer(mid 1)
nova_set_layer(high 2)

target_link_libraries(nova_mid INTERFACE Nova::low)
target_link_libraries(nova_high INTERFACE nova_mid)

if(CASE STREQUAL "upward")
    target_link_libraries(nova_low INTERFACE nova_high)
elseif(CASE STREQUAL "cycle")
    # Same-layer pair linking each other: caught both as a non-lower edge and as a cycle.
    add_library(nova_peer_a INTERFACE)
    add_library(nova_peer_b INTERFACE)
    nova_set_layer(peer_a 1)
    nova_set_layer(peer_b 1)
    target_link_libraries(nova_peer_a INTERFACE nova_peer_b)
    target_link_libraries(nova_peer_b INTERFACE nova_peer_a)
elseif(CASE STREQUAL "forbid")
    # Legal by layer (2 -> 1 -> 0) but explicitly forbidden, reached transitively through mid.
    nova_forbid_dependency(high low REASON "fixture rule")
elseif(NOT CASE STREQUAL "ok")
    message(FATAL_ERROR "unknown CASE '${CASE}'")
endif()

nova_verify_layers()
