# A game's native plugins as part of this build tree (issue #480; docs/scripting-lua.html#native-plugins). Included by the
# root CMakeLists.txt. Only for the platforms whose build holds the plugins: the desktop builds each plugin on its own
# (tools/n2build) and loads it from beside the player.
#
#   n2_link_project_plugins(<program> <project folder>)
#       The web and iOS players, and a private target whose system loads no libraries: every plugin the project lists is
#       compiled from plugins/<name>/ as an object library with N2_PLUGIN_STATIC and linked into <program>, with a
#       generated file that lists their entry functions (Plugins::LinkedProjectPlugins, engine/plugins/LinkedPlugins.hpp).
#       The program passes that list to Plugins::LoadGamePlugins. A project that lists none gives an empty list.
#
#   n2_add_project_plugin_libraries(<project folder>)
#       Android (players/android/native, once per ABI): every listed plugin that has a CMakeLists.txt is built as the
#       shared library lib<name>.so, which Gradle packages in the app's native libraries (players/android/app/build.gradle).
#       One without a CMakeLists.txt must bring plugins/<name>/bin/android-<arch>/lib<name>.so, which n2build packages.
#
# What either one asks of plugins/<name>/CMakeLists.txt: its library target is named <name> and made with the type the
# build chooses, MODULE when the plugin is built on its own:
#
#   if(NOT DEFINED N2_PLUGIN_LIBRARY_TYPE)
#       set(N2_PLUGIN_LIBRARY_TYPE MODULE)
#   endif()
#   add_library(<name> ${N2_PLUGIN_LIBRARY_TYPE} src/...)
#
# A plugin written in C# calls n2_add_csharp_plugin instead (cmake/N2CSharpPlugin.cmake).
#
# Either one leaves out a plugin whose n2plugin.json names the targets it is for, and not this one.
#
# The folder is added with add_subdirectory, so it shares this build's target names and compile options: the plugin names
# its other targets <name>_..., and finds its files from CMAKE_CURRENT_SOURCE_DIR. N2_PLUGIN_INCLUDE_DIR holds n2plugin.h.

include_guard(GLOBAL)

set(N2ENGINE_PLUGIN_INCLUDE_DIR "${CMAKE_CURRENT_LIST_DIR}/../plugins/include" CACHE INTERNAL "")

