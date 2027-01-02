cmake_minimum_required(VERSION 3.25)
# Named: the Xcode generator writes <name>.xcodeproj (a project named "." made "..xcodeproj", which xcodebuild refuses)
project(N2Engine VERSION 1.0.0 LANGUAGES CXX C)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)

if(MSVC OR (WIN32 AND CMAKE_CXX_COMPILER_ID MATCHES "Clang"))
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

if(MSVC)
    add_compile_options(/MP)
    # The MSVC STL's temporary buffer for stable_sort/stable_partition/inplace_merge uses std::aligned_storage, and newer
    # toolsets static_assert on an over-aligned element type (our math types are alignas(16)) unless this is defined.
    # Everything is built in one tree with one STL, so the layout change is harmless. Also true for clang-cl (MSVC STL).
    add_compile_definitions(_ENABLE_EXTENDED_ALIGNED_STORAGE)
endif()

# A game's list of engine modules decides the options below (docs/project-modules.html)
include(cmake/N2EngineModules.cmake)
# A game's native plugins as part of the build: linked into the web and iOS players, built as libraries for Android
# (docs/scripting-lua.html#native-plugins)
include(cmake/N2EnginePlugins.cmake)

option(N2ENGINE_BUILD_TESTS "Build unit tests" ON)
option(N2ENGINE_USE_PHYSX "Use PhysX physics backend" ON)
# ON compiles the native plugin loader without shared-library calls (dlopen, LoadLibrary), as the web and iOS builds do, for a
# private target whose system has none (docs/private-targets.html#plugins). Only linked plugins load.
option(N2ENGINE_NO_PLUGIN_LIBRARIES "Compile the native plugin loader without dlopen/LoadLibrary" OFF)
# ON builds the vendored Jolt Physics (external/JoltPhysics) as the static library Jolt::Jolt, always cross-platform
# deterministic (cmake/jolt/CMakeLists.txt), links it into the engine (the Jolt physics backend, selected by the project
# setting physics.backend) and, with the tests, builds its smoke test (tests/jolt). OFF (the default) builds none of it
# and the engine has no Jolt backend.
option(N2ENGINE_USE_JOLT "Build the vendored Jolt Physics library and the engine's Jolt physics backend" OFF)
# ON builds the vendored Box2D (external/box2d) as the static library box2d::box2d (cmake/box2d/CMakeLists.txt), links it into
# the engine (2D physics, engine/src/physics2d) and, with the tests, builds its smoke test (tests/box2d). OFF leaves Box2D
# out of the binary: 2D components keep their data and do nothing, for a game that does not use 2D physics.
option(N2ENGINE_USE_BOX2D "Build the vendored Box2D library" ON)
# OFF leaves the particle simulation out of the engine (its CPU, WebGPU and PhysX GPU backends, the emitter and the billboards),
# and OFF for soft bodies their simulation (the CPU, WebGPU and PhysX GPU backends and the tetrahedraliser). ParticleSystem and
# SoftBody stay registered and keep their data, and do nothing (docs/project-modules.html). A project's build.modules list
# sets them ("particles", "softbodies").
option(N2ENGINE_USE_PARTICLES "Build the particle simulation (ParticleSystem)" ON)
option(N2ENGINE_USE_SOFTBODIES "Build the soft-body simulation (SoftBody)" ON)
message(STATUS "Engine modules: particles ${N2ENGINE_USE_PARTICLES}, softbodies ${N2ENGINE_USE_SOFTBODIES}")
# OFF leaves out the baking and searching of navigation meshes, with the vendored Recast and Detour (external/recastnavigation,
# cmake/recast): NavMeshSurface and NavAgent stay registered and keep their data, and nobody walks. The key is "navigation".
option(N2ENGINE_USE_NAVIGATION "Build navigation meshes (NavMeshSurface, NavAgent)" ON)
# OFF leaves out playing animations: Animator stays registered and keeps its data, and models still import their clips. The key
# is "animation".
option(N2ENGINE_USE_ANIMATION "Build playing animations (Animator)" ON)
# OFF leaves out joining Arabic letters and showing right-to-left text in its order, with the vendored HarfBuzz and SheenBidi
# (cmake/textshaping): such text is then drawn letter by letter from left to right. The key is "textshaping".
option(N2ENGINE_USE_TEXTSHAPING "Build Arabic and right-to-left text (HarfBuzz, SheenBidi)" ON)
# OFF leaves sound out: no OpenAL Soft is fetched or built (a no-op OpenAL stands in, external/web-stubs/openal_stub.c, on every
# platform; on the web it is N2ENGINE_WEB_AUDIO=stub), clip loads fail (the decoders stay for the editor server),
# and the audio system never starts. OFF for UI leaves out its layout, drawing and pointer hits: canvases draw nothing and are
# never hit. AudioSource, AudioListener and the UI components stay registered and keep their data (docs/project-modules.html).
# A project's build.modules list sets them ("audio", "ui").
option(N2ENGINE_USE_AUDIO "Build sound (OpenAL Soft, the audio decoders, AudioSource)" ON)
option(N2ENGINE_USE_UI "Build the UI's layout, drawing and pointer hits (Canvas, Image, UIText, Button)" ON)
message(STATUS "Engine modules: audio ${N2ENGINE_USE_AUDIO}, ui ${N2ENGINE_USE_UI}")
# OFF leaves Lua out: no Lua VM, no sol2 and none of the Lua bindings are built (docs/project-modules.html), so a game with no
# Lua scripts is smaller, and it starts from its project's startupScene (there is no assets/scene.lua to run). A saved scene
# that has LuaComponents still loads: they keep their data, do nothing and are warned about once. The editor host, which runs
# extensions and project scripts, and lua_project need Lua, so they are not built without it. A project's build.modules list
# sets it ("scripting").
option(N2ENGINE_USE_SCRIPTING "Build the Lua runtime and every Lua binding (LuaComponent runs scripts)" ON)
message(STATUS "Engine modules: scripting ${N2ENGINE_USE_SCRIPTING}")
# OFF leaves out the online part of the netcode: the server and client sessions, the lockstep and rollback runtimes, replication,
# prediction and the Network Lua table, and N2Server is not built. The network components (NetworkObject, NetworkTransform,
# LagCompensatedHitbox), the network settings with their validation, the RPC and fingerprint registries, the input layout and
# n2net itself (the replay system uses it) stay, so a scene and a replay load the same and a build with the module keeps its
# network fingerprint. A project's build.modules list sets it ("network").
option(N2ENGINE_USE_NETWORK "Build the network sessions (NetworkServer, NetworkClient, lockstep, rollback) and N2Server (which also needs the scripting module)" ON)
message(STATUS "Engine modules: network ${N2ENGINE_USE_NETWORK}")
# OFF leaves the profiler's recorder out (profiler/, docs/profiler.html): every scope is then an empty inline function and
# --profile fails with a message. ON for development; n2build turns it off in release packages unless the project's
# build.profiler asks for it.
option(N2ENGINE_USE_PROFILER "Build the profiler's recorder (--profile, Profiler in Lua)" ON)
message(STATUS "Engine modules: profiler ${N2ENGINE_USE_PROFILER}")
# OFF compiles the Vulkan renderer out: the build then needs no Vulkan headers or loader, and --renderer vulkan / the
# VULKAN render backend fail with a clear message. ON (the default) needs the Vulkan SDK (Windows) or libvulkan-dev (Linux).
option(N2ENGINE_RENDERER_VULKAN "Build the Vulkan renderer backend" ON)
# ON builds the WebGPU renderer backend (#155, stage G2) against a pinned prebuilt Dawn (cmake/DawnPrebuilt.cmake). OFF by
# default and CI-ONLY natively: it is the native test harness of the backend the web player uses, Linux x86_64 only, and it is
# not selectable at run time (not from the editor host, lua_project or a project's settings: design decision W8). It needs a
# Vulkan driver at run time (Mesa lavapipe in CI) but no Vulkan headers to build. It is always ON for the web build (stage G4),
# whose WebGPU comes from Emscripten's emdawnwebgpu port of the same Dawn release (cmake/EmdawnwebgpuPort.cmake).
option(N2ENGINE_RENDERER_WEBGPU "Build the WebGPU renderer backend on Dawn (CI test harness only, Linux x86_64)" OFF)

