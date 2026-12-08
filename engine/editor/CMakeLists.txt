# Editor module: command system (do/undo/redo with coalescing) and the editor
# framework that the NOVA Craft studio is progressively moved onto (ADR: phase A).
# Header-only for now; out-of-line sources land as panels/ and tools/ are split out.
nova_add_module(editor
    SOURCES
        src/command_stack.cpp
        src/asset_vfs.cpp
        src/ui_layout.cpp
        src/snapshot_history.cpp
    PUBLIC_DEPS
        Nova::core)
if(WIN32)
    target_link_libraries(nova_editor PRIVATE shell32)
endif()
