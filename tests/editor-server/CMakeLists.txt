file(GLOB_RECURSE EDITOR_SERVER_TEST_SOURCES
        "*.cpp"
        "*.cc"
        "*.cxx"
)
# Compiled on its own below: it can't share a program with the server's headers
list(FILTER EDITOR_SERVER_TEST_SOURCES EXCLUDE REGEX "/GeneratedClientCheck\\.cpp$")
# project/ is its own program (editor_project_tests, below)
list(FILTER EDITOR_SERVER_TEST_SOURCES EXCLUDE REGEX "/project/")

add_executable(editor_server_tests ${EDITOR_SERVER_TEST_SOURCES})
# tests/common has the socket names the tests share between Windows and POSIX
target_include_directories(editor_server_tests PRIVATE ${CMAKE_SOURCE_DIR}/tests/common)

# The TLS tests (EditorTlsTests.cpp) are compiled only with the option: they act as the TLS client, so they include
# Mbed TLS's headers (its code is in N2EditorServer). Without it that file is empty and the host tests only check that
# --tls is refused.
if (N2ENGINE_EDITOR_TLS)
    # n2_mbedtls_tls (cmake/mbedtls/) carries the include directories and MBEDTLS_USER_CONFIG_FILE
    target_compile_definitions(editor_server_tests PRIVATE N2ENGINE_EDITOR_TLS=1)
    target_link_libraries(editor_server_tests PRIVATE n2_mbedtls_tls)
endif()

target_link_libraries(editor_server_tests
        PRIVATE
        N2EditorServer
        GTest::gtest
        GTest::gtest_main
)

set_target_properties(editor_server_tests PROPERTIES
        CXX_STANDARD 23
        CXX_STANDARD_REQUIRED ON
        CXX_EXTENSIONS OFF
)

if (MSVC)
    target_compile_options(editor_server_tests PRIVATE /W4)
else()
    target_compile_options(editor_server_tests PRIVATE -Wall -Wextra)
endif()

# ProtocolSpecTests checks the hand-written Protocol.hpp against the spec; ProtocolVectorTests checks the server's
# codecs against the golden vectors generated from it
target_compile_definitions(editor_server_tests PRIVATE
        N2_PROTOCOL_JSON="${CMAKE_CURRENT_SOURCE_DIR}/../../editor-server/protocol/protocol.json"
        N2_PROTOCOL_TEST_VECTORS="${CMAKE_CURRENT_SOURCE_DIR}/../../editor-server/protocol/test-vectors.json"
        N2_EDITOR_TOOLING_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/tooling"
)

# HostPluginsTests loads the sample native plugin into a project folder, where tests/engine builds it as a library
# (the platforms that load plugin libraries)
if (TARGET n2_sample_plugin)
    add_dependencies(editor_server_tests n2_sample_plugin)
    target_compile_definitions(editor_server_tests PRIVATE N2_SAMPLE_PLUGIN_PATH="$<TARGET_FILE:n2_sample_plugin>")
endif()

# ExtensionApiAnnotationTests checks the LuaLS annotations of the Editor API of editor extensions against what the host
# registers
target_compile_definitions(editor_server_tests PRIVATE
        N2_EDITOR_API_LUA="${CMAKE_CURRENT_SOURCE_DIR}/../../editor-server/editor-api.lua"
)

add_test(NAME editor_server_tests COMMAND editor_server_tests)

# The project and scene-file commands (#75): a program of their own, since they load scenes into SceneManager and
# point ResourceLoader at their project, process-wide state the tests above expect untouched (no scene loaded)
file(GLOB EDITOR_PROJECT_TEST_SOURCES "project/*.cpp")
add_executable(editor_project_tests ${EDITOR_PROJECT_TEST_SOURCES})
target_link_libraries(editor_project_tests
        PRIVATE
        N2EditorServer
        GTest::gtest
        GTest::gtest_main
)
set_target_properties(editor_project_tests PROPERTIES
        CXX_STANDARD 23
        CXX_STANDARD_REQUIRED ON
        CXX_EXTENSIONS OFF
)
if (MSVC)
    target_compile_options(editor_project_tests PRIVATE /W4)
else()
    target_compile_options(editor_project_tests PRIVATE -Wall -Wextra)
endif()
# tests/common has the deep scene JSON builder (EditorSceneDepthTests)
target_include_directories(editor_project_tests PRIVATE ${CMAKE_SOURCE_DIR}/tests/common)
# EditorExtensionAlignToolsTests loads lua_project/editor/AlignTools.lua through the extension host from where it lies;
# EditorLuaDeclarationTests compares GetLuaFields of a prefab field with the golden vector of the PrefabRef kind
target_compile_definitions(editor_project_tests PRIVATE
        N2_LUA_PROJECT_DIR="${CMAKE_SOURCE_DIR}/lua_project"
        N2_PROTOCOL_TEST_VECTORS="${CMAKE_CURRENT_SOURCE_DIR}/../../editor-server/protocol/test-vectors.json"
)
add_test(NAME editor_project_tests COMMAND editor_project_tests)

# The generated C++ client compiles (an object library nothing links: it is never part of a program)
add_library(editor_protocol_generated_check OBJECT GeneratedClientCheck.cpp)
target_include_directories(editor_protocol_generated_check PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../../editor-server/clients/cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../../editor-server/include
)
set_target_properties(editor_protocol_generated_check PROPERTIES
        CXX_STANDARD 23
        CXX_STANDARD_REQUIRED ON
        CXX_EXTENSIONS OFF
)
if (WIN32)
    set_target_properties(editor_protocol_generated_check PROPERTIES
            MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>"
    )
endif()
add_dependencies(editor_server_tests editor_protocol_generated_check)
# Compile the header the build is about to regenerate, not the one before it
if (TARGET N2ProtocolGenerate)
    add_dependencies(editor_protocol_generated_check N2ProtocolGenerate)
endif()
