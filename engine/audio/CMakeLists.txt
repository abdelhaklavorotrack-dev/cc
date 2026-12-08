nova_add_module(audio
    SOURCES
        src/spatial_audio.cpp
        src/audio_file.cpp
    PUBLIC_DEPS
        Nova::core
        Nova::math)

# Ogg Vorbis (.ogg) through stb_vorbis when stb is part of the build
if (TARGET nova_stb)
    target_sources(nova_audio PRIVATE src/ogg_vorbis.cpp)
    target_link_libraries(nova_audio PRIVATE nova_stb)
    target_compile_definitions(nova_audio PRIVATE NOVA_AUDIO_HAS_VORBIS=1)
endif()