# ON builds every target with the strict floating-point profile: the same source then compiles to the same float
# operations (no fused multiply-add contraction, no fast-math), which the Deterministic network preset checks at startup
# through Math::IsStrictFp() / N2_STRICT_FP. It does not make results equal across compilers or architectures by itself
# (see docs/math.html, "Strict floating-point build").
# The default is ON, for every build: a game that uses networking needs it, Jolt declares CrossPlatform determinism only
# with it, and on x86_64 (no -march) and WebAssembly (no fused multiply-add) it changes no instruction of the engine; on
# arm64, where fused multiply-add is in the base instruction set, it can cost some speed in float-heavy code.
# -DN2ENGINE_STRICT_FP=OFF turns it off (a game that has no networking and wants the contraction).
set(_n2_strict_fp_default ON)
option(N2ENGINE_STRICT_FP "Build all targets with the strict floating-point profile (no FP contraction, no fast-math)" ${_n2_strict_fp_default})

if(N2ENGINE_STRICT_FP)
    # Reject flags that defeat the profile, whether they come from the command line, the environment or a toolchain file
    set(_n2_forbidden_fp_flags "-ffast-math" "-Ofast" "-march=native" "-mtune=native" "/fp:fast" "/fp:contract")
    set(_n2_flag_vars CMAKE_C_FLAGS CMAKE_CXX_FLAGS)
    foreach(_n2_config DEBUG RELEASE RELWITHDEBINFO MINSIZEREL)
        list(APPEND _n2_flag_vars CMAKE_C_FLAGS_${_n2_config} CMAKE_CXX_FLAGS_${_n2_config})
    endforeach()
    foreach(_n2_var IN LISTS _n2_flag_vars)
        foreach(_n2_flag IN LISTS _n2_forbidden_fp_flags)
            if("${${_n2_var}}" MATCHES "${_n2_flag}")
                message(FATAL_ERROR "N2ENGINE_STRICT_FP=ON forbids ${_n2_flag} (found in ${_n2_var}: ${${_n2_var}})")
            endif()
        endforeach()
    endforeach()

    if(MSVC)
        # cl and clang-cl: /fp:precise stated explicitly (it is also the default), never /fp:contract or /fp:fast
        add_compile_options(/fp:precise)
        if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
            # clang-cl still contracts under /fp:precise unless told not to
            add_compile_options(-ffp-contract=off)
        endif()
    else()
        # GCC defaults to -ffp-contract=fast and Clang to on: both may fuse a * b + c into one rounding as soon as a
        # target has an FMA instruction. Set on ALL targets (the headers' inline math is compiled into every one)
        add_compile_options(-ffp-contract=off)
    endif()
    # Every target, so any translation unit can ask (math/MathRegistrar.cpp answers Math::IsStrictFp())
    add_compile_definitions(N2_STRICT_FP)
    message(STATUS "Strict floating-point profile enabled (N2ENGINE_STRICT_FP)")
