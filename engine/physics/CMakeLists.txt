nova_add_module(physics
    SOURCES
        src/cloth.cpp
        src/rigid_body_world.cpp
        src/rigid_body_emitter.cpp
        src/disintegration.cpp
        src/mass_properties.cpp
        src/fracture.cpp
        src/fracture_runtime.cpp
        src/fracture_bridge.cpp
        src/ocean.cpp
        src/buoyancy.cpp
        src/shallow_water.cpp
        src/coastal_water.cpp
        src/whitewater.cpp
        src/flip.cpp
    PUBLIC_DEPS
        Nova::math
    PRIVATE_DEPS
        Nova::jobs
        Jolt)

if (TARGET Jolt)
    target_sources(nova_physics PRIVATE src/jolt_fracture_backend.cpp src/jolt_buoyancy.cpp src/active_ragdoll.cpp src/pose_limits.cpp
                                        src/jolt_job_system.cpp)
    target_link_libraries(nova_physics PUBLIC Jolt)
endif()

if (NOVA_BUILD_TESTS)
    foreach(test_name cloth_tests mass_properties_tests fracture_tests fracture_runtime_tests ocean_tests buoyancy_tests shallow_water_tests coastal_water_tests whitewater_tests flip_tests)
        add_executable(nova_${test_name} tests/${test_name}.cpp)
        target_link_libraries(nova_${test_name} PRIVATE nova_physics)
        add_test(NAME nova_${test_name} COMMAND nova_${test_name})
    endforeach()
    # Includes a strict <15ms wall-clock CPU perf assertion; prevent parallel shader/test contention from skewing it.
    set_tests_properties(nova_shallow_water_tests PROPERTIES RUN_SERIAL TRUE)
    if (TARGET Jolt)
        foreach(test_name fracture_jolt_e2e buoyancy_jolt_e2e ocean_buoyancy_jolt_e2e coastal_jolt_e2e ragdoll_jolt_e2e pose_limits_jolt_tests
                          jolt_job_system_tests)
            add_executable(nova_${test_name} tests/${test_name}.cpp)
            target_link_libraries(nova_${test_name} PRIVATE nova_physics Nova::jobs Jolt)
            add_test(NAME nova_${test_name} COMMAND nova_${test_name})
        endforeach()
    endif()
endif()
