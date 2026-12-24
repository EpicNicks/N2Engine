# A native plugin written in C# (docs/scripting-lua.html#native-csharp). The plugin's own CMakeLists.txt includes this file:
#
#   project(mine LANGUAGES C)
#   include("${N2_PLUGIN_INCLUDE_DIR}/../../cmake/N2CSharpPlugin.cmake")
#   n2_add_csharp_plugin(mine mine.csproj)
#
# n2_add_csharp_plugin(<name> <project file>) makes the target <name> that the builds of plugins ask for
# (cmake/N2EnginePlugins.cmake, tools/n2build): `dotnet publish` with NativeAOT compiles the C# project, which imports
# plugins/csharp/N2CSharpPlugin.props and whose assembly is called <name>, to
#   the desktop        a shared library, copied to CMAKE_LIBRARY_OUTPUT_DIRECTORY
#   the web            a static library, linked into the player with .NET's runtime (NativeAOT-LLVM, experimental)
# Only a configure that comes here needs dotnet. The first publish downloads packages of pinned versions
# (plugins/csharp/NuGet.config) to NuGet's own folder.
#
# N2_CSHARP_WEB_BACKEND chooses how the web build runs C#: nativeaot, the default, or mono, which is not made yet and
# refused. n2_link_project_plugins sets it from the project's "build": {"web": {"csharp": "..."}}.

include_guard(GLOBAL)

set(N2_CSHARP_DIR "${CMAKE_CURRENT_LIST_DIR}/../plugins/csharp")
cmake_path(ABSOLUTE_PATH N2_CSHARP_DIR NORMALIZE)
set(N2_CSHARP_DIR "${N2_CSHARP_DIR}" CACHE INTERNAL "")

