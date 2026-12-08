nova_add_module(renderer
    SOURCES
        src/mesh.cpp
        src/poly_mesh.cpp
        src/retopo.cpp
        src/procedural_pbr.cpp
        src/grid_material_box.cpp
        src/smart_building.cpp
        src/lod.cpp
        src/vgeo.cpp
        src/renderer.cpp
        src/world_renderer.cpp
        src/world_renderer_init.cpp
        src/world_renderer_rt.cpp
        src/world_renderer_assets.cpp
        src/world_renderer_lookdev.cpp
        src/world_renderer_gpu_sim.cpp
        src/world_renderer_streaming.cpp
        src/world_renderer_mesh_streaming.cpp
        src/mesh_cache.cpp
        src/nextgen_renderer.cpp
        src/ui_font_raster.cpp
        src/ui_sdf_icons.cpp
        src/ui_msdf_font.cpp
        src/ui_overlay.cpp
        src/web_ui.cpp
        src/animation.cpp
        src/water.cpp
        src/gltf_loader.cpp
        src/fbx_loader.cpp
        src/hdri_loader.cpp
        src/image_compare.cpp
        src/asset_exporter.cpp
        src/ocean_gpu.cpp
        src/shallow_water_gpu.cpp
        src/cloth_gpu.cpp
        src/whitewater_gpu.cpp
        src/flip_gpu.cpp
    PUBLIC_DEPS
        Nova::math
        Nova::platform
        Nova::rhi
        Nova::physics
    PRIVATE_DEPS
        Nova::jobs
        nova_zstd
        nova_cgltf
        nova_ufbx
        nova_stb
        nova_meshopt)

if (WIN32)
    target_link_libraries(nova_renderer PRIVATE gdi32)
endif()

nova_add_shader(nova_renderer shaders/forward.slang forward_spv)
nova_add_shader(nova_renderer shaders/world.slang world_spv DEFINES NOVA_OCEAN_GPU=1)
# Same source with ray queries: loaded only on devices with DeviceInfo::ray_tracing.
nova_add_shader(nova_renderer shaders/world.slang world_rt_spv PROFILE spirv_1_4 DEFINES NOVA_RT=1 NOVA_OCEAN_GPU=1)
nova_add_shader(nova_renderer shaders/lookdev.slang lookdev_spv)
nova_add_shader(nova_renderer shaders/ui.slang ui_spv)
nova_add_shader(nova_renderer shaders/ocean.slang ocean_spv)
nova_add_shader(nova_renderer shaders/shallow_water.slang shallow_water_spv)
nova_add_shader(nova_renderer shaders/cloth.slang cloth_spv)
nova_add_shader(nova_renderer shaders/whitewater.slang whitewater_spv)
nova_add_shader(nova_renderer shaders/flip.slang flip_spv)
nova_add_shader(nova_renderer shaders/explosion.slang explosion_spv)
nova_add_shader(nova_renderer shaders/vgeo_task.slang vgeo_task_spv PROFILE spirv_1_4)
nova_add_shader(nova_renderer shaders/vgeo_mesh.slang vgeo_mesh_spv PROFILE spirv_1_4)
nova_add_shader(nova_renderer shaders/vgeo_hzb.slang vgeo_hzb_spv PROFILE spirv_1_4)
nova_add_shader(nova_renderer shaders/vgeo_sw_raster.slang vgeo_sw_raster_spv PROFILE spirv_1_4)
nova_add_shader(nova_renderer shaders/vgeo_vis_resolve.slang vgeo_vis_resolve_spv PROFILE spirv_1_4)
nova_add_shader(nova_renderer shaders/nextgen_renderer.slang nextgen_renderer_spv PROFILE spirv_1_4)

