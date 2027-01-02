file(GLOB_RECURSE ENGINE_SOURCES
    "src/*.cpp"
    "src/*.cc"
    "src/*.cxx"
)

# n2net (the netcode's packet layer and network simulator) has no engine dependency: it is its own library, below, and
# the engine links it (the world layer in src/network/ runs n2net Connections). Keep its sources out of the engine's glob.
list(FILTER ENGINE_SOURCES EXCLUDE REGEX "/src/network/n2net/")
# n2security (the shared admission policy, token files and crypto wrappers) is its own library too, below
list(FILTER ENGINE_SOURCES EXCLUDE REGEX "/src/security/")

# The particles and soft-body modules (N2ENGINE_USE_PARTICLES, N2ENGINE_USE_SOFTBODIES; docs/project-modules.html). A module
# is its simulation: the backends (CPU, WebGPU, and the PhysX GPU one with its driver), and for particles the emitter and the
# billboards, for soft bodies the tetrahedraliser. Off, those sources are not compiled at all, so nothing can still reach
# them. What stays is the component (ParticleSystem.cpp, SoftBody.cpp: fields, registration, Lua's methods), the backend
# selection and the usage counts of the health rows. The few files that name a module's code get its definition on
# themselves only (below), like Box2D's, so the headers and every other file are the same whatever the options.
set(N2ENGINE_PARTICLES_SOURCES
    src/particles/CpuParticleBackend.cpp
    src/particles/ParticleBillboards.cpp
    src/particles/ParticleEmitter.cpp
    src/particles/PbdParticleBackend.cpp
    src/particles/PbdPresets.cpp
    src/particles/WebGpuParticleBackend.cpp
    src/physics/physx/PhysXPbdDriver.cpp
)
set(N2ENGINE_SOFTBODIES_SOURCES
    src/physics/CpuSoftBodyBackend.cpp
    src/softbody/DeformableSoftBodyBackend.cpp
    src/softbody/Tetrahedraliser.cpp
    src/softbody/WebGpuSoftBodyBackend.cpp
    src/physics/physx/DeformableCooking.cpp
    src/physics/physx/PhysXDeformableDriver.cpp
)
foreach(_n2_module PARTICLES SOFTBODIES)
    foreach(_n2_source IN LISTS N2ENGINE_${_n2_module}_SOURCES)
        if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${_n2_source}")
            message(FATAL_ERROR "N2ENGINE_${_n2_module}_SOURCES names a file that does not exist: ${_n2_source}")
        endif()
        if(NOT N2ENGINE_USE_${_n2_module})
            list(REMOVE_ITEM ENGINE_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/${_n2_source}")
        endif()
    endforeach()
    if(N2ENGINE_USE_${_n2_module})
        set_property(SOURCE src/rendering/ParticleSystem.cpp src/physics/SoftBody.cpp src/physics/physx/PhysXBackend.cpp
                     src/Application.cpp APPEND PROPERTY COMPILE_DEFINITIONS N2ENGINE_${_n2_module}_ENABLED=1)
    endif()
endforeach()

# The navigation module (N2ENGINE_USE_NAVIGATION; docs/project-modules.html) is baking and searching meshes, with the vendored
# Recast and Detour, which only these two files name. Without it NavMesh.cpp compiles to a mesh that cannot be made, and
# NavMeshSurface and NavAgent keep their data. LINK_ONLY and the flags on the two files, as for Box2D below.
if(NOT N2ENGINE_USE_NAVIGATION)
    list(REMOVE_ITEM ENGINE_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/src/navigation/NavMeshBake.cpp")
endif()

# The animation module (N2ENGINE_USE_ANIMATION; docs/project-modules.html): moving objects by clips, and skinned meshes by those
# objects. Without it Animator and SkinnedMesh keep their data and do nothing, and the linker drops what only they call. Clips and skins stay: a Model imports them.
if(N2ENGINE_USE_ANIMATION)
    set_property(SOURCE src/animation/Animator.cpp src/animation/SkinnedMesh.cpp APPEND PROPERTY COMPILE_DEFINITIONS N2ENGINE_ANIMATION_ENABLED=1)
endif()

# The audio and UI modules (N2ENGINE_USE_AUDIO, N2ENGINE_USE_UI; docs/project-modules.html), the same way. Audio is the audio system's device code (the
# decoders in AudioLoaders.cpp stay, see below); without it the root
# CMakeLists.txt links a no-op OpenAL in place of OpenAL Soft. UI is the layout, the drawing and the pointer hits. What stays
# is every component with its fields, registration and Lua methods, and the headers are the same whatever the options
# (AudioSystem::IsInBuild and UISystem::IsInBuild say which build this is).
# AudioLoaders.cpp (the decoders) stays in every build: editor-server previews waveforms with the decoders the engine library
# holds. Nothing in a game calls them without the audio module, and the linker drops them from a player.
set(N2ENGINE_AUDIO_SOURCES)
set(N2ENGINE_AUDIO_DEFINED_ON src/audio/AudioSystem.cpp src/audio/AudioClipLoader.cpp)
set(N2ENGINE_UI_SOURCES)
set(N2ENGINE_UI_DEFINED_ON src/ui/UISystem.cpp src/ui/Image.cpp src/ui/UIText.cpp)
foreach(_n2_module AUDIO UI)
    foreach(_n2_source IN LISTS N2ENGINE_${_n2_module}_SOURCES N2ENGINE_${_n2_module}_DEFINED_ON)
        if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${_n2_source}")
            message(FATAL_ERROR "The ${_n2_module} module's lists name a file that does not exist: ${_n2_source}")
        endif()
    endforeach()
    if(N2ENGINE_USE_${_n2_module})
        set_property(SOURCE ${N2ENGINE_${_n2_module}_DEFINED_ON} APPEND PROPERTY COMPILE_DEFINITIONS N2ENGINE_${_n2_module}_ENABLED=1)
    else()
        foreach(_n2_source IN LISTS N2ENGINE_${_n2_module}_SOURCES)
            list(REMOVE_ITEM ENGINE_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/${_n2_source}")
        endforeach()
    endif()
endforeach()

# The scripting module (N2ENGINE_USE_SCRIPTING; docs/project-modules.html): the Lua runtime and every binding. OFF removes all of
# src/scripting except the new-script template (plain text) and src/scripting/LuaComponentInert.cpp, which stands in for the
# LuaComponent so a scene saved with scripts still loads (the data kept, nothing run, one warning). ON drops that stand-in. The
# macro is PUBLIC, because LuaComponent.hpp is a different class in the two builds; Lua and sol2 are linked only with the module.
file(GLOB_RECURSE N2ENGINE_SCRIPTING_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/src/scripting/*.cpp")
set(N2ENGINE_SCRIPTING_KEPT "${CMAKE_CURRENT_SOURCE_DIR}/src/scripting/LuaScriptTemplate.cpp")
if(NOT EXISTS "${N2ENGINE_SCRIPTING_KEPT}" OR NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/scripting/LuaComponentInert.cpp")
    message(FATAL_ERROR "The scripting module's lists name a file that does not exist")
endif()
if(N2ENGINE_USE_SCRIPTING)
    list(REMOVE_ITEM ENGINE_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/src/scripting/LuaComponentInert.cpp")
else()
    list(REMOVE_ITEM N2ENGINE_SCRIPTING_SOURCES ${N2ENGINE_SCRIPTING_KEPT} "${CMAKE_CURRENT_SOURCE_DIR}/src/scripting/LuaComponentInert.cpp")
    list(REMOVE_ITEM ENGINE_SOURCES ${N2ENGINE_SCRIPTING_SOURCES})
endif()

# The network module (N2ENGINE_USE_NETWORK; docs/project-modules.html) is the online part of the netcode: the server and client
# sessions, the lockstep and rollback runtimes, replication, prediction, interpolation, the clock and the Network Lua table.
# What stays in every build: the components (NetworkObject, NetworkTransform, LagCompensatedHitbox), the settings, presets and
# validation (the Network health row), the RPC and replication-codec registries, the prefab table, the input layout, the
# fingerprint (a registry hash, so it is the same whatever the option) and n2net, which the replay system uses and which is
# its own library below. The few files that call a session get N2ENGINE_NETWORK_ENABLED on themselves only.
set(N2ENGINE_NETWORK_SOURCES
    src/network/ClientEntityReplicator.cpp
    src/network/EntityWire.cpp
    src/network/LockstepInputMapping.cpp
    src/network/LockstepProtocol.cpp
    src/network/LockstepRelay.cpp
    src/network/LockstepRuntime.cpp
    src/network/NetworkClient.cpp
    src/network/NetworkClock.cpp
    src/network/NetworkInput.cpp
    src/network/NetworkInterpolation.cpp
    src/network/NetworkPrediction.cpp
    src/network/NetworkProtocol.cpp
    src/network/NetworkReplication.cpp
    src/network/NetworkServer.cpp
    src/network/NetworkTimeDilation.cpp
    src/network/ReplicationLayout.cpp
    src/network/RollbackEvents.cpp
    src/network/RollbackRuntime.cpp
    src/network/RollbackSession.cpp
    src/network/RollbackWorld.cpp
    src/network/ServerEntityReplicator.cpp
    src/network/SessionEntities.cpp
    src/network/StateHash.cpp
    src/scripting/bindings/LuaNetworkBindings.cpp
    src/scripting/bindings/LuaNetworkInterestBindings.cpp
)
set(N2ENGINE_NETWORK_DEFINED_ON src/Application.cpp src/scripting/LuaComponent.cpp src/scripting/LuaRuntime.cpp
    src/scripting/bindings/LuaPhysicsBindings.cpp src/prefabs/PrefabSpawn.cpp src/navigation/NavAgent.cpp
    src/navigation/Walkers.cpp)
foreach(_n2_source IN LISTS N2ENGINE_NETWORK_SOURCES N2ENGINE_NETWORK_DEFINED_ON)
    if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${_n2_source}")
        message(FATAL_ERROR "The network module's lists name a file that does not exist: ${_n2_source}")
    endif()
endforeach()
if(N2ENGINE_USE_NETWORK)
    set_property(SOURCE ${N2ENGINE_NETWORK_DEFINED_ON} APPEND PROPERTY COMPILE_DEFINITIONS N2ENGINE_NETWORK_ENABLED=1)
else()
    foreach(_n2_source IN LISTS N2ENGINE_NETWORK_SOURCES)
        list(REMOVE_ITEM ENGINE_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/${_n2_source}")
    endforeach()
endif()

# The desktop platform backend and the GLFW input device are GLFW's only callers (build targets stage 6): not in the web
# build, which has no GLFW (its player runs on the headless backend)
if (N2ENGINE_PLATFORM_WEB OR N2ENGINE_PLATFORM_ANDROID OR N2ENGINE_PLATFORM_IOS)
    set(N2ENGINE_NO_GLFW ON)
    list(FILTER ENGINE_SOURCES EXCLUDE REGEX "/src/platform/DesktopGlfwHost\.cpp$")
    list(FILTER ENGINE_SOURCES EXCLUDE REGEX "/src/input/GlfwInputDevice\.cpp$")
endif ()

if (N2ENGINE_NO_GLFW OR NOT N2ENGINE_SDL_GAMEPADS)
    list(FILTER ENGINE_SOURCES EXCLUDE REGEX "/src/input/SdlGamepads\.cpp$")
endif ()

# The C++ twin of the shader cook (UserShaderCompiler: user shaders, stage 7) is for desktop builds: the web ships cooked WGSL (and its
# size budget is tight), Shader::MakeRuntimeBlob says so there
if (N2ENGINE_PLATFORM_WEB)
    list(FILTER ENGINE_SOURCES EXCLUDE REGEX "/src/rendering/UserShaderCompiler\.cpp$")
endif ()

add_library(engine STATIC
    ${ENGINE_SOURCES}
)

# macOS: the Dock icon is Cocoa's. OBJCXX is not enabled as a language: that would make CMake compile GLFW's .m files as
# Objective-C++, which they are not. The .mm file is a C++ source to CMake, and the compiler reads it by its extension
if (APPLE AND NOT N2ENGINE_NO_GLFW)
    target_sources(engine PRIVATE src/platform/MacDockIcon.mm)
    set_source_files_properties(src/platform/MacDockIcon.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    target_link_libraries(engine PRIVATE "-framework Cocoa")
endif ()

# The preferred languages (src/platform/Languages.cpp), on macOS and iOS
if (APPLE)
    target_link_libraries(engine PRIVATE "-framework CoreFoundation")
endif ()

target_include_directories(engine
    PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    # n2plugin.h, the whole interface a native plugin is written against (src/plugins, issue #480)
    $<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/plugins/include>
    $<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/external/nlohmann/include>
    $<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/external/dr_libs/include>
    $<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/external/stb_vorbis/include>
    $<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/external/lua>
    $<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/external/sol2/include>
    $<INSTALL_INTERFACE:include>
    PRIVATE
    src
)

set_target_properties(engine PROPERTIES
    CXX_STANDARD 23
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)

# The pack readers (engine/src/io/Pack*.cpp; docs/packs.html): zip inflate and the 7z decoder, private to the engine
target_link_libraries(engine PRIVATE n2_miniz n2_lzma7z)
# Its headers have scopes (diagnostics/FrameStats.hpp)
target_link_libraries(engine PUBLIC N2Engine::profiler)

# The engine version (engine/Version.hpp): the root project's (engine declares no project of its own)
target_compile_definitions(engine PRIVATE N2ENGINE_VERSION="${PROJECT_VERSION}")

# The Lua allocator's fault hook (LuaRuntime.cpp): lets a test refuse the state's growth allocations from the Nth on, so
# a registry growth fails where the test wants it. Compiled in only when the unit tests are built; a shipped build
# (N2ENGINE_BUILD_TESTS=OFF) has neither the hook's functions nor its check in the allocator.
if (N2ENGINE_BUILD_TESTS AND N2ENGINE_USE_SCRIPTING)
    target_compile_definitions(engine PRIVATE N2ENGINE_LUA_ALLOC_FAULT_HOOK=1)
endif ()

# Debug define — works with multi-config generators (VS) too.
target_compile_definitions(engine PUBLIC
    $<$<CONFIG:Debug>:N2ENGINE_DEBUG=1>
)

# sol2 only type-checks Lua arguments in debug builds by default; without this, a wrong argument from a
# script (nil, a different usertype, `.` instead of `:`) is an unchecked cast in Release. PUBLIC so every
# target that includes sol through the engine agrees on sol's layout (a mismatch would be an ODR violation).
target_compile_definitions(engine PUBLIC SOL_ALL_SAFETIES_ON=1)
# The scripting module is in this build: LuaComponent is the real class (LuaComponent.hpp), not the inert one
if(N2ENGINE_USE_SCRIPTING)
    target_compile_definitions(engine PUBLIC N2ENGINE_SCRIPTING_ENABLED=1)
    target_link_libraries(engine PUBLIC lua)
endif()

# PhysX is optional (N2ENGINE_USE_PHYSX, or the binaries failed to download). Without it the engine
# runs with no physics backend: components cope with a null backend and health reports it Disabled.
if (N2ENGINE_PHYSX_AVAILABLE)
    target_compile_definitions(engine PUBLIC N2ENGINE_PHYSX_ENABLED=1)
    target_include_directories(engine PUBLIC $<BUILD_INTERFACE:${PHYSX_INCLUDE_DIR}>)
    target_link_libraries(engine PUBLIC ${PHYSX_LIBS})
    if (N2ENGINE_PLATFORM_WEB)
        # The web libraries (cmake/PhysXWeb.cmake) are static, CPU-only, with PhysX's scalar math: the SIMD path needs
        # WebAssembly SIMD. Every target that includes the PhysX headers must see the same macro as the libraries
        # were built with (scripts/web-build-physx.sh), hence PUBLIC. Full library paths, no link directory.
        target_compile_definitions(engine PUBLIC PX_SIMD_DISABLED=1)
    elseif (WIN32)
        target_link_directories(engine PUBLIC
            ${PHYSX_ROOT}/physx/bin/win.x86_64.vc143.mt/$<IF:$<CONFIG:Debug>,debug,release>
        )
        # No executable may need PhysXGpu_64.dll to start: a package of a game with physics.gpu off leaves it out. The one
        # symbol imported from it (PxSetPhysXGpuProfilerCallback) is referenced by the PVD SDK alone, which only a Debug
        # build uses (N2ENGINE_PHYSX_HAS_PVD, PhysXBackend.hpp), so there the DLL is delay-loaded, and PhysXBackend lets
        # PVD make the call only once the DLL has loaded. A Release build has no such import (CI runs a Release package
        # without the DLL). PUBLIC: every executable that links the engine. LNK4199: one with no import from the DLL.
        if (MSVC AND "PhysXGpu_64" IN_LIST PHYSX_LIBS)
            target_link_libraries(engine PUBLIC $<$<CONFIG:Debug>:delayimp>)
            target_link_options(engine PUBLIC
                "$<$<CONFIG:Debug>:LINKER:/DELAYLOAD:PhysXGpu_64.dll>"
                "$<$<CONFIG:Debug>:LINKER:/IGNORE:4199>"
            )
        endif ()
    elseif (UNIX AND NOT APPLE)
        # Static Release-only libraries (full paths in PHYSX_LIBS, from the root CMakeLists.txt): every configuration
        # links them. They are the NDEBUG flavour; the PhysX headers do not require NDEBUG on Linux (that check is
        # Windows-only), and the engine never defines PX_CHECKED or PX_DEBUG.
        target_link_directories(engine PUBLIC ${PHYSX_LIB_DIR})
    endif ()
endif ()

# Jolt Physics is optional (N2ENGINE_USE_JOLT): the second 3D backend (engine/src/physics/jolt/JoltBackend.cpp). PUBLIC so a
# target that includes the engine headers sees N2ENGINE_JOLT_ENABLED (the engine's tests, the hosts) and every target
# that holds Jolt's inline math is compiled with the floating-point and instruction-set flags Jolt::Jolt carries
# (cmake/jolt/CMakeLists.txt). Without it the backend's sources compile to nothing.
if (N2ENGINE_USE_JOLT)
    target_compile_definitions(engine PUBLIC N2ENGINE_JOLT_ENABLED=1)
    target_link_libraries(engine PUBLIC Jolt::Jolt)
endif ()

# Box2D is optional (N2ENGINE_USE_BOX2D): 2D physics, in engine/src/physics2d. Only Physics2DWorld.cpp names Box2D, so only it
# gets Box2D's headers and floating-point flags; LINK_ONLY keeps those flags off the rest of the engine, whose 3D physics and
# determinism numbers must not change. Without it that file compiles to a Create that returns null, and no Box2D code is in
# the binary (docs/physics2d.html#stripping).
if (N2ENGINE_USE_BOX2D)
    target_link_libraries(engine PRIVATE $<LINK_ONLY:box2d::box2d>)
    get_target_property(_n2_box2d_compile_options box2d INTERFACE_COMPILE_OPTIONS)
    set_source_files_properties(src/physics2d/Physics2DWorld.cpp PROPERTIES
        COMPILE_DEFINITIONS N2ENGINE_BOX2D_ENABLED=1
        INCLUDE_DIRECTORIES "${CMAKE_SOURCE_DIR}/external/box2d/include"
        COMPILE_OPTIONS "${_n2_box2d_compile_options}"
    )
endif ()

if (N2ENGINE_USE_NAVIGATION)
    target_link_libraries(engine PRIVATE $<LINK_ONLY:recastnavigation>)
    get_target_property(_n2_recast_compile_options recastnavigation INTERFACE_COMPILE_OPTIONS)
    get_target_property(_n2_recast_includes recastnavigation INTERFACE_INCLUDE_DIRECTORIES)
    set_source_files_properties(src/navigation/NavMesh.cpp src/navigation/NavMeshBake.cpp PROPERTIES
        COMPILE_DEFINITIONS "N2ENGINE_NAVIGATION_ENABLED=1;DT_POLYREF64=1"
        INCLUDE_DIRECTORIES "${_n2_recast_includes}"
        COMPILE_OPTIONS "${_n2_recast_compile_options}"
    )
endif ()

if (WIN32)
    set_target_properties(engine PROPERTIES
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>"
    )
    target_compile_options(engine PRIVATE /bigobj)
    # GetProcessMemoryInfo (src/diagnostics/ProcessMemory.cpp): kernel32's K32 name on Windows 7 and later, psapi for the rest
    target_link_libraries(engine PRIVATE psapi)
endif ()

# Web, Android and Apple (libc++): the standard library has no std::generator (external/web-stubs/include/generator stands in)
if (N2ENGINE_PLATFORM_WEB OR N2ENGINE_PLATFORM_ANDROID OR APPLE)
    target_link_libraries(engine PUBLIC n2_web_cxx_compat)
endif ()
# The prelude templates of the user shaders (renderer/shaders/user/prelude) as a generated include, so the C++ twin of the cook
# (UserShaderCompiler) builds the same GLSL without reading files from disk. Rewritten only when the text changes.
set(N2_PRELUDE_DIR ${CMAKE_SOURCE_DIR}/renderer/shaders/user/prelude)
set(N2_PRELUDE_INC ${CMAKE_CURRENT_BINARY_DIR}/generated/UserShaderPrelude.inc)
set(N2_PRELUDE_TEXT "")
foreach (_n2_template IN ITEMS vulkan.glsl webgpu.glsl opengl.glsl common-lighting.glsl lighting-std140.glsl nan-shims.glsl
                               texture-atlas.glsl vertex-common.glsl vertex-vulkan.glsl vertex-webgpu.glsl vertex-opengl.glsl)
    file(READ ${N2_PRELUDE_DIR}/${_n2_template} _n2_content)
    string(REPLACE "\r" "" _n2_content "${_n2_content}")
    string(APPEND N2_PRELUDE_TEXT "{\"${_n2_template}\", R\"N2PRELUDE(${_n2_content})N2PRELUDE\"},\n")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${N2_PRELUDE_DIR}/${_n2_template})
endforeach ()
set(N2_PRELUDE_OLD "")
if (EXISTS ${N2_PRELUDE_INC})
    file(READ ${N2_PRELUDE_INC} N2_PRELUDE_OLD)
endif ()
if (NOT "${N2_PRELUDE_OLD}" STREQUAL "${N2_PRELUDE_TEXT}")
    file(WRITE ${N2_PRELUDE_INC} "${N2_PRELUDE_TEXT}")
endif ()
target_include_directories(engine PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/generated)

# dlopen, for the native plugin loader (src/plugins/PluginRegistry.cpp); empty on Windows and where libc holds it
target_link_libraries(engine PRIVATE ${CMAKE_DL_LIBS})
# ON leaves the library calls (dlopen, LoadLibrary) out of the loader, as the web and iOS builds do: for a private target
# whose system loads none (docs/private-targets.html#plugins). Plugins then come only from the player's linked list.
if (N2ENGINE_NO_PLUGIN_LIBRARIES)
    target_compile_definitions(engine PRIVATE N2ENGINE_NO_PLUGIN_LIBRARIES=1)
endif ()

# Gamepads through SDL (cmake/SdlGamepads.cmake): only where the GLFW input device is, whose gamepad half it answers
if (N2ENGINE_SDL_GAMEPADS AND NOT N2ENGINE_NO_GLFW)
    include(${CMAKE_SOURCE_DIR}/cmake/SdlGamepads.cmake)
    target_link_libraries(engine PRIVATE SDL3::SDL3-static)
    target_compile_definitions(engine PRIVATE N2ENGINE_SDL_GAMEPADS=1)
endif ()

# The runtime shader compiler: glslang, linked only into a build that asks for it (cmake/Glslang.cmake)
if (N2ENGINE_RUNTIME_SHADER_COMPILER)
    if (N2ENGINE_PLATFORM_WEB OR N2ENGINE_PLATFORM_ANDROID OR N2ENGINE_PLATFORM_IOS)
        message(FATAL_ERROR "N2ENGINE_RUNTIME_SHADER_COMPILER is for desktop builds: the web, Android and iOS players ship cooked payloads")
    endif ()
    include(${CMAKE_SOURCE_DIR}/cmake/Glslang.cmake)
    target_link_libraries(engine PRIVATE glslang SPIRV glslang-default-resource-limits)
    target_compile_definitions(engine PRIVATE N2ENGINE_RUNTIME_SHADER_COMPILER=1)
    message(STATUS "Runtime shader compiler: glslang ${N2_GLSLANG_VERSION} linked into the engine")
endif ()

# No GLFW in this build (the web, Android): the platform layer's desktop backend is not compiled (HeadlessHost.cpp)
if (N2ENGINE_NO_GLFW)
    target_compile_definitions(engine PRIVATE N2ENGINE_NO_GLFW=1)
endif ()

target_link_libraries(engine
    PRIVATE
    renderer
    # The WGSL of the WebGPU particle and soft-body backends (header only, generated by renderer/CMakeLists.txt in every
    # build, so the backends compile everywhere; they run only on a renderer that offers compute)
    renderer_webgpu_shaders
    MathCore::math
    N2Engine::assetimport # image decoding for Texture assets; no assetimport type is in an engine header
    PUBLIC
    OpenAL::OpenAL # public audio headers include <AL/al.h>
    N2Engine::text # public: engine/text/Font.hpp exposes the text library's types
    n2net # public: the network headers (NetworkServer, NetworkClient) expose its Connection and ITransport
)

# == n2net: ITransport, the in-memory SimTransport, the packet layer (acks, reliable and unreliable channels,
# fragmentation), the join tokens and, on native platforms only, UdpTransport and SecureTransport (the handshake and the
# sealed packets). Everything but those two is standard library only (plus n2security, below): no sockets, no threads, no
# platform headers, no engine types, so it builds the same on Windows, Linux, arm64 and the single-threaded web build.
# UdpTransport.cpp uses BSD sockets or Winsock and compiles to nothing under Emscripten (N2NET_HAS_UDP is 0 there);
# SecureTransport.cpp needs n2security's crypto and compiles to nothing without it (N2NET_HAS_SECURE is 0 on the web
# build). Headers are under include/engine/network/n2net/.
file(GLOB N2NET_SOURCES "src/network/n2net/*.cpp")
add_library(n2net STATIC ${N2NET_SOURCES})
add_library(N2Engine::n2net ALIAS n2net)

target_include_directories(n2net
    PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
)

set_target_properties(n2net PROPERTIES
    CXX_STANDARD 23
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)

# n2security: Security::Crypto (it wraps n2_mbedcrypto) and the admission policy SecureTransport uses
target_link_libraries(n2net PUBLIC n2security)
if (TARGET n2_mbedcrypto)
    target_link_libraries(n2net PRIVATE n2_mbedcrypto)
endif ()
if (EMSCRIPTEN)
    target_link_options(n2net PUBLIC "-lwebsocket.js")
endif ()

# Winsock for UdpTransport (the web build has no UdpTransport and no Winsock)
if (WIN32)
    target_link_libraries(n2net PUBLIC ws2_32)
endif ()

if (MSVC)
    target_compile_options(n2net PRIVATE /W4)
else ()
    target_compile_options(n2net PRIVATE -Wall -Wextra)
endif ()

# == n2security: the socket-free admission policy (PeerAddress, RateLimiter, TokenBucket, PreAuthSlots), the token files
# (TokenTable) shared by the editor host and the netcode, and Security::Crypto, thin wrappers over the vendored Mbed TLS's
# crypto modules (n2_mbedcrypto). Native builds link the crypto library and define N2SECURITY_HAS_CRYPTO=1; the web build
# has none (cmake/mbedtls is not added there), so there Crypto.cpp compiles to functions that report failure and
# N2SECURITY_HAS_CRYPTO is 0. No Mbed TLS type reaches a header here, so the library's include directories stay private.
file(GLOB N2SECURITY_SOURCES "src/security/*.cpp")
add_library(n2security STATIC ${N2SECURITY_SOURCES})
add_library(N2Engine::n2security ALIAS n2security)

target_include_directories(n2security
    PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    PRIVATE
    ${CMAKE_SOURCE_DIR}/external/nlohmann/include
)

set_target_properties(n2security PROPERTIES
    CXX_STANDARD 23
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)

if (TARGET n2_mbedcrypto)
    target_link_libraries(n2security PRIVATE n2_mbedcrypto)
    target_compile_definitions(n2security PUBLIC N2SECURITY_HAS_CRYPTO=1)
else ()
    target_compile_definitions(n2security PUBLIC N2SECURITY_HAS_CRYPTO=0)
endif ()

if (WIN32)
    set_target_properties(n2security PROPERTIES
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>"
    )
endif ()

if (MSVC)
    target_compile_options(n2security PRIVATE /W4)
else ()
    target_compile_options(n2security PRIVATE -Wall -Wextra)
endif ()
