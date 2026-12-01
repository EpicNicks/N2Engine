# The two_plugins test project's own plugin: C++, with a '-' in its name. N2_PLUGIN_INCLUDE_DIR, the folder holding
# n2plugin.h, comes from the build that adds this folder.
cmake_minimum_required(VERSION 3.25)
project(n2-second LANGUAGES CXX)

if(NOT DEFINED N2_PLUGIN_LIBRARY_TYPE)
    set(N2_PLUGIN_LIBRARY_TYPE MODULE)
endif()
add_library(n2-second ${N2_PLUGIN_LIBRARY_TYPE} src/second.cpp)
target_include_directories(n2-second PRIVATE "${N2_PLUGIN_INCLUDE_DIR}")
set_target_properties(n2-second PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_VISIBILITY_PRESET hidden)