if (NOVA_BUILD_TESTS)
    add_executable(nova_image_compare_tests tests/image_compare_tests.cpp)
    target_link_libraries(nova_image_compare_tests PRIVATE nova_renderer)
    add_test(NAME nova_image_compare_tests COMMAND nova_image_compare_tests)
    add_executable(nova_ocean_gpu_tests tests/ocean_gpu_tests.cpp)
    target_link_libraries(nova_ocean_gpu_tests PRIVATE nova_renderer)
    add_test(NAME nova_ocean_gpu_tests COMMAND nova_ocean_gpu_tests)
    add_executable(nova_shallow_water_gpu_tests tests/shallow_water_gpu_tests.cpp)
    target_link_libraries(nova_shallow_water_gpu_tests PRIVATE nova_renderer)
    add_test(NAME nova_shallow_water_gpu_tests COMMAND nova_shallow_water_gpu_tests)
    add_executable(nova_cloth_gpu_tests tests/cloth_gpu_tests.cpp)
    target_link_libraries(nova_cloth_gpu_tests PRIVATE nova_renderer)
    add_test(NAME nova_cloth_gpu_tests COMMAND nova_cloth_gpu_tests)
    add_executable(nova_whitewater_gpu_tests tests/whitewater_gpu_tests.cpp)
    target_link_libraries(nova_whitewater_gpu_tests PRIVATE nova_renderer)
    add_test(NAME nova_whitewater_gpu_tests COMMAND nova_whitewater_gpu_tests)
    add_executable(nova_flip_gpu_tests tests/flip_gpu_tests.cpp)
    target_link_libraries(nova_flip_gpu_tests PRIVATE nova_renderer)
    add_test(NAME nova_flip_gpu_tests COMMAND nova_flip_gpu_tests)
    add_executable(nova_grid_material_box_tests tests/grid_material_box_tests.cpp)
    target_link_libraries(nova_grid_material_box_tests PRIVATE nova_renderer)
    add_test(NAME nova_grid_material_box_tests COMMAND nova_grid_material_box_tests)
    add_executable(nova_poly_mesh_tests tests/poly_mesh_tests.cpp)
    target_link_libraries(nova_poly_mesh_tests PRIVATE nova_renderer)
    add_test(NAME nova_poly_mesh_tests COMMAND nova_poly_mesh_tests)
    add_executable(nova_retopo_tests tests/retopo_tests.cpp)
    target_link_libraries(nova_retopo_tests PRIVATE nova_renderer)
    add_test(NAME nova_retopo_tests COMMAND nova_retopo_tests)
    add_executable(nova_smart_building_tests tests/smart_building_tests.cpp)
    target_link_libraries(nova_smart_building_tests PRIVATE nova_renderer)
    add_test(NAME nova_smart_building_tests COMMAND nova_smart_building_tests)
    add_executable(nova_vgeo_tests tests/vgeo_tests.cpp)
    target_link_libraries(nova_vgeo_tests PRIVATE nova_renderer)
    add_test(NAME nova_vgeo_tests COMMAND nova_vgeo_tests)
    add_executable(nova_nextgen_tests tests/nextgen_renderer_tests.cpp)
    target_link_libraries(nova_nextgen_tests PRIVATE nova_renderer)
    add_test(NAME nova_nextgen_tests COMMAND nova_nextgen_tests)
endif()

# NOVA OpenPBR BSDF core: CPU unit tests of the SAME Slang file the GPU passes use. slangc translates
# tests/openpbr_bsdf_tests.slang (which includes shaders/bsdf/openpbr.slang) to C++; the runner checks the
# white furnace for every layer, sample()/pdf() consistency and reciprocity. Needs Slang's C++ prelude.
if (NOVA_BUILD_TESTS AND NOVA_SLANGC)
    get_filename_component(_nova_slang_bin_dir "${NOVA_SLANGC}" DIRECTORY)
    set(_nova_slang_include "${_nova_slang_bin_dir}/../include")
    if (EXISTS "${_nova_slang_include}/slang-cpp-prelude.h")
        set(_opbr_cpp "${CMAKE_CURRENT_BINARY_DIR}/openpbr_bsdf_tests_slang.cpp")
        add_custom_command(
            OUTPUT "${_opbr_cpp}"
            COMMAND "${NOVA_SLANGC}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/openpbr_bsdf_tests.slang"
                    -I "${CMAKE_CURRENT_SOURCE_DIR}/shaders/bsdf" -target cpp -o "${_opbr_cpp}"
            DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/tests/openpbr_bsdf_tests.slang"
                    "${CMAKE_CURRENT_SOURCE_DIR}/shaders/bsdf/openpbr.slang"
                    "${CMAKE_CURRENT_SOURCE_DIR}/shaders/bsdf/openpbr_tables.slang"
            COMMENT "Slang -> C++: OpenPBR BSDF unit tests"
            VERBATIM)
        add_executable(nova_openpbr_bsdf_tests tests/openpbr_bsdf_tests_main.cpp "${_opbr_cpp}")
        target_include_directories(nova_openpbr_bsdf_tests PRIVATE "${_nova_slang_include}")
        target_compile_features(nova_openpbr_bsdf_tests PRIVATE cxx_std_17)
        add_test(NAME nova_openpbr_bsdf_tests COMMAND nova_openpbr_bsdf_tests)
        set_tests_properties(nova_openpbr_bsdf_tests PROPERTIES TIMEOUT 900 LABELS "bsdf;realism")
    else()
        message(STATUS "OpenPBR BSDF CPU tests skipped: Slang C++ prelude not found next to ${NOVA_SLANGC}")
    endif()
endif()
