# Recast and Detour, vendored at external/recastnavigation (see VENDORED.md there), as the static library target
# recastnavigation. Added by the root CMakeLists.txt when N2ENGINE_USE_NAVIGATION is ON. Only engine/src/navigation/NavMesh.cpp
# and NavMeshBake.cpp name them.
#
# Our own target instead of upstream's CMake files, which add samples, tests and install rules.

set(N2_RECAST_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../external/recastnavigation")
if(NOT EXISTS "${N2_RECAST_ROOT}/Detour/Include/DetourNavMesh.h")
    message(FATAL_ERROR "N2ENGINE_USE_NAVIGATION=ON needs external/recastnavigation (vendored): Detour/Include/DetourNavMesh.h is missing")
endif()

# The vendored tree is checked against SHA256SUMS (scripts/check-recast-vendor.sh), so a glob cannot pick up anything else
file(GLOB N2_RECAST_SOURCES CONFIGURE_DEPENDS "${N2_RECAST_ROOT}/Recast/Source/*.cpp" "${N2_RECAST_ROOT}/Detour/Source/*.cpp")

add_library(recastnavigation STATIC ${N2_RECAST_SOURCES})
set_target_properties(recastnavigation PROPERTIES SYSTEM ON)
target_include_directories(recastnavigation PUBLIC "${N2_RECAST_ROOT}/Recast/Include" "${N2_RECAST_ROOT}/Detour/Include")

# 64-bit polygon references: a mesh then has room for as many tiles as fit in memory. Everyone who includes the headers must
# agree on it.
target_compile_definitions(recastnavigation PUBLIC DT_POLYREF64=1)

# A path is part of the simulation (rollback, lockstep): the same on every machine only without fused multiply-add, whatever
# N2ENGINE_STRICT_FP says. PUBLIC: Detour's headers hold inline math, compiled into every user.
if(MSVC)
    target_compile_options(recastnavigation PUBLIC /fp:precise)
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        target_compile_options(recastnavigation PUBLIC /clang:-ffp-contract=off)
    endif()
    target_compile_options(recastnavigation PRIVATE /w)
else()
    target_compile_options(recastnavigation PUBLIC -ffp-contract=off)
    target_compile_options(recastnavigation PRIVATE -w)
endif()

message(STATUS "Recast and Detour (vendored, external/recastnavigation): static library, 64-bit polygon references")