endif()

# == Web (Emscripten) platform ==
# Derived from the toolchain (`emcmake cmake ...`), never set by hand. Native configurations only get the variable
# set to OFF here; everything web-specific is behind it. See cmake/N2EngineWeb.cmake and docs/web-build.html.
if(EMSCRIPTEN OR CMAKE_SYSTEM_NAME STREQUAL "Emscripten")
    set(N2ENGINE_PLATFORM_WEB ON)
else()
    set(N2ENGINE_PLATFORM_WEB OFF)
endif()

if(N2ENGINE_PLATFORM_WEB)
    include(${CMAKE_SOURCE_DIR}/cmake/N2EngineWeb.cmake)
    # PhysX (stage 5) is built from source for WebAssembly below (cmake/PhysXWeb.cmake); -DN2ENGINE_USE_PHYSX=OFF gives
    # a web build with no physics backend
    message(STATUS "Web: Vulkan renderer off (no Vulkan in the browser)")
    set(N2ENGINE_RENDERER_VULKAN OFF)
    # The shell probes WebGPU before Start and selects software when unavailable.
    message(STATUS "Web: WebGPU renderer compiled in (emdawnwebgpu); automatic browser selection with software fallback")
    if(N2ENGINE_PROJECT_NO_WEBGPU)
        # The project's build.modules.webgpu is false: the player and the shell go without it (docs/project-modules.html)
        message(STATUS "Web: WebGPU renderer left out (build.modules.webgpu is false): the player draws with software only")
        set(N2ENGINE_RENDERER_WEBGPU OFF)
    else()
        set(N2ENGINE_RENDERER_WEBGPU ON)
    endif()
    message(STATUS "Web: no GLFW window or GL context (external/web-stubs stands in for GLFW; the player shows frames on a canvas and reads input from the page), audio is Emscripten's OpenAL on WebAudio (N2ENGINE_WEB_AUDIO, or a no-op stub); the editor host (sockets, TLS), test_project and lua_project are not built")
endif()

# == Android platform (build targets stage 8) ==
# From the NDK's toolchain (players/android's Gradle build), never set by hand. cmake/N2EngineAndroid.cmake and docs/android.html.
if(ANDROID)
    set(N2ENGINE_PLATFORM_ANDROID ON)
    include(${CMAKE_SOURCE_DIR}/cmake/N2EngineAndroid.cmake)
else()
    set(N2ENGINE_PLATFORM_ANDROID OFF)
endif()

# == Apple platforms (build targets stage 10) ==
# iOS from the toolchain (-DCMAKE_SYSTEM_NAME=iOS with the Xcode generator); macOS is a desktop platform. Both:
# cmake/N2EngineApple.cmake and docs/apple.html.
if(CMAKE_SYSTEM_NAME STREQUAL "iOS")
    set(N2ENGINE_PLATFORM_IOS ON)
else()
    set(N2ENGINE_PLATFORM_IOS OFF)
endif()
if(APPLE)
    include(${CMAKE_SOURCE_DIR}/cmake/N2EngineApple.cmake)
endif()

# A project's renderer keys never turn a backend on (docs/project-modules.html): say so when one asks for what this target lacks
if(N2ENGINE_PROJECT_WANTS_VULKAN AND NOT N2ENGINE_RENDERER_VULKAN)
    message(STATUS "Note: build.modules.vulkan is true, but this target builds no Vulkan renderer: a project's list can only leave a backend out")
endif()
if(N2ENGINE_PROJECT_WANTS_WEBGPU AND NOT N2ENGINE_RENDERER_WEBGPU)
    message(STATUS "Note: build.modules.webgpu is true, but this target builds no WebGPU renderer: a project's list can only leave a backend out")
endif()
message(STATUS "Renderers: Vulkan ${N2ENGINE_RENDERER_VULKAN}, WebGPU ${N2ENGINE_RENDERER_WEBGPU} (the software renderer is always built)")

