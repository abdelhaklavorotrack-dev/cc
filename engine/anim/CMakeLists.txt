nova_add_module(anim
    SOURCES
        src/fcurve.cpp
        src/anim_library.cpp
        src/anim_io.cpp
    PUBLIC_DEPS
        Nova::core
        Nova::math)
