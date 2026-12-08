add_library(nova_rig INTERFACE)
add_library(Nova::rig ALIAS nova_rig)
target_include_directories(nova_rig INTERFACE
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
target_link_libraries(nova_rig INTERFACE Nova::core Nova::math)
