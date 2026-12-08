# OpenPBR BSDF CPU tests (see engine/renderer/CMakeLists.txt). ~10M Monte Carlo samples: unoptimized
# Debug/sanitizer builds take 500-900+ s, so this target is always optimized. MSVC rejects /O2 with /RTC1,
# and CMAKE_CXX_FLAGS_<CONFIG> applies per directory, hence this separate directory.
get_filename_component(_nova_slang_bin_dir "${NOVA_SLANGC}" DIRECTORY)
set(_nova_slang_include "${_nova_slang_bin_dir}/../include")
if (NOT EXISTS "${_nova_slang_include}/slang-cpp-prelude.h")
    message(STATUS "OpenPBR BSDF CPU tests skipped: Slang C++ prelude not found next to ${NOVA_SLANGC}")
    return()
endif()

if (MSVC)
    foreach(_cfg DEBUG RELWITHDEBINFO)
        string(REGEX REPLACE "/RTC[1csu]+" "" CMAKE_CXX_FLAGS_${_cfg} "${CMAKE_CXX_FLAGS_${_cfg}}")
    endforeach()
endif()

set(_opbr_cpp "${CMAKE_CURRENT_BINARY_DIR}/openpbr_bsdf_tests_slang.cpp")
add_custom_command(
    OUTPUT "${_opbr_cpp}"
    COMMAND "${NOVA_SLANGC}" "${NOVA_RENDERER_DIR}/tests/openpbr_bsdf_tests.slang"
            -I "${NOVA_RENDERER_DIR}/shaders/bsdf" -target cpp -o "${_opbr_cpp}"
    DEPENDS "${NOVA_RENDERER_DIR}/tests/openpbr_bsdf_tests.slang"
            "${NOVA_RENDERER_DIR}/shaders/bsdf/openpbr.slang"
            "${NOVA_RENDERER_DIR}/shaders/bsdf/openpbr_tables.slang"
    COMMENT "Slang -> C++: OpenPBR BSDF unit tests"
    VERBATIM)
add_executable(nova_openpbr_bsdf_tests "${NOVA_RENDERER_DIR}/tests/openpbr_bsdf_tests_main.cpp" "${_opbr_cpp}")
target_include_directories(nova_openpbr_bsdf_tests PRIVATE "${_nova_slang_include}")
target_compile_features(nova_openpbr_bsdf_tests PRIVATE cxx_std_17)
# Appended after the config flags, so these win over /Od and -O0.
target_compile_options(nova_openpbr_bsdf_tests PRIVATE $<IF:$<CXX_COMPILER_ID:MSVC>,/O2,-O2>)
add_test(NAME nova_openpbr_bsdf_tests COMMAND nova_openpbr_bsdf_tests)
set_tests_properties(nova_openpbr_bsdf_tests PROPERTIES TIMEOUT 900 LABELS "bsdf;realism")
