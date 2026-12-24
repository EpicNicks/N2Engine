file(GLOB_RECURSE ENGINE_TEST_SOURCES
        "*.cpp"
        "*.cc"
        "*.cxx"
)

# Web (Emscripten, node): whole test files that cannot run in the single-threaded headless build, each with its reason.
# Nothing here applies to a native build, and a path that no longer exists fails the configure, so the list cannot go
# stale. Tests that need only a few lines skipped inside a file that otherwise runs use GTEST_SKIP under
# N2ENGINE_PLATFORM_WEB instead (they show as skipped in the output: SerializationRobustnessTests.cpp's audio fixture,
# CoreRobustnessTests.cpp's multi-threaded logger test). docs/web-build.html lists both.
if(N2ENGINE_PLATFORM_WEB)
    set(N2ENGINE_WEB_EXCLUDED_ENGINE_TESTS
        # OpenAL: these open OpenAL Soft's own "null" and loopback devices (ALSOFT_DRIVERS=null, ALC_SOFT_loopback), which
        # Emscripten's OpenAL (WebAudio; node has none, so no device opens at all) does not have. The web build's audio
        # is tested by tests/web/WebAudioTests.cpp (the no-device path under node) and by the manual browser checklist
        audio/AudioTests.cpp
        audio/LoopbackAudioTests.cpp
        # The C++ twin of the shader cook is a desktop feature: the web ships cooked WGSL and does not build UserShaderCompiler.cpp
        rendering/UserShaderCompilerTests.cpp
    )
    foreach(_excluded IN LISTS N2ENGINE_WEB_EXCLUDED_ENGINE_TESTS)
        if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${_excluded}")
            message(FATAL_ERROR "N2ENGINE_WEB_EXCLUDED_ENGINE_TESTS names a file that does not exist: ${_excluded}")
        endif()
        list(REMOVE_ITEM ENGINE_TEST_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/${_excluded}")
        message(STATUS "Web: engine_tests excludes ${_excluded}")
    endforeach()
endif()

# A build without the particles or soft-body module (N2ENGINE_USE_PARTICLES, N2ENGINE_USE_SOFTBODIES): the tests of that
# module's simulation are left out (its code is not in the engine to test), and modules/LeftOutModulesTests.cpp checks what such
# a build does instead. The tests of what stays (the GPU mode and setting, the health rows' mapping) still run.
set(N2ENGINE_PARTICLES_TESTS
    particles/ParticleCollisionBenchTests.cpp
    particles/ParticleCollisionTests.cpp
    particles/ParticleHeadlessTests.cpp
    scripting/Features445SampleTests.cpp
    particles/ParticleSimulationTests.cpp
    particles/ParticleSystemTests.cpp
    particles/PbdParticleBackendTests.cpp
    physics/PhysXGpuParticlesTests.cpp
    rendering/ParticleRendererTests.cpp
    rendering/SoftwareParticlesGoldenTests.cpp
    scripting/LuaParticleSystemTests.cpp
)
set(N2ENGINE_SOFTBODIES_TESTS
    physics/DeformableCookingTests.cpp
    physics/PhysXGpuSoftBodiesTests.cpp
    scripting/LuaSoftBodyTests.cpp
    softbody/CpuSoftBodyBackendTests.cpp
    softbody/DeformableSoftBodyBackendTests.cpp
    softbody/DeformableSoftBodyComponentTests.cpp
    softbody/SoftBodyComponentTests.cpp
    softbody/SoftBodyHeadlessTests.cpp
    softbody/SoftBodySelectionTests.cpp # its GPU cases use FakePhysicsBackend's soft-body fake, which runs the CPU backend
    softbody/TetrahedraliserTests.cpp
)
# These install fake GPU particle and soft-body drivers into the PhysX backend, which a build without either module refuses
# (GpuProbeTests.cpp stays in every build: only its cases that install a fake driver need both modules, and it guards them)
if(N2ENGINE_PHYSX_AVAILABLE)
    list(APPEND N2ENGINE_SOFTBODIES_TESTS physics/PhysXSoftBodiesBackendTests.cpp)
endif()
# The audio and UI modules (N2ENGINE_USE_AUDIO, N2ENGINE_USE_UI) the same way: the files that only test the module are left out,
# and a test of another subsystem that also needs one skips itself (modules/ModuleGuards.hpp)
set(N2ENGINE_AUDIO_TESTS
    audio/AudioTests.cpp
    audio/LoopbackAudioTests.cpp
)
set(N2ENGINE_UI_TESTS
    rendering/SoftwareImageGoldenTests.cpp
    rendering/SoftwareWorldCanvasGoldenTests.cpp
    rendering/UserShaderImageTests.cpp
    scripting/Features445SampleTests.cpp
    scripting/LuaImageSpriteTests.cpp
    scripting/LuaUITests.cpp
    ui/ButtonTests.cpp
    ui/CanvasScalerTests.cpp
    ui/RectTransformRotationTests.cpp
    ui/ScrollViewTests.cpp
    ui/SliderTests.cpp
    ui/ImageColorEffectsTests.cpp
    ui/ImageCutOutTests.cpp
    ui/LayoutGroupTests.cpp
    ui/NavigationTests.cpp
    ui/UITests.cpp
    ui/UITextCharacterStyleTests.cpp
    ui/UITextOffsetTests.cpp
    ui/UITextOverflowTests.cpp
    ui/UITextTests.cpp
    ui/WorldCanvasTests.cpp
)
# The scripting module (N2ENGINE_USE_SCRIPTING): every test of the Lua runtime and its bindings (all of scripting/, and the files
# whose tests are Lua scripts) is left out of a build without it. Tests of other subsystems that also run a script wrap those
# cases in N2ENGINE_SCRIPTING_ENABLED; modules/LeftOutScriptingTests.cpp has the tests only a build without it can run.
file(GLOB N2ENGINE_SCRIPTING_TESTS RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}/scripting/*.cpp")
list(APPEND N2ENGINE_SCRIPTING_TESTS
    modules/LeftOutModulesTests.cpp # its fixture runs Lua for the left-out modules' bindings
    network/RollbackLuaTests.cpp
    physics/LuaCharacterControllerTests.cpp
    physics/LuaPhysicsQueryTests.cpp
    physics2d/LuaPhysics2DTests.cpp
)
foreach(_n2_module PARTICLES SOFTBODIES AUDIO UI SCRIPTING)
    foreach(_n2_test IN LISTS N2ENGINE_${_n2_module}_TESTS)
        if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${_n2_test}")
            message(FATAL_ERROR "N2ENGINE_${_n2_module}_TESTS names a file that does not exist: ${_n2_test}")
        endif()
        if(NOT N2ENGINE_USE_${_n2_module})
            list(REMOVE_ITEM ENGINE_TEST_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/${_n2_test}")
        endif()
    endforeach()
endforeach()

# The network module (N2ENGINE_USE_NETWORK) the same way: the tests that run a session (server, client, lockstep, rollback,
# replication, prediction) or call one are left out of a build without it. What stays runs in every build: the settings, the
# presets, the validation, the RPC and replication codecs, the fingerprint, the lag-compensation history and n2net.
set(N2ENGINE_NETWORK_TESTS
    network/EntityReplicationTests.cpp
    network/LockstepRelayTests.cpp
    network/NetworkClockInterpolationTests.cpp
    network/NetworkInputSessionTests.cpp
    network/NetworkInputTests.cpp
    network/NetworkPredictionSessionTests.cpp
    network/NetworkPredictionTests.cpp
    network/NetworkProtocolTests.cpp
    network/NetworkReplicationTests.cpp
    network/NetworkRpcTests.cpp
    network/NetworkSessionTests.cpp
    network/NetworkTimeDilationTests.cpp
    network/PluginComponentReplicationTests.cpp
    network/Rollback2DTests.cpp
    network/RollbackAnimationTests.cpp
    network/RollbackEntitiesTests.cpp
    network/RollbackInstanceStateTests.cpp
    network/RollbackLuaTests.cpp
    network/RollbackPluginTests.cpp
    network/RollbackRuntimeTests.cpp
    network/RollbackSessionNetworkTests.cpp
    network/RollbackTests.cpp
    network/StateHashTests.cpp
    network/n2net/N2NetLockstepTests.cpp
    physics/RollbackJointTests.cpp
    physics/RollbackPhysicsTests.cpp
    replay/InputFrameMappingTests.cpp
    replay/LockstepReplayTests.cpp
    scripting/LuaMaterialInstanceTests.cpp
    scripting/LuaPrefabSpawnTests.cpp
    scripting/LuaReplicationTests.cpp
    scripting/LuaStateHashTests.cpp
)
foreach(_n2_test IN LISTS N2ENGINE_NETWORK_TESTS)
    if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${_n2_test}")
        message(FATAL_ERROR "N2ENGINE_NETWORK_TESTS names a file that does not exist: ${_n2_test}")
    endif()
    if(NOT N2ENGINE_USE_NETWORK)
        list(REMOVE_ITEM ENGINE_TEST_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/${_n2_test}")
    endif()
endforeach()

add_executable(engine_tests ${ENGINE_TEST_SOURCES})
if(N2ENGINE_USE_NETWORK)
    target_compile_definitions(engine_tests PRIVATE N2ENGINE_NETWORK_ENABLED=1)
endif()

# On this file only, so a build without Box2D recompiles almost nothing else
if(N2ENGINE_USE_BOX2D)
    set_source_files_properties(physics2d/Physics2DTests.cpp physics2d/LuaPhysics2DTests.cpp physics2d/Joint2DTests.cpp physics2d/Picking2DTests.cpp physics2d/SoftBody2DTests.cpp network/Rollback2DTests.cpp particles/ParticleCollisionTests.cpp particles/ParticleCollisionBenchTests.cpp scripting/Features445SampleTests.cpp PROPERTIES COMPILE_DEFINITIONS N2ENGINE_BOX2D_ENABLED=1)
endif()
# The particles and soft-body modules: on the whole program, not per file as Box2D's, because the shared test fakes
# (particles/FakePhysicsBackend.hpp, included by tests of other subsystems too) run those modules' CPU backends.
# modules/LeftOutModulesTests.cpp has tests only for a module that is left out.
foreach(_n2_module PARTICLES SOFTBODIES AUDIO UI)
    if(N2ENGINE_USE_${_n2_module})
        target_compile_definitions(engine_tests PRIVATE N2ENGINE_${_n2_module}_ENABLED=1)
    endif()
endforeach()
# The scripting module's macro N2ENGINE_SCRIPTING_ENABLED comes from the engine target (PUBLIC), because LuaComponent.hpp differs
# with it; modules/LeftOutScriptingTests.cpp is empty in a build that has the module

target_link_libraries(engine_tests
        PRIVATE
        engine
        n2net # the netcode packet layer and simulator: no engine dependency
        renderer # engine's scene headers include renderer headers
        math
        GTest::gtest
        GTest::gtest_main
)

set_target_properties(engine_tests PROPERTIES
        CXX_STANDARD 23
        CXX_STANDARD_REQUIRED ON
        CXX_EXTENSIONS OFF
)

if (MSVC)
    target_compile_options(engine_tests PRIVATE /W4)
else()
    target_compile_options(engine_tests PRIVATE -Wall -Wextra)
endif()

# lua_project/assets/scene.lua is built headless by LuaSceneTests; tests/assets holds the committed test models
target_compile_definitions(engine_tests PRIVATE
        N2_LUA_PROJECT_DIR="${CMAKE_SOURCE_DIR}/lua_project"
        N2_FEATURES_445_DIR="${CMAKE_SOURCE_DIR}/samples/features-445"
        N2_TEST_ASSETS_DIR="${CMAKE_SOURCE_DIR}/tests/assets"
        N2_RENDERER_SOURCE_DIR="${CMAKE_SOURCE_DIR}/renderer" # OpenGlShaderSourceTests reads the GLSL as text
        N2_ENGINE_SOURCE_DIR="${CMAKE_SOURCE_DIR}/engine" # DeterministicMathSourceScanTests scans the sources as text
        N2_USER_SHADER_FIXTURES_DIR="${CMAKE_SOURCE_DIR}/tests/renderer/fixtures/user-shaders" # the cooked user shaders (UserShaderMaterialTests)
        N2_MATH_SOURCE_DIR="${CMAKE_SOURCE_DIR}/math"
        N2_GOLDEN_REPLAY_DIR="${CMAKE_SOURCE_DIR}/tests/golden/replays" # the replay files of the golden determinism job (C2)
)

# Native plugins (issue #480): the sample, one with simulation state and two broken ones as libraries the tests load, where
# the platform loads libraries. They link nothing: n2plugin.h is all they need. plugins/NativePluginSampleStatic.cpp links
# the sample in as well, and plugins/StatefulPluginStatic.cpp the stateful one (in every build).
if(N2ENGINE_USE_SCRIPTING AND NOT N2ENGINE_PLATFORM_WEB AND NOT N2ENGINE_PLATFORM_ANDROID AND NOT N2ENGINE_PLATFORM_IOS)
    add_library(n2_sample_plugin MODULE ${CMAKE_SOURCE_DIR}/samples/native-plugin/src/sample.c)
    # Another name than the linked-in copy's, so both can be loaded
    target_compile_definitions(n2_sample_plugin PRIVATE "N2_SAMPLE_PLUGIN_NAME=\"n2sample_shared\"")
    add_library(n2_stateful_plugin MODULE plugins/fixtures/stateful.c)
    target_compile_definitions(n2_stateful_plugin PRIVATE "N2_STATEFUL_PLUGIN_NAME=\"n2stateful_shared\"")
    add_library(n2_no_entry_plugin MODULE plugins/fixtures/no_entry.c)
    add_library(n2_future_abi_plugin MODULE plugins/fixtures/future_abi.c)
    # The C++ sample (n2plugin.hpp, issue #563); plugins/CppPluginTests.cpp links it in as well
    add_library(n2_sample_cpp_plugin MODULE ${CMAKE_SOURCE_DIR}/samples/native-plugin-cpp/src/sample.cpp)
    target_compile_definitions(n2_sample_cpp_plugin PRIVATE "N2_SAMPLE_CPP_PLUGIN_NAME=\"n2samplecpp_shared\"")
    set_target_properties(n2_sample_cpp_plugin PROPERTIES
            CXX_STANDARD 20 # what the header asks for, not the engine's 23
            CXX_STANDARD_REQUIRED ON
            CXX_VISIBILITY_PRESET hidden)
    foreach(_n2_plugin n2_sample_plugin n2_sample_cpp_plugin n2_stateful_plugin n2_no_entry_plugin n2_future_abi_plugin)
        target_include_directories(${_n2_plugin} PRIVATE ${CMAKE_SOURCE_DIR}/plugins/include)
        set_target_properties(${_n2_plugin} PROPERTIES
                C_STANDARD 11
                C_STANDARD_REQUIRED ON
                C_VISIBILITY_PRESET hidden
                LIBRARY_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/test-plugins)
        add_dependencies(engine_tests ${_n2_plugin})
    endforeach()
    target_compile_definitions(engine_tests PRIVATE
            N2_SAMPLE_PLUGIN_PATH="$<TARGET_FILE:n2_sample_plugin>"
            N2_SAMPLE_CPP_PLUGIN_PATH="$<TARGET_FILE:n2_sample_cpp_plugin>"
            N2_STATEFUL_PLUGIN_PATH="$<TARGET_FILE:n2_stateful_plugin>"
            N2_NO_ENTRY_PLUGIN_PATH="$<TARGET_FILE:n2_no_entry_plugin>"
            N2_FUTURE_ABI_PLUGIN_PATH="$<TARGET_FILE:n2_future_abi_plugin>")
endif()

# With the optional FBX/OBJ importer (N2ENGINE_MODEL_UFBX) the model tests also load the committed FBX; without it they
# check that an .fbx is refused
if (N2ENGINE_MODEL_UFBX)
    target_compile_definitions(engine_tests PRIVATE N2ENGINE_MODEL_UFBX=1)
endif()

# tests/common has the glTF file builder the model tests share with tests/assetimport
target_include_directories(engine_tests PRIVATE ${CMAKE_SOURCE_DIR}/tests/common)
# The SDL gamepad tests plug in SDL's own virtual gamepads
if (TARGET SDL3::SDL3-static)
    target_link_libraries(engine_tests PRIVATE SDL3::SDL3-static)
    target_compile_definitions(engine_tests PRIVATE N2ENGINE_SDL_GAMEPADS=1)
endif ()
# engine/src: tests of the engine's private headers (input/GlfwInputMapping.hpp: the GLFW device's tables)
target_include_directories(engine_tests PRIVATE ${CMAKE_SOURCE_DIR}/engine/src)

# ctest's --timeout applies to each registered test, and the MSVC Debug run of the whole program came within seconds of CI's
# 600 s (597 s on 2026-11-25). There it runs as N2_ENGINE_TEST_SHARDS GoogleTest shards, one after another (RUN_SERIAL: the
# tests share temporary folders and loopback ports), so each shard has its own limit. Every shard's name starts with
# engine_tests, so `ctest -R engine_tests` still selects all of them. Everywhere else it is one test.
set(N2_ENGINE_TEST_SHARDS 4)

# add_engine_test_shards([CONFIGURATIONS <config>...])
function(add_engine_test_shards)
    math(EXPR _last "${N2_ENGINE_TEST_SHARDS} - 1")
    foreach(_shard RANGE ${_last})
        math(EXPR _number "${_shard} + 1")
        set(_name engine_tests_shard${_number}of${N2_ENGINE_TEST_SHARDS})
        add_test(NAME ${_name} COMMAND engine_tests ${ARGN})
        set_tests_properties(${_name} PROPERTIES
                ENVIRONMENT "GTEST_TOTAL_SHARDS=${N2_ENGINE_TEST_SHARDS};GTEST_SHARD_INDEX=${_shard}"
                RUN_SERIAL TRUE)
    endforeach()
endfunction()

if(MSVC AND CMAKE_CONFIGURATION_TYPES)
    # A multi-config generator picks the configuration at test time (ctest -C <config>)
    add_engine_test_shards(CONFIGURATIONS Debug)
    add_test(NAME engine_tests COMMAND engine_tests CONFIGURATIONS Release RelWithDebInfo MinSizeRel)
elseif(MSVC AND CMAKE_BUILD_TYPE STREQUAL "Debug")
    add_engine_test_shards()
else()
    add_test(NAME engine_tests COMMAND engine_tests)
endif()