# == PhysX setup ==
set(N2ENGINE_PHYSX_AVAILABLE OFF)

if(N2ENGINE_USE_PHYSX)
    if(N2ENGINE_PLATFORM_WEB)
        # Static CPU-only libraries compiled for WebAssembly from the pinned source (scripts/web-build-physx.sh)
        include(${CMAKE_SOURCE_DIR}/cmake/PhysXWeb.cmake)
    elseif(WIN32 AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        message(WARNING
                "PhysX is not supported with MinGW/GCC on Windows. "
                "Disabling PhysX. Use MSVC or clang-cl for PhysX support."
        )
        set(N2ENGINE_USE_PHYSX OFF)
    elseif(WIN32)
        set(PHYSX_ROOT "${CMAKE_SOURCE_DIR}/external/PhysX")
        set(PHYSX_BIN_DIR "${PHYSX_ROOT}/physx/bin")
        # Slim archive pinned by SHA256 in cmake/PhysXWindowsHashes.cmake; any failure below turns PhysX OFF
        include(${CMAKE_SOURCE_DIR}/cmake/PhysXWindowsHashes.cmake)
        set(PHYSX_WINDOWS_ARCHIVE_NAME "physx-windows-x86_64-${PHYSX_WINDOWS_VERSION}-slim.zip")
        set(PHYSX_ZIP "${CMAKE_BINARY_DIR}/${PHYSX_WINDOWS_ARCHIVE_NAME}")
        set(PHYSX_DOWNLOAD_URL "https://github.com/EpicNicks/N2Engine/releases/download/${PHYSX_WINDOWS_RELEASE_TAG}/${PHYSX_WINDOWS_ARCHIVE_NAME}")
        set(PHYSX_WINDOWS_DIR "${PHYSX_BIN_DIR}/win.x86_64.vc143.mt")
        # Written after a verified extraction (inside bin/, so a CI cache of bin/ carries it). A tree without a stamp
        # (the old bin.zip, same file names) is reused as is; a stamp naming another hash means the pin changed.
        set(PHYSX_WINDOWS_STAMP "${PHYSX_WINDOWS_DIR}/.archive-sha256")
        set(PHYSX_LIB_DIR ${PHYSX_ROOT}/physx/bin/win.x86_64.vc143.mt/$<LOWER_CASE:$<CONFIG>>)
        set(PHYSX_INCLUDE_DIR ${PHYSX_ROOT}/physx/include)
        set(PHYSX_LIBS
                PhysX_64
                PhysXCommon_64
                PhysXFoundation_64
                PhysXCooking_64
                PhysXExtensions_static_64
                PhysXPvdSDK_static_64
        )
        set(PHYSX_DLLS
                PhysX_64.dll
                PhysXCommon_64.dll
                PhysXFoundation_64.dll
                PhysXCooking_64.dll
        )

        set(PHYSX_WINDOWS_REUSE OFF)
        if(EXISTS "${PHYSX_WINDOWS_DIR}/debug/PhysX_64.dll")
            set(PHYSX_WINDOWS_REUSE ON)
            if(EXISTS "${PHYSX_WINDOWS_STAMP}")
                file(READ "${PHYSX_WINDOWS_STAMP}" PHYSX_WINDOWS_STAMP_TEXT)
                string(STRIP "${PHYSX_WINDOWS_STAMP_TEXT}" PHYSX_WINDOWS_STAMP_TEXT)
                if(NOT PHYSX_WINDOWS_STAMP_TEXT STREQUAL PHYSX_WINDOWS_SHA256)
                    set(PHYSX_WINDOWS_REUSE OFF)
                endif()
            endif()
        endif()

        if(PHYSX_WINDOWS_REUSE)
            set(N2ENGINE_PHYSX_AVAILABLE ON)
        else()
            message(STATUS "Downloading PhysX Windows binaries (${PHYSX_WINDOWS_ARCHIVE_NAME})...")
            # No EXPECTED_HASH: it makes a failed download or a mismatch a hard CMake error, and the plan is to fall
            # back to PhysX OFF. The hash is checked below, before anything is extracted.
            file(DOWNLOAD "${PHYSX_DOWNLOAD_URL}" "${PHYSX_ZIP}" SHOW_PROGRESS STATUS DOWNLOAD_STATUS TIMEOUT 1200)
            list(GET DOWNLOAD_STATUS 0 STATUS_CODE)
            list(GET DOWNLOAD_STATUS 1 STATUS_MESSAGE)
            set(PHYSX_WINDOWS_ARCHIVE_SHA256 "")
            if(STATUS_CODE EQUAL 0)
                file(SHA256 "${PHYSX_ZIP}" PHYSX_WINDOWS_ARCHIVE_SHA256)
            endif()
            if(NOT STATUS_CODE EQUAL 0)
                file(REMOVE "${PHYSX_ZIP}")
                message(WARNING "Failed to download PhysX Windows binaries: ${STATUS_MESSAGE}. Disabling PhysX.")
                set(N2ENGINE_USE_PHYSX OFF)
            elseif(NOT PHYSX_WINDOWS_ARCHIVE_SHA256 STREQUAL PHYSX_WINDOWS_SHA256)
                file(REMOVE "${PHYSX_ZIP}")
                message(WARNING "The PhysX Windows archive's SHA256 (${PHYSX_WINDOWS_ARCHIVE_SHA256}) does not match the pinned one (${PHYSX_WINDOWS_SHA256}). Disabling PhysX.")
                set(N2ENGINE_USE_PHYSX OFF)
            else()
                file(REMOVE_RECURSE "${PHYSX_WINDOWS_DIR}")
                file(ARCHIVE_EXTRACT INPUT "${PHYSX_ZIP}" DESTINATION "${PHYSX_ROOT}/physx")
                file(REMOVE "${PHYSX_ZIP}")
                if(EXISTS "${PHYSX_WINDOWS_DIR}/debug/PhysX_64.dll" AND EXISTS "${PHYSX_WINDOWS_DIR}/release/PhysX_64.dll")
                    file(WRITE "${PHYSX_WINDOWS_STAMP}" "${PHYSX_WINDOWS_SHA256}
")
                    set(N2ENGINE_PHYSX_AVAILABLE ON)
                else()
                    message(WARNING "The PhysX Windows archive has no debug/ and release/ PhysX_64.dll. Disabling PhysX.")
                    set(N2ENGINE_USE_PHYSX OFF)
                endif()
            endif()
        endif()

        if(N2ENGINE_PHYSX_AVAILABLE AND EXISTS "${PHYSX_ROOT}/physx/bin/win.x86_64.vc143.mt/debug/PhysXGpu_64.dll")
            list(APPEND PHYSX_LIBS PhysXGpu_64)
            list(APPEND PHYSX_DLLS PhysXGpu_64.dll)
            message(STATUS "PhysX GPU support enabled")
        endif()
    elseif(UNIX AND NOT APPLE)
        # Static, Release-only libraries (also used by Debug and RelWithDebInfo builds), built from the PhysX tag the
        # committed headers come from and pinned by SHA256 in cmake/PhysXLinuxHashes.cmake. Any failure below turns
        # PhysX OFF: an archive whose hash does not match is never used.
        include(${CMAKE_SOURCE_DIR}/cmake/PhysXLinuxHashes.cmake)
        if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64)$")
            set(PHYSX_LINUX_ARCH x86_64)
        elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64|ARM64)$")
            set(PHYSX_LINUX_ARCH aarch64)
        else()
            set(PHYSX_LINUX_ARCH "")
            message(WARNING "No PhysX Linux binaries for ${CMAKE_SYSTEM_PROCESSOR}. Disabling PhysX.")
            set(N2ENGINE_USE_PHYSX OFF)
        endif()

        if(PHYSX_LINUX_ARCH)
            set(PHYSX_ROOT "${CMAKE_SOURCE_DIR}/external/PhysX")
            set(PHYSX_INCLUDE_DIR ${PHYSX_ROOT}/physx/include)
            set(PHYSX_LIB_DIR ${PHYSX_ROOT}/physx/bin/linux.${PHYSX_LINUX_ARCH}/release)
            set(PHYSX_LINUX_SHA256 "${PHYSX_LINUX_SHA256_${PHYSX_LINUX_ARCH}}")
            set(PHYSX_LINUX_ARCHIVE_NAME "physx-linux-${PHYSX_LINUX_ARCH}-${PHYSX_LINUX_VERSION}.tar.gz")
            set(PHYSX_LINUX_ARCHIVE "${CMAKE_BINARY_DIR}/${PHYSX_LINUX_ARCHIVE_NAME}")
            set(PHYSX_LINUX_URL "https://github.com/EpicNicks/N2Engine/releases/download/${PHYSX_LINUX_RELEASE_TAG}/${PHYSX_LINUX_ARCHIVE_NAME}")
            # Written after a verified extraction (inside bin/, so a CI cache of bin/ carries it): the libraries are
            # reused only when it names the pinned hash
            set(PHYSX_LINUX_STAMP "${PHYSX_LIB_DIR}/.archive-sha256")

            set(PHYSX_LINUX_LIB_NAMES
                    PhysX_static_64
                    PhysXCommon_static_64
                    PhysXFoundation_static_64
                    PhysXCooking_static_64
                    PhysXExtensions_static_64
                    PhysXPvdSDK_static_64
                    PhysXCharacterKinematic_static_64
                    PhysXVehicle2_static_64
            )
            set(PHYSX_LINUX_LIB_FILES "")
            foreach(lib IN LISTS PHYSX_LINUX_LIB_NAMES)
                list(APPEND PHYSX_LINUX_LIB_FILES "${PHYSX_LIB_DIR}/lib${lib}.a")
            endforeach()

            set(PHYSX_LINUX_PRESENT ON)
            foreach(file IN LISTS PHYSX_LINUX_LIB_FILES)
                if(NOT EXISTS "${file}")
                    set(PHYSX_LINUX_PRESENT OFF)
                endif()
            endforeach()
            set(PHYSX_LINUX_STAMP_OK OFF)
            if(PHYSX_LINUX_PRESENT AND EXISTS "${PHYSX_LINUX_STAMP}")
                file(READ "${PHYSX_LINUX_STAMP}" PHYSX_LINUX_STAMP_TEXT)
                string(STRIP "${PHYSX_LINUX_STAMP_TEXT}" PHYSX_LINUX_STAMP_TEXT)
                if(PHYSX_LINUX_STAMP_TEXT STREQUAL PHYSX_LINUX_SHA256)
                    set(PHYSX_LINUX_STAMP_OK ON)
                endif()
            endif()

            if(PHYSX_LINUX_STAMP_OK)
                set(N2ENGINE_PHYSX_AVAILABLE ON)
            else()
                message(STATUS "Downloading PhysX Linux binaries (${PHYSX_LINUX_ARCHIVE_NAME})...")
                # No EXPECTED_HASH: it makes a failed download or a mismatch a hard CMake error, and the plan is to
                # fall back to PhysX OFF. The hash is checked below, before anything is extracted.
                file(DOWNLOAD "${PHYSX_LINUX_URL}" "${PHYSX_LINUX_ARCHIVE}"
                        SHOW_PROGRESS STATUS DOWNLOAD_STATUS TIMEOUT 600)
                list(GET DOWNLOAD_STATUS 0 STATUS_CODE)
                list(GET DOWNLOAD_STATUS 1 STATUS_MESSAGE)
                set(PHYSX_LINUX_ARCHIVE_SHA256 "")
                if(STATUS_CODE EQUAL 0)
                    file(SHA256 "${PHYSX_LINUX_ARCHIVE}" PHYSX_LINUX_ARCHIVE_SHA256)
                endif()
                if(NOT STATUS_CODE EQUAL 0)
                    file(REMOVE "${PHYSX_LINUX_ARCHIVE}")
                    message(WARNING "Failed to download PhysX Linux binaries: ${STATUS_MESSAGE}. Disabling PhysX.")
                    set(N2ENGINE_USE_PHYSX OFF)
                elseif(NOT PHYSX_LINUX_ARCHIVE_SHA256 STREQUAL PHYSX_LINUX_SHA256)
                    file(REMOVE "${PHYSX_LINUX_ARCHIVE}")
                    message(WARNING "The PhysX Linux archive's SHA256 (${PHYSX_LINUX_ARCHIVE_SHA256}) does not match the pinned one (${PHYSX_LINUX_SHA256}). Disabling PhysX.")
                    set(N2ENGINE_USE_PHYSX OFF)
                else()
                    file(REMOVE_RECURSE "${PHYSX_LIB_DIR}")
                    file(ARCHIVE_EXTRACT INPUT "${PHYSX_LINUX_ARCHIVE}" DESTINATION "${PHYSX_ROOT}/physx")
                    file(REMOVE "${PHYSX_LINUX_ARCHIVE}")
                    # Keep the archive's licence next to the libraries (bin/ is ignored), not as an untracked file in the tree
                    if(EXISTS "${PHYSX_ROOT}/physx/LICENSE.md")
                        file(RENAME "${PHYSX_ROOT}/physx/LICENSE.md" "${PHYSX_LIB_DIR}/LICENSE.md")
                    endif()
                    set(PHYSX_LINUX_PRESENT ON)
                    foreach(file IN LISTS PHYSX_LINUX_LIB_FILES)
                        if(NOT EXISTS "${file}")
                            set(PHYSX_LINUX_PRESENT OFF)
                            message(WARNING "The PhysX Linux archive has no ${file}. Disabling PhysX.")
                        endif()
                    endforeach()
                    if(PHYSX_LINUX_PRESENT)
                        file(WRITE "${PHYSX_LINUX_STAMP}" "${PHYSX_LINUX_SHA256}\n")
                        set(N2ENGINE_PHYSX_AVAILABLE ON)
                    else()
                        set(N2ENGINE_USE_PHYSX OFF)
                    endif()
                endif()
            endif()

            if(N2ENGINE_PHYSX_AVAILABLE)
                # The libraries reference each other in cycles, so they go in one link group (full paths: the order
                # inside the group does not matter, the group and the system libraries after it do)
                set(PHYSX_LIBS -Wl,--start-group ${PHYSX_LINUX_LIB_FILES} -Wl,--end-group pthread dl rt)
                set(PHYSX_DLLS "")
            endif()
        endif()
    endif()