# The names "build": {"plugins": [...]} of <project folder>/project.n2proj lists, in order, checked by the rules of
# Plugins::ReadProjectPluginList (engine/src/plugins/ProjectPlugins.cpp). An empty folder name lists nothing.
function(n2_read_project_plugins project_dir out_var)
    set(${out_var} "" PARENT_SCOPE)
    if(project_dir STREQUAL "")
        return()
    endif()
    set(file "${project_dir}/project.n2proj")
    if(NOT EXISTS "${file}")
        return()
    endif()
    file(READ "${file}" text)
    # A change to the list configures the tree again
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${file}")

    string(JSON build_type ERROR_VARIABLE error TYPE "${text}" build)
    if(error)
        string(JSON unused ERROR_VARIABLE parse_error LENGTH "${text}")
        if(parse_error)
            message(FATAL_ERROR "${file}: not valid JSON (${parse_error})")
        endif()
        return()
    endif()
    if(build_type STREQUAL "NULL")
        return()
    endif()
    if(NOT build_type STREQUAL "OBJECT")
        message(FATAL_ERROR "${file}: build: not an object")
    endif()
    string(JSON list_type ERROR_VARIABLE error TYPE "${text}" build plugins)
    if(error OR list_type STREQUAL "NULL")
        return()
    endif()
    if(NOT list_type STREQUAL "ARRAY")
        message(FATAL_ERROR "${file}: build.plugins: not an array")
    endif()
    string(JSON count LENGTH "${text}" build plugins)
    if(count GREATER 64)
        message(FATAL_ERROR "${file}: build.plugins: more than 64 plugins")
    endif()
    # Names no plugin may have: PluginRegistry::ReservedLibraryNames (engine/src/plugins/PluginRegistry.cpp), which
    # a test of n2build compares with this list
    set(reserved
        advapi32 bcrypt cfgmgr32 comctl32 comdlg32 crypt32 d3d9 d3d11 d3d12 d3dcompiler_47 dbgcore dbghelp dinput8 dsound
        dwmapi dxcompiler dxgi dxil gdi32 glu32 hid imm32 iphlpapi kernel32 kernelbase msvcp140 msvcp140_1 msvcp140_2
        msvcrt ntdll ole32 oleaut32 opengl32 secur32 setupapi shell32 shlwapi ucrtbase user32 userenv uxtheme vcruntime140
        vcruntime140_1 version vulkan-1 winhttp wininet winmm ws2_32 xinput1_3 xinput1_4 xinput9_1_0
        c dl egl gcc_s gl libc libdl libm libpthread m pthread rt vulkan x11
        openal openal32 physx_64 physxcommon_64 physxcooking_64 physxdevice64 physxfoundation_64 physxgpu_64 soft_oal)
    set(names "")
    set(folded "")
    if(count GREATER 0)
        math(EXPR last "${count} - 1")
        foreach(index RANGE ${last})
            string(JSON entry_type TYPE "${text}" build plugins ${index})
            string(JSON name GET "${text}" build plugins ${index})
            string(LENGTH "${name}" length)
            if(NOT entry_type STREQUAL "STRING" OR NOT name MATCHES "^[A-Za-z0-9_-]+$" OR length GREATER 64)
                message(FATAL_ERROR "${file}: build.plugins: an entry is not a plugin name (letters, digits, '-' and '_', at most 64)")
            endif()
            string(TOLOWER "${name}" lower)
            if(lower MATCHES "^(con|prn|aux|nul|(com|lpt)[0-9])$")
                message(FATAL_ERROR "${file}: build.plugins: '${name}' is a Windows device name, which no file can be called")
            endif()
            if(lower IN_LIST reserved)
                message(FATAL_ERROR "${file}: build.plugins: '${name}' is the name of a system or engine library, which "
                    "the plugin's library would shadow beside the game")
            endif()
            if(lower IN_LIST folded)
                message(FATAL_ERROR "${file}: build.plugins: '${name}' is listed twice")
            endif()
            list(APPEND folded "${lower}")
            list(APPEND names "${name}")
        endforeach()
    endif()
    set(${out_var} "${names}" PARENT_SCOPE)
endfunction()

# Adds <project folder>/plugins/<name> with its library made as <type> (OBJECT or SHARED), and checks that it was
function(_n2_add_project_plugin project_dir name type)
    set(source "${project_dir}/plugins/${name}")
    # Added already, for another program of this tree
    get_property(added GLOBAL PROPERTY "N2ENGINE_PLUGIN_${name}")
    if(added STREQUAL "${source}:${type}")
        return()
    endif()
    if(TARGET "${name}")
        message(FATAL_ERROR "The plugin name '${name}' is the name of a target of this build: rename the plugin")
    endif()
    set(N2_PLUGIN_LIBRARY_TYPE ${type})
    set(N2_PLUGIN_INCLUDE_DIR "${N2ENGINE_PLUGIN_INCLUDE_DIR}")
    # A plugin's own default for the include folder (set ... CACHE) keeps the one above, whatever CMake it asks for
    set(CMAKE_POLICY_DEFAULT_CMP0126 NEW)
    add_subdirectory("${source}" "${CMAKE_BINARY_DIR}/plugins/${name}")
    if(NOT TARGET "${name}")
        message(FATAL_ERROR "${source}/CMakeLists.txt made no target '${name}': a plugin's library target is named after the plugin")
    endif()
    get_target_property(made "${name}" TYPE)
    if(NOT made STREQUAL "${type}_LIBRARY")
        message(FATAL_ERROR "${source}/CMakeLists.txt made '${name}' as a ${made}, and this build needs a ${type} library: "
            "write add_library(${name} \${N2_PLUGIN_LIBRARY_TYPE} ...), setting N2_PLUGIN_LIBRARY_TYPE to MODULE only when it "
            "is not defined (docs/scripting-lua.html#native-plugins-static)")
    endif()
    target_include_directories("${name}" PRIVATE "${N2ENGINE_PLUGIN_INCLUDE_DIR}")
    if(type STREQUAL "OBJECT")
        target_compile_definitions("${name}" PRIVATE N2_PLUGIN_STATIC)
    endif()
    set_property(GLOBAL PROPERTY "N2ENGINE_PLUGIN_${name}" "${source}:${type}")
