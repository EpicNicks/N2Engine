# The sample native plugin in C++, built on its own: no engine source and no engine library, only plugins/include.
#   cmake -S samples/native-plugin-cpp -B build-sample-plugin-cpp -DCMAKE_BUILD_TYPE=Release
#   cmake --build build-sample-plugin-cpp --config Release
cmake_minimum_required(VERSION 3.25)
project(n2samplecpp LANGUAGES CXX)

# Copied into a project's plugins/ folder, it is given N2_PLUGIN_INCLUDE_DIR by the build
set(N2_PLUGIN_INCLUDE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../plugins/include" CACHE PATH "The folder holding n2plugin.hpp")

# MODULE on its own; a game build that adds this folder chooses the type (cmake/N2EnginePlugins.cmake)
if(NOT DEFINED N2_PLUGIN_LIBRARY_TYPE)
    set(N2_PLUGIN_LIBRARY_TYPE MODULE)
endif()
add_library(n2samplecpp ${N2_PLUGIN_LIBRARY_TYPE} src/sample.cpp)
target_include_directories(n2samplecpp PRIVATE "${N2_PLUGIN_INCLUDE_DIR}")
target_compile_features(n2samplecpp PRIVATE cxx_std_20)
set_target_properties(n2samplecpp PROPERTIES CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