endif()

if(N2ENGINE_PHYSX_AVAILABLE)
    message(STATUS "PhysX enabled")
else()
    message(STATUS "PhysX disabled - no physics backend active")
endif()

# == Jolt Physics (vendored; linked into the engine by engine/CMakeLists.txt) ==
if(N2ENGINE_USE_JOLT)
    add_subdirectory(cmake/jolt)
endif()

# == Box2D (vendored) ==
if(N2ENGINE_USE_BOX2D)
    add_subdirectory(cmake/box2d)
endif()

# == Recast and Detour (vendored) ==
if(N2ENGINE_USE_NAVIGATION)
    add_subdirectory(cmake/recast)
endif()

# == HarfBuzz and SheenBidi (vendored) ==
if(N2ENGINE_USE_TEXTSHAPING)
    add_subdirectory(cmake/textshaping)
endif()

# == Gamepads through SDL (issue #606) ==
# ON (desktop only): gamepads are read and rumbled through a pinned SDL built for that alone (cmake/SdlGamepads.cmake), which knows
# PlayStation, Switch and Xbox controllers' own protocols; about 1.8 MB per binary [M]. OFF: GLFW reads them, only XInput rumbles.
option(N2ENGINE_SDL_GAMEPADS "Read and rumble gamepads through SDL (desktop; fetched, pinned)" ON)
# macOS: SDL enables Objective-C, in its own folder. From then on CMake takes the .m files of GLFW, a folder beside it, for
# Objective-C too, and has no rule for them there ("CMAKE_OBJC_COMPILE_OBJECT"). So it is enabled here, above both
if(APPLE AND NOT IOS AND N2ENGINE_SDL_GAMEPADS)
    enable_language(OBJC)
