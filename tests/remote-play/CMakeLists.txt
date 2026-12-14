# The remote play encoders (N2ENGINE_REMOTE_PLAY; cmake/remote-play): the codecs alone, without the engine. The VP9 and
# H.264 streams are decoded back with libvpx's and OpenH264's own decoders; SVT-AV1 has no decoder, so its stream is
# checked by its structure. On Windows: Media Foundation's H.264, checked by its structure, and Opus.
if(WIN32)
    add_executable(remote_play_tests RemotePlayMediaFoundationTests.cpp)
    target_link_libraries(remote_play_tests PRIVATE n2_remote_play n2_rp_opus GTest::gtest GTest::gtest_main)
    set_target_properties(remote_play_tests PROPERTIES CXX_STANDARD 23 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    add_test(NAME remote_play_tests COMMAND remote_play_tests)
    return()
endif()
add_executable(remote_play_tests RemotePlayCodecsTests.cpp)
target_link_libraries(remote_play_tests PRIVATE n2_remote_play n2_rp_vpx n2_rp_openh264 n2_rp_opus GTest::gtest GTest::gtest_main)
set_target_properties(remote_play_tests PROPERTIES CXX_STANDARD 23 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
target_compile_options(remote_play_tests PRIVATE -Wall -Wextra)
add_test(NAME remote_play_tests COMMAND remote_play_tests)
