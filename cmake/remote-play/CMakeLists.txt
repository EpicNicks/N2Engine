# Remote Play's codecs (frontend issue #105; orchestrator/proposals/remote-play-105.md), with N2ENGINE_REMOTE_PLAY only:
# the play host encodes the frames it draws as video and its sound as Opus. Three video codecs, the user's choice per
# session: VP9 (libvpx; the default), H.264 (OpenH264) and AV1 (SVT-AV1). None is committed to this repository: each is
# fetched from its project's release tarball, pinned by URL and SHA-256 (cmake/N2Download.cmake: retries, and the
# N2_DOWNLOAD_CACHE folder), and built with its own build system as an external project into one prefix under the build
# tree. Static libraries, position-independent (the host is a PIE), linked only into what links n2_remote_play.
#
# Linux only for now: libvpx (configure and make) and OpenH264 (make) have no CMake build, and their SIMD code needs
# nasm. Licences: libvpx BSD-3-Clause (+ WebM patent grant), OpenH264 BSD-2-Clause (its patent licence covers only
# Cisco's prebuilt binaries: THIRD_PARTY_NOTICES.md says so), SVT-AV1 BSD-3-Clause-Clear (+ AOM patent licence), Opus
# BSD-3-Clause.
include(ExternalProject)
include(${CMAKE_SOURCE_DIR}/cmake/N2Download.cmake)

if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    message(FATAL_ERROR "N2ENGINE_REMOTE_PLAY is for Linux hosts for now: libvpx and OpenH264 are built with their own "
                        "make-based builds, which this file runs only on Linux")
endif()
find_program(N2_REMOTE_PLAY_NASM nasm)
if(NOT N2_REMOTE_PLAY_NASM)
    message(FATAL_ERROR "N2ENGINE_REMOTE_PLAY needs nasm, the assembler of the codecs' SIMD code (apt install nasm)")
endif()
find_program(N2_REMOTE_PLAY_MAKE NAMES gmake make REQUIRED)
cmake_host_system_information(RESULT _n2_rp_jobs QUERY NUMBER_OF_LOGICAL_CORES)

set(N2_REMOTE_PLAY_ROOT "${CMAKE_BINARY_DIR}/remote-play")
set(N2_REMOTE_PLAY_PREFIX "${N2_REMOTE_PLAY_ROOT}/install")
# The imported targets name these directories: they must exist when CMake configures, before anything is built
file(MAKE_DIRECTORY "${N2_REMOTE_PLAY_PREFIX}/include" "${N2_REMOTE_PLAY_PREFIX}/lib")

# Downloads a pinned tarball (once; again only when its hash no longer matches) and sets <out> to its path
function(n2_remote_play_tarball name url sha256 out)
    set(_file "${N2_REMOTE_PLAY_ROOT}/downloads/${name}.tar.gz")
    set(_have "")
    if(EXISTS "${_file}")
        file(SHA256 "${_file}" _have)
    endif()
    if(NOT _have STREQUAL "${sha256}")
        n2_download(URL "${url}" DEST "${_file}" SHA256 "${sha256}" RESULT _reason)
        if(_reason)
            message(FATAL_ERROR "Remote Play: couldn't download ${name} (${url}): ${_reason}")
        endif()
    endif()
    set(${out} "${_file}" PARENT_SCOPE)
endfunction()

# The compilers and launcher (ccache) of this build, for the CMake-built codecs
set(_n2_rp_cmake_args
    -DCMAKE_BUILD_TYPE=Release
    -DCMAKE_C_COMPILER=${CMAKE_C_COMPILER}
    -DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER}
    -DCMAKE_C_COMPILER_LAUNCHER=${CMAKE_C_COMPILER_LAUNCHER}
    -DCMAKE_CXX_COMPILER_LAUNCHER=${CMAKE_CXX_COMPILER_LAUNCHER}
    -DCMAKE_POSITION_INDEPENDENT_CODE=ON
    -DBUILD_SHARED_LIBS=OFF
    -DCMAKE_INSTALL_PREFIX=${N2_REMOTE_PLAY_PREFIX}
    -DCMAKE_INSTALL_LIBDIR=lib
    -DCMAKE_INSTALL_INCLUDEDIR=include
)