function(n2_add_csharp_plugin name project_file)
    cmake_path(ABSOLUTE_PATH project_file BASE_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" NORMALIZE)
    if(NOT EXISTS "${project_file}")
        message(FATAL_ERROR "The C# plugin '${name}': there is no ${project_file}")
    endif()

    # ----- the platform -----
    set(web FALSE)
    if(EMSCRIPTEN)
        set(web TRUE)
        set(rid browser-wasm)
        set(backend nativeaot)
        if(DEFINED N2_CSHARP_WEB_BACKEND AND NOT N2_CSHARP_WEB_BACKEND STREQUAL "")
            set(backend "${N2_CSHARP_WEB_BACKEND}")
        endif()
        if(backend STREQUAL "mono")
            message(FATAL_ERROR "The C# plugin '${name}': the web backend 'mono' does not exist yet. Take build.web.csharp out of "
                "project.n2proj, or set it to \"nativeaot\"")
        elseif(NOT backend STREQUAL "nativeaot")
            message(FATAL_ERROR "The C# plugin '${name}': build.web.csharp is '${backend}', which is no web backend (nativeaot)")
        endif()
    elseif(WIN32 AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(AMD64|x86_64)$")
        set(rid win-x64)
    elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_SYSTEM_PROCESSOR STREQUAL "x86_64")
        set(rid linux-x64)
    else()
        message(FATAL_ERROR "The C# plugin '${name}': C# plugins are built for Windows and Linux on x86_64 and for the web, not for "
            "${CMAKE_SYSTEM_NAME} ${CMAKE_SYSTEM_PROCESSOR} yet")
    endif()

    find_program(N2_DOTNET dotnet DOC "The .NET SDK, for plugins written in C#" NO_CMAKE_FIND_ROOT_PATH)
    if(NOT N2_DOTNET)
        message(FATAL_ERROR "The C# plugin '${name}' needs the .NET SDK (dotnet), which is not on the PATH: https://dot.net "
            "(${N2_CSHARP_DIR}/global.json says which version)")
    endif()

    # ----- the publish -----
    # Everything it writes is in the build tree, but for NuGet's packages
    set(work "${CMAKE_CURRENT_BINARY_DIR}/csharp")
    set(publish "${work}/publish")
    set(options)
    set(environment)
    if(web)
        set(library "${publish}/${name}.a")
        set(runtime "")
        # N2CollectWebLibraries in plugins/csharp/N2CSharpPlugin.props copies these there
        foreach(file libbootstrapperdll.o libPortableRuntime.a libstandalonegc-disabled.a libaotminipal.a
                libWasmExceptionHandling.a libSystem.Native.a libSystem.Native.TimeZoneData.Invariant.a
                libStackTraceIpCanary.o)
            list(APPEND runtime "${publish}/${file}")
        endforeach()
        set(javascript "${publish}/pal_random.lib.js")
        list(APPEND options "-p:N2CSharpWebBackend=${backend}")
        if(N2ENGINE_WEB_PROFILE STREQUAL "size")
            list(APPEND options "-p:OptimizationPreference=Size")
        else()
            list(APPEND options "-p:OptimizationPreference=Speed")
        endif()
        # The compiler takes clang from <emsdk>/upstream/bin: that of the Emscripten this build uses
        cmake_path(SET emsdk NORMALIZE "${EMSCRIPTEN_ROOT_PATH}/../..")
        set(environment "EMSDK=${emsdk}")
    else()
        set(library "${publish}/${name}${CMAKE_SHARED_LIBRARY_SUFFIX}")
        set(runtime "")
        set(javascript "")
        if(WIN32)
            # .NET finds Visual Studio's linker with vswhere, which is on nobody's PATH
            cmake_path(SET installer NORMALIZE "$ENV{ProgramFiles\(x86\)}/Microsoft Visual Studio/Installer")
            cmake_path(NATIVE_PATH installer installer)
            set(environment --modify "PATH=path_list_append:${installer}")
        endif()
    endif()
    cmake_path(GET project_file PARENT_PATH folder)
    file(GLOB_RECURSE sources CONFIGURE_DEPENDS "${folder}/*.cs")
    list(FILTER sources EXCLUDE REGEX "^${folder}/(bin|obj)/")
    file(GLOB binding CONFIGURE_DEPENDS "${N2_CSHARP_DIR}/*.cs")
    add_custom_command(
        OUTPUT "${library}" ${runtime} ${javascript}
        COMMAND "${CMAKE_COMMAND}" -E env DOTNET_CLI_TELEMETRY_OPTOUT=1 DOTNET_NOLOGO=1 ${environment}
            "${N2_DOTNET}" publish "${project_file}" -c "$<IF:$<CONFIG:Debug>,Debug,Release>" -r ${rid} -o "${publish}"
            "-p:N2CSharpDir=${N2_CSHARP_DIR}" "-p:BaseIntermediateOutputPath=${work}/obj/" "-p:BaseOutputPath=${work}/bin/"
            -p:Platform=AnyCPU # a Visual Studio environment has a Platform of its own
            -nodeReuse:false -p:UseSharedCompilation=false # no process that stays behind for the next build
            ${options}
        # Newer than the sources: the runtime's keep the date of their package, and the compiler may find nothing to do
        COMMAND "${CMAKE_COMMAND}" -E touch_nocreate "${library}" ${runtime} ${javascript}
        DEPENDS "${project_file}" ${sources} ${binding} "${N2_CSHARP_DIR}/N2CSharpPlugin.props"
            "${N2_CSHARP_DIR}/NuGet.config" "${N2_CSHARP_DIR}/global.json"
        WORKING_DIRECTORY "${N2_CSHARP_DIR}" # global.json chooses the SDK
        COMMENT "Compiling the C# plugin ${name} (${rid})"
        VERBATIM USES_TERMINAL)

    if(NOT web)
        # The build that asked for it named the folder; on its own, beside the build tree's other files
        set(output "${CMAKE_LIBRARY_OUTPUT_DIRECTORY}")
        if(output STREQUAL "")
            set(output "${CMAKE_CURRENT_BINARY_DIR}")
        endif()
        set(file "${name}.dll")
        if(NOT WIN32)
            set(file "lib${name}.so")
        endif()
        add_custom_target("${name}" ALL
            COMMAND "${CMAKE_COMMAND}" -E make_directory "${output}"
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${library}" "${output}/${file}"
            DEPENDS "${library}"
            VERBATIM)
        return()
    endif()

    # ----- linked into the web player -----
    get_property(other GLOBAL PROPERTY N2_CSHARP_LINKED_PLUGIN)
    if(other)
        message(FATAL_ERROR "The plugins '${other}' and '${name}' are both written in C#: a web player can hold one, because each brings "
            "the whole .NET runtime. Put their components in one plugin")
    endif()
    set_property(GLOBAL PROPERTY N2_CSHARP_LINKED_PLUGIN "${name}")

    string(REPLACE "-" "_" symbol "${name}")
    add_custom_target("${name}_csharp" DEPENDS "${library}" ${runtime} ${javascript})
    add_library("${name}" OBJECT "${N2_CSHARP_DIR}/StaticEntry.c")
    add_dependencies("${name}" "${name}_csharp")
    target_include_directories("${name}" PRIVATE "${N2_CSHARP_DIR}/../include")
    target_compile_definitions("${name}" PRIVATE N2_PLUGIN_STATIC "N2_CSHARP_PLUGIN_NAME=${symbol}")
    target_link_libraries("${name}" INTERFACE "${library}" ${runtime})
    # C# is compiled for this address: a pointer below it is a null reference. The rest of what it needs (WebAssembly
    # exceptions, a heap that grows, a stack of 1 MB) every web build has (cmake/N2EngineWeb.cmake).
    target_link_options("${name}" INTERFACE -sGLOBAL_BASE=1024 "SHELL:--js-library \"${javascript}\"")
    # What the runtime's JavaScript reads of the module, added to the player's list by n2_link_project_plugins
    set_target_properties("${name}" PROPERTIES N2_WEB_RUNTIME_METHODS "HEAP16,HEAP32,HEAPU8")
endfunction()
