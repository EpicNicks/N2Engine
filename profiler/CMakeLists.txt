# The profiler's recorder (docs/profiler.html): named scopes and counters, written by each thread into a buffer of its own.
# A library of its own because the renderer, which knows nothing of the engine, records its passes with it too. Depends on
# nothing but the C++ library.
#
# N2ENGINE_USE_PROFILER=OFF leaves the recorder out: every scope and counter is then an empty inline function.
if(N2ENGINE_USE_PROFILER)
    add_library(profiler STATIC src/Profiler.cpp)
    set(_n2_profiler_scope PUBLIC)
else()
    add_library(profiler INTERFACE)
    set(_n2_profiler_scope INTERFACE)
endif()
add_library(N2Engine::profiler ALIAS profiler)

target_include_directories(profiler ${_n2_profiler_scope} $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
# 1 or 0 for everything that records (profiler/Profiler.hpp)
target_compile_definitions(profiler ${_n2_profiler_scope} N2ENGINE_PROFILER_ENABLED=$<BOOL:${N2ENGINE_USE_PROFILER}>)
target_compile_features(profiler ${_n2_profiler_scope} cxx_std_23)
if(N2ENGINE_USE_PROFILER)
    set_target_properties(profiler PROPERTIES CXX_STANDARD 23 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
endif()
