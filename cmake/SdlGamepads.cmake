# SDL for gamepads on the desktop (issue #606; docs/input.html#sdl-gamepads).
#
# Included by engine/CMakeLists.txt when N2ENGINE_SDL_GAMEPADS is ON. A PINNED release source archive, SHA-256 checked
# (cmake/N2Download.cmake), built as part of this tree as the static target SDL3::SDL3-static. Only SDL's joystick and gamepad
# code is wanted: video, audio, rendering and the rest are off, GLFW stays the window. zlib licence (THIRD_PARTY_NOTICES.md).
include(${CMAKE_CURRENT_LIST_DIR}/N2Download.cmake)

set(N2_SDL_VERSION "3.4.22")
set(N2_SDL_SHA256 "60311d7eb782ba4db8dcf29c01c25e04071973a464a31dd96016dcdbe3ec9427")
set(N2_SDL_URL "https://github.com/libsdl-org/SDL/releases/download/release-${N2_SDL_VERSION}/SDL3-${N2_SDL_VERSION}.tar.gz")
set(N2_SDL_DIR "${CMAKE_BINARY_DIR}/sdl-src")
set(N2_SDL_STAMP "${N2_SDL_DIR}/.archive-sha256")
set(N2_SDL_ROOT "${N2_SDL_DIR}/SDL3-${N2_SDL_VERSION}")

set(N2_SDL_STAMP_OK OFF)
if(EXISTS "${N2_SDL_ROOT}/CMakeLists.txt" AND EXISTS "${N2_SDL_STAMP}")
    file(READ "${N2_SDL_STAMP}" N2_SDL_STAMP_TEXT)
    string(STRIP "${N2_SDL_STAMP_TEXT}" N2_SDL_STAMP_TEXT)
    if(N2_SDL_STAMP_TEXT STREQUAL "${N2_SDL_SHA256}")
        set(N2_SDL_STAMP_OK ON)
    endif()
endif()

if(NOT N2_SDL_STAMP_OK)
    message(STATUS "Downloading SDL ${N2_SDL_VERSION} (SHA-256 checked)...")
    file(REMOVE_RECURSE "${N2_SDL_DIR}")
    set(N2_SDL_ARCHIVE "${CMAKE_BINARY_DIR}/SDL3-${N2_SDL_VERSION}.tar.gz")
    n2_download(URL "${N2_SDL_URL}" DEST "${N2_SDL_ARCHIVE}" SHA256 "${N2_SDL_SHA256}" RESULT N2_SDL_DOWNLOAD_MESSAGE)
    if(N2_SDL_DOWNLOAD_MESSAGE)
        message(FATAL_ERROR "Could not fetch SDL ${N2_SDL_VERSION} from ${N2_SDL_URL}, or its SHA-256 is not the pinned "
                            "${N2_SDL_SHA256}: ${N2_SDL_DOWNLOAD_MESSAGE}. -DN2ENGINE_SDL_GAMEPADS=OFF builds without it")
    endif()
    file(MAKE_DIRECTORY "${N2_SDL_DIR}")
    execute_process(
        COMMAND "${CMAKE_COMMAND}" -E tar xzf "${N2_SDL_ARCHIVE}"
        WORKING_DIRECTORY "${N2_SDL_DIR}"
        RESULT_VARIABLE N2_SDL_EXTRACT_RESULT
        ERROR_VARIABLE N2_SDL_EXTRACT_ERROR)
    file(REMOVE "${N2_SDL_ARCHIVE}")
    if(NOT N2_SDL_EXTRACT_RESULT EQUAL 0 OR NOT EXISTS "${N2_SDL_ROOT}/CMakeLists.txt")
        file(REMOVE_RECURSE "${N2_SDL_DIR}")
        message(FATAL_ERROR "Could not extract SDL from its archive: ${N2_SDL_EXTRACT_ERROR}")
    endif()
    file(WRITE "${N2_SDL_STAMP}" "${N2_SDL_SHA256}\n")
endif()

# SDL's own options, set before its CMake runs. The console build: on Linux without it SDL stops when it finds no window system
foreach(_n2_sdl_off SHARED TEST_LIBRARY TESTS EXAMPLES INSTALL AUDIO VIDEO GPU RENDER CAMERA SENSOR HAPTIC POWER DIALOG TRAY NOTIFICATION)
    set(SDL_${_n2_sdl_off} OFF CACHE BOOL "" FORCE)
endforeach()
set(SDL_STATIC ON CACHE BOOL "" FORCE)
set(SDL_UNIX_CONSOLE_BUILD ON CACHE BOOL "" FORCE)

add_subdirectory("${N2_SDL_ROOT}" "${CMAKE_BINARY_DIR}/sdl-build" EXCLUDE_FROM_ALL SYSTEM)
