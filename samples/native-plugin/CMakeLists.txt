# The sample native plugin, built on its own: no engine source and no engine library, only plugins/include/n2plugin.h.
#   cmake -S samples/native-plugin -B build-sample-plugin -DCMAKE_BUILD_TYPE=Release
#   cmake --build build-sample-plugin --config Release
cmake_minimum_required(VERSION 3.25)
project(n2sample LANGUAGES C)

set(N2_PLUGIN_INCLUDE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../plugins/include" CACHE PATH "The folder holding n2plugin.h")

add_library(n2sample MODULE src/sample.c)
target_include_directories(n2sample PRIVATE "${N2_PLUGIN_INCLUDE_DIR}")
set_target_properties(n2sample PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON C_VISIBILITY_PRESET hidden)
