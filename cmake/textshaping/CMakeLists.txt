# HarfBuzz and SheenBidi, vendored at external/harfbuzz and external/SheenBidi (see VENDORED.md in each), as two static libraries
# for the text library: joining Arabic letters, and the order of right-to-left text (docs/text.html#arabic). Added by the root
# CMakeLists.txt when N2ENGINE_USE_TEXTSHAPING is ON. Our own targets instead of upstream's, which build and install far more.
set(N2_HARFBUZZ_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../external/harfbuzz")
set(N2_SHEENBIDI_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../external/SheenBidi")

# Each library is one file that includes the rest. What HarfBuzz leaves out is in n2-harfbuzz-config.h.
add_library(n2_harfbuzz STATIC "${N2_HARFBUZZ_ROOT}/src/harfbuzz.cc")
target_include_directories(n2_harfbuzz SYSTEM PUBLIC "${N2_HARFBUZZ_ROOT}/src")
target_include_directories(n2_harfbuzz PRIVATE "${CMAKE_CURRENT_LIST_DIR}")
target_compile_definitions(n2_harfbuzz PRIVATE HB_LEAN HB_CONFIG_OVERRIDE_H="n2-harfbuzz-config.h")
set_target_properties(n2_harfbuzz PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)

add_library(n2_sheenbidi STATIC "${N2_SHEENBIDI_ROOT}/Source/SheenBidi.c")
target_include_directories(n2_sheenbidi SYSTEM PUBLIC "${N2_SHEENBIDI_ROOT}/Headers")
target_include_directories(n2_sheenbidi PRIVATE "${N2_SHEENBIDI_ROOT}/Source")
target_compile_definitions(n2_sheenbidi PRIVATE SB_CONFIG_UNITY)
set_target_properties(n2_sheenbidi PROPERTIES C_STANDARD 11)

foreach(_n2_library n2_harfbuzz n2_sheenbidi)
    set_target_properties(${_n2_library} PROPERTIES POSITION_INDEPENDENT_CODE ON UNITY_BUILD OFF)
    # Third-party code: its warnings are not ours to fix
    if(MSVC)
        set_target_properties(${_n2_library} PROPERTIES MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
        target_compile_options(${_n2_library} PRIVATE /w)
    else()
        target_compile_options(${_n2_library} PRIVATE -w)
    endif()
endforeach()
target_compile_options(n2_harfbuzz PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
# A web game is downloaded: for size in every profile but dev. Shaping a paragraph is not what a frame waits for.
if(EMSCRIPTEN)
    target_compile_options(n2_harfbuzz PRIVATE $<$<NOT:$<CONFIG:Debug>>:-Oz>)
endif()
message(STATUS "Text shaping: HarfBuzz and SheenBidi (vendored), static libraries")