# ---- Opus 1.5.2 (the official release tarball) ----
n2_remote_play_tarball(opus "https://downloads.xiph.org/releases/opus/opus-1.5.2.tar.gz"
    65c1d2f78b9f2fb20082c38cbe47c951ad5839345876e46941612ee87f9a7ce1 _n2_opus_tar)
ExternalProject_Add(n2_opus_build
    URL "${_n2_opus_tar}"
    URL_HASH SHA256=65c1d2f78b9f2fb20082c38cbe47c951ad5839345876e46941612ee87f9a7ce1
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    PREFIX "${N2_REMOTE_PLAY_ROOT}/opus"
    CMAKE_ARGS ${_n2_rp_cmake_args}
        -DOPUS_BUILD_TESTING=OFF -DOPUS_BUILD_PROGRAMS=OFF
        -DOPUS_INSTALL_PKG_CONFIG_MODULE=OFF -DOPUS_INSTALL_CMAKE_CONFIG_MODULE=OFF
    BUILD_BYPRODUCTS "${N2_REMOTE_PLAY_PREFIX}/lib/libopus.a"
)

# ---- SVT-AV1 4.3.1 (GitHub's archive of the tag; the project lives on GitLab, whose archives are not byte-stable) ----
n2_remote_play_tarball(svt-av1 "https://github.com/AOMediaCodec/SVT-AV1/archive/refs/tags/v4.3.1.tar.gz"
    ad94f481cb74821af183f37f4533fc52324b76ffbd98ec7723e282bab0cf9fc4 _n2_svt_tar)
ExternalProject_Add(n2_svtav1_build
    URL "${_n2_svt_tar}"
    URL_HASH SHA256=ad94f481cb74821af183f37f4533fc52324b76ffbd98ec7723e282bab0cf9fc4
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    PREFIX "${N2_REMOTE_PLAY_ROOT}/svt-av1"
    CMAKE_ARGS ${_n2_rp_cmake_args}
        -DBUILD_APPS=OFF -DBUILD_TESTING=OFF
        -DCMAKE_ASM_NASM_COMPILER=${N2_REMOTE_PLAY_NASM}
    BUILD_BYPRODUCTS "${N2_REMOTE_PLAY_PREFIX}/lib/libSvtAv1Enc.a"
)

# ---- libvpx 1.17.0 (VP9 only: encoder for the stream, decoder for the tests) ----
n2_remote_play_tarball(libvpx "https://github.com/webmproject/libvpx/archive/refs/tags/v1.17.0.tar.gz"
    1020f184046187baa2985dbde38e0691f49c44088bca7a1842b0236c6081dc0a _n2_vpx_tar)
# Its configure would find the target by running `gcc`, and link with it: a Clang-only machine (deploy/Dockerfile) has
# none, so both are named. nasm assembles the x86 code; on arm64 the compiler does.
if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64)$")
    set(_n2_vpx_target --target=arm64-linux-gcc)
else()
    set(_n2_vpx_target --target=x86_64-linux-gcc --as=nasm)
endif()
ExternalProject_Add(n2_libvpx_build
    URL "${_n2_vpx_tar}"
    URL_HASH SHA256=1020f184046187baa2985dbde38e0691f49c44088bca7a1842b0236c6081dc0a
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    PREFIX "${N2_REMOTE_PLAY_ROOT}/libvpx"
    CONFIGURE_COMMAND ${CMAKE_COMMAND} -E env CC=${CMAKE_C_COMPILER} CXX=${CMAKE_CXX_COMPILER} LD=${CMAKE_C_COMPILER}
        <SOURCE_DIR>/configure ${_n2_vpx_target} --prefix=${N2_REMOTE_PLAY_PREFIX} --libdir=${N2_REMOTE_PLAY_PREFIX}/lib
        --enable-static --disable-shared --enable-pic
        --disable-vp8 --enable-vp9 --enable-realtime-only
        --disable-examples --disable-tools --disable-docs --disable-unit-tests --disable-webm-io --disable-libyuv
    BUILD_COMMAND ${N2_REMOTE_PLAY_MAKE} -j${_n2_rp_jobs}
    INSTALL_COMMAND ${N2_REMOTE_PLAY_MAKE} install
    BUILD_BYPRODUCTS "${N2_REMOTE_PLAY_PREFIX}/lib/libvpx.a"
)

