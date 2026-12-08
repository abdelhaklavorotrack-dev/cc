add_executable(nova_guerrilla main.cpp viewmodel.cpp rig_viewmodel.cpp)
target_include_directories(nova_guerrilla PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
if(WIN32)
    target_sources(nova_guerrilla PRIVATE nova_icon.rc)
endif()
target_link_libraries(nova_guerrilla PRIVATE Nova::core Nova::editor Nova::platform Nova::renderer Nova::gameplay Nova::physics Nova::audio Nova::scripting Nova::rig Nova::anim Nova::world nova_village_scene)
if(NOVA_WITH_SKINTOKENS)
    target_link_libraries(nova_guerrilla PRIVATE skintokens::skintokens)
    target_compile_definitions(nova_guerrilla PRIVATE NOVA_WITH_SKINTOKENS=1)
endif()
if(WIN32)
    target_link_libraries(nova_guerrilla PRIVATE comdlg32 winmm ole32 mfplat mfreadwrite mfuuid wmcodecdspuuid)
endif()
# Fallback location of assets/ when the game is not started from the repository root.
target_compile_definitions(nova_guerrilla PRIVATE NOVA_GUERRILLA_ASSET_DIR="${PROJECT_SOURCE_DIR}/assets")
nova_set_warnings(nova_guerrilla)

# Silent shipping build: WIN32 subsystem (no console window) + NOVA_SILENT_BUILD removes every
# log sink. Everything else is identical to nova_guerrilla so old and new GPUs take the same
# raster / RT / DLSS fallback paths. main() is plain C++, so keep mainCRTStartup explicitly.
add_executable(nova_guerrilla_silent WIN32 main.cpp viewmodel.cpp rig_viewmodel.cpp)
target_include_directories(nova_guerrilla_silent PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
if(WIN32)
    target_sources(nova_guerrilla_silent PRIVATE nova_icon.rc)
endif()
target_link_libraries(nova_guerrilla_silent PRIVATE Nova::core Nova::editor Nova::platform Nova::renderer Nova::gameplay Nova::physics Nova::audio Nova::scripting Nova::rig Nova::anim Nova::world nova_village_scene)
if(NOVA_WITH_SKINTOKENS)
    target_link_libraries(nova_guerrilla_silent PRIVATE skintokens::skintokens)
    target_compile_definitions(nova_guerrilla_silent PRIVATE NOVA_WITH_SKINTOKENS=1)
endif()
if(WIN32)
    target_link_libraries(nova_guerrilla_silent PRIVATE comdlg32 winmm ole32 mfplat mfreadwrite mfuuid wmcodecdspuuid)
    target_link_options(nova_guerrilla_silent PRIVATE /ENTRY:mainCRTStartup)
endif()
target_compile_definitions(nova_guerrilla_silent PRIVATE
    NOVA_GUERRILLA_ASSET_DIR="${PROJECT_SOURCE_DIR}/assets" NOVA_SILENT_BUILD=1)
nova_set_warnings(nova_guerrilla_silent)

# Shipping game runtime: what "Export Game" copies into a game folder. Same sources, but
# NOVA_SHIPPING_GAME locks it to the game manifest (nova_game.json): no --editor, no dev flags,
# no Studio entry. Without a manifest beside it, it shows a message and exits.
add_executable(nova_game WIN32 main.cpp viewmodel.cpp rig_viewmodel.cpp)
target_include_directories(nova_game PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
if(WIN32)
    target_sources(nova_game PRIVATE nova_icon.rc)
endif()
target_link_libraries(nova_game PRIVATE Nova::core Nova::editor Nova::platform Nova::renderer Nova::gameplay Nova::physics Nova::audio Nova::scripting Nova::rig Nova::anim Nova::world nova_village_scene)
if(NOVA_WITH_SKINTOKENS)
    target_link_libraries(nova_game PRIVATE skintokens::skintokens)
    target_compile_definitions(nova_game PRIVATE NOVA_WITH_SKINTOKENS=1)
endif()
if(WIN32)
    target_link_libraries(nova_game PRIVATE comdlg32 winmm ole32 mfplat mfreadwrite mfuuid wmcodecdspuuid)
    target_link_options(nova_game PRIVATE /ENTRY:mainCRTStartup)
endif()
# NOVA_GUERRILLA_ASSET_DIR is the game's own assets/ folder (the exe anchors its working directory there),
# never the developer's repository: a file the cook missed then fails on the developer's PC too.
target_compile_definitions(nova_game PRIVATE
    NOVA_GUERRILLA_ASSET_DIR="assets" NOVA_SILENT_BUILD=1 NOVA_SHIPPING_GAME=1)
nova_set_warnings(nova_game)

# main.cpp includes the whole Studio (all studio/*.inl): with MSVC it exceeds the 65,279 COFF section limit.
if(MSVC)
    target_compile_options(nova_guerrilla PRIVATE /bigobj)
    target_compile_options(nova_guerrilla_silent PRIVATE /bigobj)
    target_compile_options(nova_game PRIVATE /bigobj)
endif()

if(NOVA_WITH_SKINTOKENS)
    foreach(_target nova_guerrilla nova_guerrilla_silent nova_game)
        add_custom_command(TARGET ${_target} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "$<TARGET_FILE:skintokens::skintokens>" "$<TARGET_FILE_DIR:${_target}>"
            COMMENT "Copying SkinTokens runtime beside ${_target}")
    endforeach()
endif()

# Ship every NGX component next to the EXE (the DLL search list also uses the absolute SDK path).
foreach(_target nova_guerrilla nova_guerrilla_silent nova_game)
    foreach(_dll nvngx_dlss.dll nvngx_dlssd.dll nvngx_dlssg.dll)
        set(_src "${PROJECT_SOURCE_DIR}/third_party/dlss/lib/Windows_x86_64/rel/${_dll}")
        if(WIN32 AND EXISTS "${_src}")
            add_custom_command(TARGET ${_target} POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_src}" "$<TARGET_FILE_DIR:${_target}>/${_dll}"
                COMMENT "Copying ${_dll} for NVIDIA DLSS")
        endif()
    endforeach()
endforeach()
