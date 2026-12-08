nova_add_module(scripting
    SOURCES
        src/script_engine.cpp
    PUBLIC_DEPS
        Nova::core
        Nova::math
    PRIVATE_DEPS
        nova_lua)
