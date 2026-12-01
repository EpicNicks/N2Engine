# The sample native plugin, built on its own: no engine source and no engine library, only plugins/include/n2plugin.h.
#   cmake -S samples/native-plugin -B build-sample-plugin -DCMAKE_BUILD_TYPE=Release
#   cmake --build build-sample-plugin --config Release
cmake_minimum_required(VERSION 3.25)
project(n2sample LANGUAGES C)
# Copied into a project's plugins/ folder, it is given N2_PLUGIN_INCLUDE_DIR by the build

set(N2_PLUGIN_INCLUDE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../plugins/include" CACHE PATH "The folder holding n2plugin.h")

# MODULE on its own. A game build that adds this folder (a copy in a project's plugins/n2sample) chooses the type: an
# object library linked into a web or iOS player, a shared library for Android (cmake/N2EnginePlugins.cmake).
if(NOT DEFINED N2_PLUGIN_LIBRARY_TYPE)
    set(N2_PLUGIN_LIBRARY_TYPE MODULE)
endif()
add_library(n2sample ${N2_PLUGIN_LIBRARY_TYPE} src/sample.c)
target_include_directories(n2sample PRIVATE "${N2_PLUGIN_INCLUDE_DIR}")
set_target_properties(n2sample PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON C_VISIBILITY_PRESET hidden)