endif()

# == Runtime shader compiler (user shaders, stage 7) ==
# ON links a pinned glslang (cmake/Glslang.cmake) into the engine, so a .n2shader with no usable cooked payload can be compiled for Vulkan
# on this machine (UserShaderCompiler; RenderSettings::SetRuntimeShaderCompile, the project setting rendering.runtimeShaderCompile).
# OFF by default: a player ships cooked payloads and needs none of it. Turn it on for the editor host, and for a player that opts in
# (mods, user-generated content); it adds about 4-5 MB per binary [M] and the hostile-input surface of the compiler (proposal section
# 8). Native desktop builds only: the web, Android and iOS players ship cooked payloads.
option(N2ENGINE_RUNTIME_SHADER_COMPILER "Link glslang into the engine so user shaders can be compiled on the device (desktop; off in players by default)" OFF)

# == Mbed TLS (vendored; native builds only) ==
# n2_mbedcrypto (crypto only) for every native build: the netcode's handshake and packet sealing, and the token hashes
# (n2security). With N2ENGINE_EDITOR_TLS also n2_mbedtls_tls (X.509 and TLS) for the editor host's --tls. The web build
# skips both: it has no UDP transport, and a browser transport gets its security from the browser.
option(N2ENGINE_EDITOR_TLS "Build TLS support (--tls) for the editor host (Mbed TLS, vendored in external/mbedtls)" OFF)
if(NOT N2ENGINE_PLATFORM_WEB)
    add_subdirectory(cmake/mbedtls)
