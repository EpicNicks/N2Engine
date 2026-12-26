# The tests of plugins/csharp (docs/testing.html#csharp-plugin), a build of its own: no engine, only the .NET SDK, a C compiler and,
# for the web, Emscripten.
#   cmake -S tests/csharp-plugin -B build-csharp-test -DCMAKE_BUILD_TYPE=Release
#   cmake --build build-csharp-test --config Release
#   ctest --test-dir build-csharp-test --build-config Release --output-on-failure
# With emcmake the plugin is linked into the harness, which node runs. -DN2_CSHARP_WEB_BACKEND=mono tests the other web backend.
# Android: configure with the NDK's toolchain file, then scripts/csharp-harness-android.sh runs it on a device or emulator. iOS:
# -G Ninja -DCMAKE_SYSTEM_NAME=iOS -DCMAKE_OSX_SYSROOT=iphonesimulator, and ctest runs it in the simulator that is booted.
cmake_minimum_required(VERSION 3.25)
project(n2cstest_tests LANGUAGES C)
enable_testing()

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
include(../../cmake/N2CSharpPlugin.cmake)

if(EMSCRIPTEN)
    # The flags the player is built with (cmake/N2EngineWeb.cmake)
    set(N2ENGINE_WEB_PROFILE "size" CACHE STRING "dev, size or speed")
    set(flags_dev -O1 -g)
    set(flags_size -Oz -flto)
    set(flags_speed -O3 -flto)
    add_compile_options(-fwasm-exceptions ${flags_${N2ENGINE_WEB_PROFILE}})
    add_link_options(-fwasm-exceptions ${flags_${N2ENGINE_WEB_PROFILE}} -sALLOW_MEMORY_GROWTH=1 -sSTACK_SIZE=1048576)
    if(NOT N2ENGINE_WEB_PROFILE STREQUAL "dev")
        add_link_options(-sASSERTIONS=0)
    endif()
endif()

set(CMAKE_MACOSX_BUNDLE OFF) # iOS: a program, not an app
if(IOS)
    set(CMAKE_CROSSCOMPILING_EMULATOR xcrun simctl spawn booted)
endif()
add_executable(csharp_harness harness.c)
target_include_directories(csharp_harness PRIVATE ../../plugins/include)

set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/plugin")
n2_add_csharp_plugin(n2cstest n2cstest.csproj
    DEPENDS ../../samples/csharp-plugin/src/Follower.cs ../../samples/csharp-plugin/src/Dice.cs)

if(EMSCRIPTEN OR IOS)
    target_link_libraries(csharp_harness PRIVATE n2cstest)
    target_compile_definitions(csharp_harness PRIVATE N2_HARNESS_LINKED)
    get_target_property(methods n2cstest N2_WEB_RUNTIME_METHODS)
    if(methods)
        target_link_options(csharp_harness PRIVATE "-sEXPORTED_RUNTIME_METHODS=${methods}")
    endif()
    add_test(NAME csharp_plugin COMMAND csharp_harness)
else()
    find_package(Threads REQUIRED)
    target_link_libraries(csharp_harness PRIVATE ${CMAKE_DL_LIBS} Threads::Threads)
    set(library "${CMAKE_LIBRARY_OUTPUT_DIRECTORY}/$<IF:$<BOOL:${WIN32}>,n2cstest.dll,libn2cstest.so>")
    add_test(NAME csharp_plugin COMMAND csharp_harness "${library}")
    add_test(NAME csharp_plugin_refused COMMAND csharp_harness "${library}" refused)
endif()
