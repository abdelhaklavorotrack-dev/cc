add_executable(nova_tests
    main.cpp
    core_tests.cpp
    memory_tests.cpp
    jobs_tests.cpp
    platform_tests.cpp
    physics_tests.cpp
    audio_tests.cpp
    editor_tests.cpp
    asset_vfs_tests.cpp
    scripting_tests.cpp
    rig_tests.cpp
    anim_tests.cpp
    actor_tests.cpp
    world_tests.cpp
    terrain_sculpt_tests.cpp
    rose_showcase_tests.cpp
    ui_theme_tests.cpp
    studio_systems_tests.cpp)
target_include_directories(nova_tests PRIVATE
    ${PROJECT_SOURCE_DIR}/engine/renderer/include
    ${PROJECT_SOURCE_DIR}/engine/renderer/src
    ${PROJECT_SOURCE_DIR}/engine/rhi/include)
if(NOT NOVA_WITH_VULKAN)
    # The icon atlas baker is pure CPU code; with Vulkan it comes from Nova::renderer instead.
    target_sources(nova_tests PRIVATE ${PROJECT_SOURCE_DIR}/engine/renderer/src/ui_sdf_icons.cpp)
endif()
target_link_libraries(nova_tests PRIVATE
    Nova::core Nova::memory Nova::jobs Nova::platform Nova::math Nova::physics Nova::audio Nova::editor Nova::scripting Nova::rig Nova::anim Nova::actor Nova::world doctest::doctest)
target_compile_definitions(nova_tests PRIVATE NOVA_TEST_ASSET_DIR="${PROJECT_SOURCE_DIR}/assets"
    NOVA_TEST_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/assets")
if(NOVA_WITH_VULKAN)
    target_sources(nova_tests PRIVATE math_tests.cpp model_tests.cpp animation_tests.cpp renderer_tests.cpp destruction_tests.cpp explosion_tests.cpp gameplay_tests.cpp fbx_obj_tests.cpp ai_pawn_tests.cpp navmesh_tests.cpp anim_notify_ik_tests.cpp pose_edit_tests.cpp thumbnail_preview_tests.cpp texture_streaming_tests.cpp mesh_cache_tests.cpp)
    target_link_libraries(nova_tests PRIVATE Nova::renderer Nova::gameplay nova_stb)
endif()
nova_set_warnings(nova_tests)

include(${doctest_SOURCE_DIR}/scripts/cmake/doctest.cmake)
doctest_discover_tests(nova_tests)

if(NOVA_WITH_VULKAN)
    # Real rendering through the RHI; exit code 77 = no Vulkan device => skipped.
    add_executable(nova_gpu_tests gpu_tests.cpp)
    target_link_libraries(nova_gpu_tests PRIVATE Nova::core Nova::renderer doctest::doctest)
    nova_set_warnings(nova_gpu_tests)
    add_test(NAME gpu.rendering COMMAND nova_gpu_tests)
    set_tests_properties(gpu.rendering PROPERTIES SKIP_RETURN_CODE 77)

    # Physical-correctness tests (white furnace, real time vs path-traced reference, inverse-square
    # law). They measure scene-linear radiance and print a report table. Labelled "realism" so CI can
    # run them separately while the renderer is being calibrated: `ctest -L realism` / `-LE realism`.
    add_executable(nova_realism_tests realism_tests.cpp)
    target_link_libraries(nova_realism_tests PRIVATE Nova::core Nova::renderer doctest::doctest)
    nova_set_warnings(nova_realism_tests)
    add_test(NAME gpu.realism COMMAND nova_realism_tests)
    set_tests_properties(gpu.realism PROPERTIES SKIP_RETURN_CODE 77 LABELS realism TIMEOUT 600)
endif()

# Smoke test: the sandbox renders offscreen end-to-end.
if(TARGET nova_sandbox)
    add_test(NAME sandbox.headless_smoke COMMAND nova_sandbox --headless --frames 120)
    set_tests_properties(sandbox.headless_smoke PROPERTIES SKIP_RETURN_CODE 77)
endif()

# Smoke test: the village scene builds and renders offscreen with validation on.
if(TARGET nova_village)
    add_test(NAME village.headless_smoke
             COMMAND nova_village --headless --validation --frames 4 --width 640 --height 360)
    set_tests_properties(village.headless_smoke PROPERTIES SKIP_RETURN_CODE 77 FAIL_REGULAR_EXPRESSION
                         "Validation Error")
endif()

# Smoke test: the Guerrilla demo plays a scripted burst (fire, recoil, impacts) with validation on.
if(TARGET nova_guerrilla)
    add_test(NAME guerrilla.headless_smoke
             COMMAND nova_guerrilla --headless --validation --frames 40 --fire --width 640 --height 360)
    set_tests_properties(guerrilla.headless_smoke PROPERTIES SKIP_RETURN_CODE 77 FAIL_REGULAR_EXPRESSION
                         "Validation Error")
endif()

# Module layer check (ADR 0017): the fixture must configure cleanly for "ok" and fail for every violation.
foreach(layer_case ok upward cycle forbid)
    add_test(NAME cmake.layers_${layer_case}
             COMMAND ${CMAKE_COMMAND} -S ${CMAKE_CURRENT_SOURCE_DIR}/cmake/layers
                     -B ${CMAKE_CURRENT_BINARY_DIR}/layer_fixture_${layer_case}
                     -DCASE=${layer_case} -DNOVA_SOURCE_DIR=${PROJECT_SOURCE_DIR})
    if(NOT layer_case STREQUAL "ok")
        # Match the diagnostic, not just a non-zero exit, so an unrelated configure error cannot pass.
        set_tests_properties(cmake.layers_${layer_case} PROPERTIES PASS_REGULAR_EXPRESSION "layering violations")
    endif()
endforeach()