endif()

# == Remote Play codecs (frontend #105; orchestrator/proposals/remote-play-105.md) ==
# The play host's video (VP9, H.264, AV1) and Opus encoders, for an editor on another machine. OFF by default: the codecs
# are fetched (pinned) and built only with it, for Linux hosts (cmake/remote-play/CMakeLists.txt).
option(N2ENGINE_REMOTE_PLAY "Build the remote play encoders (libvpx, OpenH264, SVT-AV1, Opus; fetched, pinned; Linux)" OFF)
if(N2ENGINE_REMOTE_PLAY AND NOT N2ENGINE_PLATFORM_WEB)
    add_subdirectory(cmake/remote-play)
endif()

file(GLOB LUA_SOURCES
        ${CMAKE_SOURCE_DIR}/external/lua/*.c
)
# Remove lua.c and luac.c standalone interpreter/compiler
list(FILTER LUA_SOURCES EXCLUDE REGEX ".*lua\\.c$")
list(FILTER LUA_SOURCES EXCLUDE REGEX ".*luac\\.c$")

if(N2ENGINE_USE_SCRIPTING)
add_library(lua STATIC ${LUA_SOURCES})
if(N2ENGINE_PLATFORM_IOS)
    # iOS has no system(): Lua's own switch makes os.execute report that no shell is there
    target_compile_definitions(lua PRIVATE LUA_USE_IOS)
endif()
target_include_directories(lua PUBLIC ${CMAKE_SOURCE_DIR}/external/lua)

if(WIN32)
    set_target_properties(lua PROPERTIES
            MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>"
    )
endif()
endif()

# The pack readers' decoders (zip: miniz inflate; 7z: the LZMA SDK), linked privately by the engine (docs/packs.html)
add_subdirectory(cmake/packs)

# == Production targets ==
add_subdirectory(math)
add_subdirectory(text)
add_subdirectory(assetimport)
if(N2ENGINE_PLATFORM_WEB)
    # Headers-only GLFW and OpenAL plus a no-op stand-in for GLFW (and, with N2ENGINE_WEB_AUDIO=stub, for OpenAL; by
    # default OpenAL::OpenAL is Emscripten's own OpenAL on WebAudio): the renderer and the engine link them
    add_subdirectory(external/web-stubs)
endif()
add_subdirectory(profiler)
add_subdirectory(renderer)
add_subdirectory(engine)
if(N2ENGINE_PLATFORM_WEB)
    # The web player and its package folder (stage 2): web/CMakeLists.txt
    add_subdirectory(web)
endif()
if(N2ENGINE_PLATFORM_ANDROID)
    # The Android player's native library, libn2game.so (players/android/native): built when Gradle configures this
    # repository for an APK
    add_subdirectory(players/android/native)
endif()
if(N2ENGINE_PLATFORM_IOS)
    # The iOS player, an app bundle (players/ios)
    add_subdirectory(players/ios)
endif()
if(NOT N2ENGINE_PLATFORM_WEB AND NOT N2ENGINE_PLATFORM_ANDROID AND NOT N2ENGINE_PLATFORM_IOS)
add_subdirectory(test_project)
if(N2ENGINE_USE_SCRIPTING)
add_subdirectory(lua_project)
endif()
# The desktop player that tools/n2build packages for the windows and linux targets (docs/build-targets.html)
add_subdirectory(players/desktop)
if(N2ENGINE_USE_SCRIPTING)
# The editor host runs project scripts and editor extensions in Lua: a tree without the scripting module has none
add_subdirectory(editor-server)
# The dedicated game server (netcode stage A6): UDP sockets and the crypto library, so not part of the web build. It takes its
# options and scene loading from the editor host's library, so it needs the scripting module too
if(N2ENGINE_USE_NETWORK)
add_subdirectory(n2server)
endif()
else()
message(STATUS "Scripting: not in this build (N2ENGINE_USE_SCRIPTING is OFF), so the editor host, the dedicated server and lua_project are not built")
endif()
endif()

if(TARGET test_project AND N2ENGINE_PHYSX_AVAILABLE)
    target_include_directories(test_project PRIVATE ${PHYSX_INCLUDE_DIR})
    target_link_directories(test_project PRIVATE ${PHYSX_LIB_DIR})
    target_link_libraries(test_project PRIVATE ${PHYSX_LIBS})
    # N2ENGINE_PHYSX_ENABLED comes from the engine target (PUBLIC)
endif()

if(NOT N2ENGINE_PLATFORM_WEB)
add_library(dummy_target INTERFACE)
target_include_directories(dummy_target INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/dummy_include)

# == Audio ==
# Without the audio module (N2ENGINE_USE_AUDIO=OFF) nothing of OpenAL Soft is fetched or built: a no-op OpenAL with OpenAL
# Soft's own headers stands in under the same target names (cmake/openal-stub), so the engine and the players link as before
if(NOT N2ENGINE_USE_AUDIO)
add_subdirectory(cmake/openal-stub)
else()
set(ALSOFT_UTILS OFF CACHE BOOL "" FORCE)
set(ALSOFT_EXAMPLES OFF CACHE BOOL "" FORCE)
set(ALSOFT_INSTALL OFF CACHE BOOL "" FORCE)
set(ALSOFT_INSTALL_CONFIG OFF CACHE BOOL "" FORCE)
set(ALSOFT_INSTALL_HRTF_DATA OFF CACHE BOOL "" FORCE)
set(ALSOFT_INSTALL_AMBDEC_PRESETS OFF CACHE BOOL "" FORCE)

FetchContent_Declare(
        OpenAL
        GIT_REPOSITORY https://github.com/kcat/openal-soft.git
        GIT_TAG 1.24.0
)
FetchContent_MakeAvailable(OpenAL)
if(N2ENGINE_PLATFORM_IOS)
    n2_ios_embed_openal() # players/ios/CMakeLists.txt
endif()
endif()
endif()

# == A private target's own code (build targets stage 11; docs/private-targets.html) ==
# A target folder outside this repository can bring its own player, platform backend and renderer: n2build passes its
# CMake folder (the descriptor's cmake.sourceDir) here, and it is built with the engine's targets in scope (engine,
# renderer, MathCore::math). Nothing in this repository names a private target.
set(N2ENGINE_EXTRA_TARGET_DIR "" CACHE PATH "A private target's CMake folder (n2build sets it from the target descriptor)")
if(N2ENGINE_EXTRA_TARGET_DIR)
    if(NOT EXISTS "${N2ENGINE_EXTRA_TARGET_DIR}/CMakeLists.txt")
        message(FATAL_ERROR "N2ENGINE_EXTRA_TARGET_DIR: ${N2ENGINE_EXTRA_TARGET_DIR} has no CMakeLists.txt")
    endif()
    message(STATUS "Private target code: ${N2ENGINE_EXTRA_TARGET_DIR}")
    add_subdirectory("${N2ENGINE_EXTRA_TARGET_DIR}" "${CMAKE_BINARY_DIR}/private-target")
endif()

# == Tests ==
if(N2ENGINE_BUILD_TESTS)
    include(FetchContent)
    FetchContent_Declare(
            googletest
            URL https://github.com/google/googletest/archive/refs/tags/v1.17.0.zip
    )
    set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
    if(N2ENGINE_PLATFORM_WEB)
        # No pthreads in the single-threaded web baseline: googletest then uses no thread-safety code
        set(gtest_disable_pthreads ON CACHE BOOL "" FORCE)
    endif()
    FetchContent_MakeAvailable(googletest)

    enable_testing()
    add_subdirectory(tests)
endif()