endfunction()

# "build": {"web": {"csharp": "..."}} of <project folder>/project.n2proj: how a web player runs the plugins written in C#
# (N2_CSHARP_WEB_BACKEND, cmake/N2CSharpPlugin.cmake, which checks the name). Empty without the key.
function(_n2_read_csharp_web_backend project_dir out_var)
    set(${out_var} "" PARENT_SCOPE)
    if(project_dir STREQUAL "" OR NOT EXISTS "${project_dir}/project.n2proj")
        return()
    endif()
    file(READ "${project_dir}/project.n2proj" text)
    string(JSON backend ERROR_VARIABLE error GET "${text}" build web csharp)
    if(NOT error AND NOT backend STREQUAL "")
        set(${out_var} "${backend}" PARENT_SCOPE)
    endif()
endfunction()

# Takes the plugins that are not for this target out of the list: plugins/<name>/n2plugin.json can name the targets one is
# for ("platforms"). n2build does the same before it configures (supportedPlugins, tools/n2build/lib/plugins.mjs).
function(_n2_leave_out_plugins project_dir list_var)
    if(N2ENGINE_TARGET)
        set(target "${N2ENGINE_TARGET}")
    elseif(EMSCRIPTEN)
        set(target web)
    elseif(ANDROID)
        set(target android)
    elseif(IOS)
        set(target ios)
    else()
        return()
    endif()
    set(kept "")
    foreach(name IN LISTS ${list_var})
        set(manifest "${project_dir}/plugins/${name}/n2plugin.json")
        set(supported TRUE)
        if(EXISTS "${manifest}")
            set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${manifest}")
            file(READ "${manifest}" text)
            string(JSON unused ERROR_VARIABLE error LENGTH "${text}")
            if(error)
                message(FATAL_ERROR "${manifest}: not valid JSON (${error})")
            endif()
            string(JSON type ERROR_VARIABLE error TYPE "${text}" platforms)
            if(NOT error AND NOT type STREQUAL "NULL")
                if(NOT type STREQUAL "ARRAY")
                    message(FATAL_ERROR "${manifest}: platforms must be a list of targets")
                endif()
                set(supported FALSE)
                string(JSON count LENGTH "${text}" platforms)
                if(count GREATER 0)
                    math(EXPR last "${count} - 1")
                    foreach(index RANGE ${last})
                        string(JSON platform GET "${text}" platforms ${index})
                        if(platform STREQUAL target)
                            set(supported TRUE)
                        endif()
                    endforeach()
                endif()
            endif()
        endif()
        if(supported)
            list(APPEND kept "${name}")
        else()
            message(STATUS "The native plugin ${name} is left out: ${manifest} does not name the target ${target}")
        endif()
    endforeach()
    set(${list_var} "${kept}" PARENT_SCOPE)
endfunction()