# ---- OpenH264 2.7.0 (its Makefile builds in the source folder; the static library and its API headers only) ----
n2_remote_play_tarball(openh264 "https://github.com/cisco/openh264/archive/refs/tags/v2.7.0.tar.gz"
    5178775c8b440073e70920e97d195efff721c0e56d0a78cc82c919e95d54924d _n2_h264_tar)
set(_n2_h264_make ${N2_REMOTE_PLAY_MAKE} OS=linux BUILDTYPE=Release CC=${CMAKE_C_COMPILER} CXX=${CMAKE_CXX_COMPILER}
    PREFIX=${N2_REMOTE_PLAY_PREFIX})
ExternalProject_Add(n2_openh264_build
    URL "${_n2_h264_tar}"
    URL_HASH SHA256=5178775c8b440073e70920e97d195efff721c0e56d0a78cc82c919e95d54924d
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    PREFIX "${N2_REMOTE_PLAY_ROOT}/openh264"
    BUILD_IN_SOURCE 1
    CONFIGURE_COMMAND ""
    BUILD_COMMAND ${_n2_h264_make} -j${_n2_rp_jobs} libopenh264.a
    INSTALL_COMMAND ${_n2_h264_make} install-static-lib
    BUILD_BYPRODUCTS "${N2_REMOTE_PLAY_PREFIX}/lib/libopenh264.a"
)

find_package(Threads REQUIRED)

# One imported library per codec, built before anything links it
function(n2_remote_play_import target file build)
    add_library(${target} STATIC IMPORTED GLOBAL)
    set_target_properties(${target} PROPERTIES
        IMPORTED_LOCATION "${N2_REMOTE_PLAY_PREFIX}/lib/${file}"
        INTERFACE_INCLUDE_DIRECTORIES "${N2_REMOTE_PLAY_PREFIX}/include")
    add_dependencies(${target} ${build})
endfunction()
n2_remote_play_import(n2_rp_opus libopus.a n2_opus_build)
n2_remote_play_import(n2_rp_svtav1 libSvtAv1Enc.a n2_svtav1_build)
n2_remote_play_import(n2_rp_vpx libvpx.a n2_libvpx_build)
n2_remote_play_import(n2_rp_openh264 libopenh264.a n2_openh264_build)
# OpenH264 is C++ (the host links libstdc++ anyway); all of them use threads and libm
set_property(TARGET n2_rp_svtav1 n2_rp_vpx n2_rp_openh264 n2_rp_opus
             PROPERTY INTERFACE_LINK_LIBRARIES Threads::Threads m ${CMAKE_DL_LIBS})

# The engine's side: the encoders behind one interface (editor-server/remote-play)
add_library(n2_remote_play STATIC
    ${CMAKE_SOURCE_DIR}/editor-server/remote-play/RemotePlayCodecs.cpp
)
target_include_directories(n2_remote_play PUBLIC ${CMAKE_SOURCE_DIR}/editor-server/remote-play)
target_compile_features(n2_remote_play PUBLIC cxx_std_23)
target_link_libraries(n2_remote_play PRIVATE n2_rp_vpx n2_rp_openh264 n2_rp_svtav1 n2_rp_opus)
target_compile_definitions(n2_remote_play PUBLIC N2ENGINE_REMOTE_PLAY=1)
message(STATUS "Remote Play: VP9 (libvpx 1.17.0), H.264 (OpenH264 2.7.0), AV1 (SVT-AV1 4.3.1), Opus 1.5.2, fetched and pinned")
