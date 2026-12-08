# Third-party dependencies, pinned by version and hash (see docs/adr/0006 and THIRD_PARTY.md).
include(FetchContent)

# ---- JSON: nlohmann/json 3.11.3 (header-only). Used privately by Nova::actor for .nova.actor.json; never in
#      public headers (ADR 0003). Declared first so the optional SkinTokens block below reuses this copy.
find_package(nlohmann_json 3.11 CONFIG QUIET)
if(NOT nlohmann_json_FOUND AND NOT TARGET nlohmann_json::nlohmann_json)
    set(JSON_BuildTests OFF CACHE BOOL "" FORCE)
    set(JSON_Install OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(nlohmann_json
        URL https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz
        URL_HASH SHA256=d6c65aca6b1ed68e7a182f4757257b107ae403032760ed6ef121c9d55e81757d
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
    FetchContent_MakeAvailable(nlohmann_json)
endif()

# ---- Optional learned skin binding for RigForge (SkinTokens / GGML) ----
if(NOVA_WITH_SKINTOKENS)
    if(NOT NOVA_BUILD_SANDBOX OR NOT NOVA_WITH_VULKAN)
        message(FATAL_ERROR "NOVA_WITH_SKINTOKENS requires NOVA_BUILD_SANDBOX=ON and NOVA_WITH_VULKAN=ON (RigForge is part of Guerrilla).")
    endif()
    find_package(nlohmann_json 3.11 CONFIG QUIET)
    if(NOT nlohmann_json_FOUND)
        set(JSON_BuildTests OFF CACHE BOOL "" FORCE)
        FetchContent_Declare(nlohmann_json
            URL https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz
            URL_HASH SHA256=d6c65aca6b1ed68e7a182f4757257b107ae403032760ed6ef121c9d55e81757d
            DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
        FetchContent_MakeAvailable(nlohmann_json)
    endif()
    set(SKINTOKENS_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(SKINTOKENS_ENABLE_VULKAN OFF CACHE BOOL "" FORCE)
    set(SKINTOKENS_DYNAMIC_BACKENDS OFF CACHE BOOL "" FORCE)
    set(SKINTOKENS_CPU_ALL_VARIANTS OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(skin_tokens_cpp
        GIT_REPOSITORY https://github.com/localai-org/skin-tokens.cpp.git
        GIT_TAG 43aac7b0fe45f5cd802365e6964c13bfc5e5fb52 # main as of 2026-12-08
        GIT_SUBMODULES ggml
        GIT_SUBMODULES_RECURSE TRUE)
    FetchContent_GetProperties(skin_tokens_cpp)
    if(NOT skin_tokens_cpp_POPULATED)
        FetchContent_Populate(skin_tokens_cpp)
    endif()
    add_subdirectory("${skin_tokens_cpp_SOURCE_DIR}" "${CMAKE_BINARY_DIR}/_deps/skin_tokens_cpp-build" EXCLUDE_FROM_ALL)
endif()

if(NOVA_WITH_SDL3)
    find_package(SDL3 3.2 CONFIG QUIET)
    if(NOT SDL3_FOUND)
        set(SDL_SHARED OFF CACHE BOOL "" FORCE)
        set(SDL_STATIC ON CACHE BOOL "" FORCE)
        set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
        set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
        set(SDL_INSTALL OFF CACHE BOOL "" FORCE)
        FetchContent_Declare(SDL3
            URL https://github.com/libsdl-org/SDL/releases/download/release-3.2.8/SDL3-3.2.8.tar.gz
            URL_HASH SHA256=13388fabb361de768ecdf2b65e52bb27d1054cae6ccb6942ba926e378e00db03
            DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
        FetchContent_MakeAvailable(SDL3)
    endif()
endif()

if(NOVA_BUILD_TESTS)
    FetchContent_Declare(doctest
        URL https://github.com/doctest/doctest/archive/refs/tags/v2.4.11.tar.gz
        URL_HASH SHA256=632ed2c05a7f53fa961381497bf8069093f0d6628c5f26286161fbd32a560186
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
        # Header-only use: skip doctest's own CMakeLists (its minimum version predates CMake 4).
        SOURCE_SUBDIR do-not-add)
    FetchContent_MakeAvailable(doctest)
    add_library(nova_doctest INTERFACE)
    add_library(doctest::doctest ALIAS nova_doctest)
    target_include_directories(nova_doctest SYSTEM INTERFACE ${doctest_SOURCE_DIR})
endif()

# ---- Gameplay Scripting: Official Lua 5.4.7 (sandboxed C99 static library, ~300 KB, zero external deps!) ----
FetchContent_Declare(lua54
    URL https://www.lua.org/ftp/lua-5.4.7.tar.gz
    URL_HASH SHA256=9fbf5e28ef86c69858f6d3d34eccc32e911c1a28b4120ff3e84aaa70cfbf1e30
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    SOURCE_SUBDIR do-not-add)
FetchContent_MakeAvailable(lua54)
file(GLOB _nova_lua_sources CONFIGURE_DEPENDS "${lua54_SOURCE_DIR}/src/*.c")
list(FILTER _nova_lua_sources EXCLUDE REGEX "(/|\\\\)(lua|luac|onelua)\\.c$")
add_library(nova_lua STATIC ${_nova_lua_sources})
target_include_directories(nova_lua SYSTEM PUBLIC "${lua54_SOURCE_DIR}/src")
if(MSVC)
    target_compile_definitions(nova_lua PRIVATE _CRT_SECURE_NO_WARNINGS)
    target_compile_options(nova_lua PRIVATE /w)
endif()

# ---- AAA Rigid Body & Collision Engine: Jolt Physics v5.2.0 (MIT, SIMD, Multithreaded, Windows/Linux/macOS) ----
set(TARGET_UNIT_TESTS OFF CACHE BOOL "" FORCE)
set(TARGET_HELLO_WORLD OFF CACHE BOOL "" FORCE)
set(TARGET_PERFORMANCE_TESTS OFF CACHE BOOL "" FORCE)
set(TARGET_SAMPLES OFF CACHE BOOL "" FORCE)
set(TARGET_VIEWER OFF CACHE BOOL "" FORCE)
set(USE_STATIC_MSVC_RUNTIME_LIBRARY OFF CACHE BOOL "" FORCE)
set(INTERPROCEDURAL_OPTIMIZATION OFF CACHE BOOL "" FORCE)
set(CROSS_PLATFORM_DETERMINISTIC OFF CACHE BOOL "" FORCE)
set(DEBUG_RENDERER_IN_DEBUG_AND_RELEASE OFF CACHE BOOL "" FORCE)
set(PROFILER_IN_DEBUG_AND_RELEASE OFF CACHE BOOL "" FORCE)
set(OVERRIDE_CXX_FLAGS OFF CACHE BOOL "" FORCE)
# NOVA code is built with RTTI; UBSan's vptr check needs Jolt's typeinfo symbols to match.
set(CPP_RTTI_ENABLED ON CACHE BOOL "" FORCE)
FetchContent_Declare(JoltPhysics
    URL https://github.com/jrouwe/JoltPhysics/archive/refs/tags/v5.2.0.tar.gz
    URL_HASH SHA256=f478afe3050c885e21403748e10ab18e3e8df8b0982c540e75f1e078ef8b2c88
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    SOURCE_SUBDIR Build
    SYSTEM)
FetchContent_MakeAvailable(JoltPhysics)
if(MSVC AND TARGET Jolt)
    target_compile_options(Jolt PRIVATE /w)
endif()

# ---- Rendering: Vulkan headers + volk loader (no link-time dependency on the Vulkan SDK) ----
if(NOVA_WITH_VULKAN)
    FetchContent_Declare(VulkanHeaders
        URL https://github.com/KhronosGroup/Vulkan-Headers/archive/refs/tags/vulkan-sdk-1.4.335.0.tar.gz
        URL_HASH SHA256=269e95cc5138ea0a0d52fcb0ee19102add2560fedf5a43b1b5c17780c2775764
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
        SOURCE_SUBDIR do-not-add)
    FetchContent_Declare(volk
        URL https://github.com/zeux/volk/archive/refs/tags/vulkan-sdk-1.4.335.0.tar.gz
        URL_HASH SHA256=ca2beb1ab9bf272895bc0152ef29b437d178d837bae4a76d0022b7bbafb3c483
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
        SOURCE_SUBDIR do-not-add)
    FetchContent_MakeAvailable(VulkanHeaders volk)

    add_library(nova_vulkan_headers INTERFACE)
    target_include_directories(nova_vulkan_headers SYSTEM INTERFACE ${vulkanheaders_SOURCE_DIR}/include)
    target_compile_definitions(nova_vulkan_headers INTERFACE VK_NO_PROTOTYPES)

    add_library(nova_volk STATIC ${volk_SOURCE_DIR}/volk.c)
    target_include_directories(nova_volk SYSTEM PUBLIC ${volk_SOURCE_DIR})
    target_link_libraries(nova_volk PUBLIC nova_vulkan_headers ${CMAKE_DL_LIBS})

    # glTF importer: cgltf (parser) + stb (image decode/encode), header-only, private to the renderer.
    FetchContent_Declare(cgltf
        URL https://github.com/jkuhlmann/cgltf/archive/refs/tags/v1.14.tar.gz
        URL_HASH SHA256=2f3c97a6b989943f50e7d7f228688f6558fe37b1411c13a350e3560d061707d8
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
        SOURCE_SUBDIR do-not-add)
    FetchContent_Declare(stb
        URL https://github.com/nothings/stb/archive/6b5799bae8a1fe3792691ef4b72ae26434c3e799.tar.gz
        URL_HASH SHA256=87e9ecd2d2e0cb8fa35bf5a93ea6ca3999595ea4f0a4738ed1aac0a34cbd4da9
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
        SOURCE_SUBDIR do-not-add)
    FetchContent_Declare(meshoptimizer
        URL https://github.com/zeux/meshoptimizer/archive/refs/tags/v0.23.tar.gz
        URL_HASH SHA256=ac574107dd7e532ecfbea208fff9cd18fbcd1687f1d540ff8a798624ada453e0
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
        SOURCE_SUBDIR do-not-add)
    # FBX + OBJ importer: ufbx (single C file, MIT / public domain), private to the renderer.
    FetchContent_Declare(ufbx
        URL https://github.com/ufbx/ufbx/archive/refs/tags/v0.23.1.tar.gz
        URL_HASH SHA256=21edd1021dfb430e37aa6214c9b3bbaa5634b1859cbbef7231e738af4f19c956
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
        SOURCE_SUBDIR do-not-add)
    FetchContent_MakeAvailable(cgltf stb meshoptimizer ufbx)

    # Zstandard: entropy codec for the .ntex GACL-style GPU texture cache (static, /MD runtime, no CLI/tests).
    FetchContent_Declare(zstd
        URL https://github.com/facebook/zstd/releases/download/v1.5.6/zstd-1.5.6.tar.gz
        URL_HASH SHA256=8c29e06cf42aacc1eafc4077ae2ec6c6fcb96a626157e0593d5e82a34fd403c1
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
        SOURCE_SUBDIR build/cmake)
    set(ZSTD_BUILD_PROGRAMS OFF CACHE BOOL "" FORCE)
    set(ZSTD_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(ZSTD_BUILD_CONTRIB OFF CACHE BOOL "" FORCE)
    set(ZSTD_BUILD_SHARED OFF CACHE BOOL "" FORCE)
    set(ZSTD_BUILD_STATIC ON CACHE BOOL "" FORCE)
    set(ZSTD_LEGACY_SUPPORT OFF CACHE BOOL "" FORCE)
    set(ZSTD_MULTITHREAD_SUPPORT OFF CACHE BOOL "" FORCE)
    FetchContent_MakeAvailable(zstd)
    add_library(nova_zstd INTERFACE)
    target_include_directories(nova_zstd SYSTEM INTERFACE ${zstd_SOURCE_DIR}/lib)
    target_link_libraries(nova_zstd INTERFACE libzstd_static)
    add_library(nova_ufbx STATIC ${ufbx_SOURCE_DIR}/ufbx.c)
    target_include_directories(nova_ufbx SYSTEM PUBLIC ${ufbx_SOURCE_DIR})
    set_target_properties(nova_ufbx PROPERTIES POSITION_INDEPENDENT_CODE ON)
    add_library(nova_cgltf INTERFACE)
    target_include_directories(nova_cgltf SYSTEM INTERFACE ${cgltf_SOURCE_DIR})
    add_library(nova_stb INTERFACE)
    target_include_directories(nova_stb SYSTEM INTERFACE ${stb_SOURCE_DIR})
    add_library(nova_meshopt STATIC
        ${meshoptimizer_SOURCE_DIR}/src/allocator.cpp
        ${meshoptimizer_SOURCE_DIR}/src/clusterizer.cpp
        ${meshoptimizer_SOURCE_DIR}/src/indexgenerator.cpp
        ${meshoptimizer_SOURCE_DIR}/src/partition.cpp
        ${meshoptimizer_SOURCE_DIR}/src/simplifier.cpp
        ${meshoptimizer_SOURCE_DIR}/src/spatialorder.cpp
        ${meshoptimizer_SOURCE_DIR}/src/vcacheoptimizer.cpp
        ${meshoptimizer_SOURCE_DIR}/src/vfetchoptimizer.cpp)
    target_include_directories(nova_meshopt SYSTEM PUBLIC ${meshoptimizer_SOURCE_DIR}/src)

    # Shader compiler: prefer slangc from PATH / Vulkan SDK / Homebrew, else the pinned release binary.
    find_program(NOVA_SLANGC slangc HINTS $ENV{VULKAN_SDK}/bin /opt/homebrew/bin /usr/local/bin)
    if(NOT NOVA_SLANGC)
        if(CMAKE_HOST_WIN32)
            set(_slang_url https://github.com/shader-slang/slang/releases/download/v2026.22.1/slang-2026.22.1-windows-x86_64.zip)
            set(_slang_hash e72344f7b0323cec8b039c534caaf4680e7ba629489fc796ea4c7f7adb7deb68)
            set(_slang_exe slangc.exe)
        elseif(CMAKE_HOST_APPLE)
            if(CMAKE_HOST_SYSTEM_PROCESSOR MATCHES "arm64|aarch64")
                set(_slang_url https://github.com/shader-slang/slang/releases/download/v2026.22.1/slang-2026.22.1-macos-aarch64.tar.gz)
                set(_slang_hash 1d5370a07be409b94685ea4bd84b7bd191313a6b1fae8795f451009bc0dc3fd7)
            else()
                set(_slang_url https://github.com/shader-slang/slang/releases/download/v2026.22.1/slang-2026.22.1-macos-x86_64.tar.gz)
                set(_slang_hash 4288c32f577d2444b211f6d40f490bfe73276c48ffc5bb8ce90e4ff29b209d2b)
            endif()
            set(_slang_exe slangc)
        else()
            set(_slang_url https://github.com/shader-slang/slang/releases/download/v2026.22.1/slang-2026.22.1-linux-x86_64.tar.gz)
            set(_slang_hash 37156099ebaabf62cd92522eba55eb93b8663e65ea3be618ce015d9a8edda6bc)
            set(_slang_exe slangc)
        endif()
        FetchContent_Declare(slang_bin URL ${_slang_url} URL_HASH SHA256=${_slang_hash}
            DOWNLOAD_EXTRACT_TIMESTAMP TRUE SOURCE_SUBDIR do-not-add)
        FetchContent_MakeAvailable(slang_bin)
        set(NOVA_SLANGC ${slang_bin_SOURCE_DIR}/bin/${_slang_exe} CACHE FILEPATH "" FORCE)
    endif()
    message(STATUS "NOVA: shader compiler ${NOVA_SLANGC}")
endif()