function(n2_link_project_plugins program project_dir)
    n2_read_project_plugins("${project_dir}" names)
    _n2_leave_out_plugins("${project_dir}" names)
    _n2_read_csharp_web_backend("${project_dir}" N2_CSHARP_WEB_BACKEND)
    set(symbols "")
    set(declarations "")
    set(entries "")
    foreach(name IN LISTS names)
        # The entry function is n2_plugin_init_<name>, and a C name has no '-'
        string(REPLACE "-" "_" symbol "${name}")
        if(symbol IN_LIST symbols)
            message(FATAL_ERROR "build.plugins: two plugins would both have the entry function n2_plugin_init_${symbol} "
                "(a '-' in a name is '_' there): rename one")
        endif()
        list(APPEND symbols "${symbol}")
        if(NOT EXISTS "${project_dir}/plugins/${name}/CMakeLists.txt")
            message(FATAL_ERROR "build.plugins: '${name}' has no ${project_dir}/plugins/${name}/CMakeLists.txt. This target "
                "links a plugin into the player, so it is built from its sources: a prebuilt library in bin/ is not used")
        endif()
        # An object library: every object of it is linked, so a symbol two plugins both define is a link error rather
        # than one of them quietly getting the other's
        _n2_add_project_plugin("${project_dir}" "${name}" OBJECT)
        target_link_libraries(${program} PRIVATE "${name}")
        # Emscripten runtime methods the plugin's JavaScript needs: the web player exports them (web/CMakeLists.txt)
        get_target_property(methods "${name}" N2_WEB_RUNTIME_METHODS)
        if(methods)
            set_property(TARGET ${program} APPEND_STRING PROPERTY N2_WEB_RUNTIME_METHODS ",${methods}")
        endif()
        string(APPEND declarations "    int n2_plugin_init_${symbol}(N2_PLUGIN_ENTRY_PARAMETERS);\n")
        string(APPEND entries "            {\"${name}\", &n2_plugin_init_${symbol}},\n")
    endforeach()

    list(LENGTH names count)
    set(text "// Written by cmake/N2EnginePlugins.cmake from the project's build.plugins. Do not edit.\n")
    string(APPEND text "#include <array>\n\n#include \"engine/plugins/LinkedPlugins.hpp\"\n\n")
    if(count GREATER 0)
        string(APPEND text "extern \"C\"\n{\n${declarations}}\n\n")
        string(APPEND text "namespace N2Engine::Plugins\n{\n    std::span<const LinkedPlugin> LinkedProjectPlugins()\n    {\n")
        string(APPEND text "        static const std::array<LinkedPlugin, ${count}> plugins{{\n${entries}        }};\n")
        string(APPEND text "        return plugins;\n    }\n}\n")
    else()
        string(APPEND text "namespace N2Engine::Plugins\n{\n    std::span<const LinkedPlugin> LinkedProjectPlugins()\n    {\n")
        string(APPEND text "        return {};\n    }\n}\n")
    endif()
    # Written only when it changes, so a reconfigure does not relink the program
    set(generated "${CMAKE_CURRENT_BINARY_DIR}/${program}-plugins/LinkedProjectPlugins.cpp")
    set(old "")
    if(EXISTS "${generated}")
        file(READ "${generated}" old)
    endif()
    if(NOT old STREQUAL text)
        file(WRITE "${generated}" "${text}")
    endif()
    target_sources(${program} PRIVATE "${generated}")
    if(count GREATER 0)
        list(JOIN names ", " shown)
        message(STATUS "Native plugins linked into ${program}: ${shown}")
    endif()
endfunction()

function(n2_add_project_plugin_libraries project_dir)
    n2_read_project_plugins("${project_dir}" names)
    _n2_leave_out_plugins("${project_dir}" names)
    # Libraries of these names are the app's or the system's
    set(taken n2game openal c m dl log android z)
    foreach(name IN LISTS names)
        string(TOLOWER "${name}" lower)
        if(lower IN_LIST taken)
            message(FATAL_ERROR "build.plugins: lib${name}.so is the name of a library the app or the system has: rename the plugin")
        endif()
        if(EXISTS "${project_dir}/plugins/${name}/CMakeLists.txt")
            _n2_add_project_plugin("${project_dir}" "${name}" SHARED)
            # The name Plugins::PluginLibraryFileName looks for, whatever the plugin's own CMake says
            set_target_properties("${name}" PROPERTIES PREFIX "lib" OUTPUT_NAME "${name}" SUFFIX ".so" DEBUG_POSTFIX "")
            message(STATUS "Native plugin ${name} (${ANDROID_ABI}): built from plugins/${name}")
        else()
            message(STATUS "Native plugin ${name} (${ANDROID_ABI}): no CMakeLists.txt, so its prebuilt library is packaged")
        endif()
    endforeach()
endfunction()
