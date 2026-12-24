# A native plugin that needs another library beside its own (issue #613; docs/scripting-lua.html#native-plugins-files): "vendor"
# stands for an SDK that is only a shared library. scripts/native-plugin-package-check.mjs builds and packages it.
cmake_minimum_required(VERSION 3.25)
project(n2vendored LANGUAGES C)

add_library(n2vendored_sdk SHARED vendor/vendor.c)
set_target_properties(n2vendored_sdk PROPERTIES OUTPUT_NAME n2vendor)

add_library(n2vendored MODULE src/plugin.c)
target_include_directories(n2vendored PRIVATE "${N2_PLUGIN_INCLUDE_DIR}" vendor)
target_link_libraries(n2vendored PRIVATE n2vendored_sdk)
set_target_properties(n2vendored PROPERTIES C_VISIBILITY_PRESET hidden)

if(N2_PLUGIN_RUNTIME_DIR)
    add_custom_command(TARGET n2vendored POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different "$<TARGET_FILE:n2vendored_sdk>" "${N2_PLUGIN_RUNTIME_DIR}")
endif()
