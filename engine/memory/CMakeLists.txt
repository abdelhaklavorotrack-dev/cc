nova_add_module(memory
    SOURCES
        src/allocators.cpp
        src/frame_arena.cpp
        src/tags.cpp
    PUBLIC_DEPS
        Nova::core)
