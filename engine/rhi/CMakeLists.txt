nova_add_module(rhi
    SOURCES
        src/vulkan_device.cpp
        src/vulkan_device_resources.cpp
        src/vulkan_device_pipelines.cpp
        src/vulkan_device_rt.cpp
        src/vulkan_device_commands.cpp
        src/vulkan_device_dlss.cpp
        src/vulkan_device_streaming.cpp
    PUBLIC_DEPS
        Nova::core
    PRIVATE_DEPS
        Nova::platform
        nova_volk
        nova_zstd)

nova_add_shader(nova_rhi shaders/bc_compress.slang bc_compress_spv)

set(NOVA_DLSS_ROOT "${CMAKE_SOURCE_DIR}/third_party/dlss")
if (WIN32 AND EXISTS "${NOVA_DLSS_ROOT}/include/nvsdk_ngx_vk.h")
    target_compile_definitions(nova_rhi PRIVATE
        NOVA_HAS_DLSS=1
        NOVA_DLSS_DLL_DIR=L"${NOVA_DLSS_ROOT}/lib/Windows_x86_64/rel")
    target_include_directories(nova_rhi PRIVATE "${NOVA_DLSS_ROOT}/include")
    target_link_libraries(nova_rhi PRIVATE
        $<$<CONFIG:Debug>:${NOVA_DLSS_ROOT}/lib/Windows_x86_64/x64/nvsdk_ngx_d_dbg.lib>
        $<$<NOT:$<CONFIG:Debug>>:${NOVA_DLSS_ROOT}/lib/Windows_x86_64/x64/nvsdk_ngx_d.lib>)
endif()
