# The sample native plugin in C#, built on its own: no engine source and no engine library, only plugins/csharp. It needs the
# .NET SDK (plugins/csharp/global.json says which).
#   cmake -S samples/csharp-plugin -B build-sample-plugin-cs -DCMAKE_BUILD_TYPE=Release
#   cmake --build build-sample-plugin-cs --config Release
cmake_minimum_required(VERSION 3.25)
project(n2samplecs LANGUAGES C)

# Copied into a project's plugins/ folder, it is given N2_PLUGIN_INCLUDE_DIR by the build
set(N2_PLUGIN_INCLUDE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../plugins/include" CACHE PATH "The folder holding n2plugin.h")

include("${N2_PLUGIN_INCLUDE_DIR}/../../cmake/N2CSharpPlugin.cmake")
n2_add_csharp_plugin(n2samplecs n2samplecs.csproj)
