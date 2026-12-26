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
#   Android            a shared library for the ABI, which Gradle packages: it is the file of the target <name>
#   the web and iOS    a static library, linked into the player with .NET's runtime
#
#   n2_add_csharp_plugin(mine mine.csproj DEPENDS ../shared/Dice.cs)
#
# A change to any file of the project's folder publishes again (but for bin, obj, hidden files and the build tree). DEPENDS names
# what the project takes from elsewhere.
#
# Only a configure that comes here needs dotnet. The first publish downloads packages of pinned versions
# (plugins/csharp/NuGet.config) to NuGet's own folder.
#
# N2_CSHARP_WEB_BACKEND chooses how the web build runs C# (docs/web-build.html#plugins-csharp). n2_link_project_plugins sets it
# from the project's "build": {"web": {"csharp": "..."}}.
#   nativeaot          the default: NativeAOT-LLVM, smaller and faster, an experimental branch of .NET
#   mono               Mono, the runtime .NET itself supports in browsers, compiled ahead of time
# The plugin's sources are the same for both.

include_guard(GLOBAL)

set(N2_CSHARP_DIR "${CMAKE_CURRENT_LIST_DIR}/../plugins/csharp")
cmake_path(ABSOLUTE_PATH N2_CSHARP_DIR NORMALIZE)
set(N2_CSHARP_DIR "${N2_CSHARP_DIR}" CACHE INTERNAL "")

function(n2_add_csharp_plugin name project_file)
    cmake_parse_arguments(PARSE_ARGV 2 arg "" "" "DEPENDS")
    if(arg_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "The C# plugin '${name}': n2_add_csharp_plugin does not know ${arg_UNPARSED_ARGUMENTS}")
    endif()
    cmake_path(ABSOLUTE_PATH project_file BASE_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" NORMALIZE)
    if(NOT EXISTS "${project_file}")
        message(FATAL_ERROR "The C# plugin '${name}': there is no ${project_file}")
    endif()

    # ----- the platform -----
    set(web FALSE)
    set(linked FALSE) # into the player, instead of a library that it loads
    set(backend nativeaot)
    if(EMSCRIPTEN)
        set(web TRUE)
        set(linked TRUE)
        set(rid browser-wasm)
        if(DEFINED N2_CSHARP_WEB_BACKEND AND NOT N2_CSHARP_WEB_BACKEND STREQUAL "")
            set(backend "${N2_CSHARP_WEB_BACKEND}")
        endif()
        if(NOT backend MATCHES "^(nativeaot|mono)$")
            message(FATAL_ERROR "The C# plugin '${name}': build.web.csharp is '${backend}', which is no web backend: \"nativeaot\" "
                "(the default) or \"mono\"")
        endif()
        # .NET's compilers for browser-wasm are taken as they are made for these
        if(NOT CMAKE_HOST_SYSTEM_NAME MATCHES "^(Windows|Linux)$" OR NOT CMAKE_HOST_SYSTEM_PROCESSOR MATCHES "^(AMD64|x86_64)$")
            message(FATAL_ERROR "The C# plugin '${name}': a web build with C# runs on Windows and Linux on x86_64, not on "
                "${CMAKE_HOST_SYSTEM_NAME} ${CMAKE_HOST_SYSTEM_PROCESSOR}: .NET's compiler for it is not set up there")
        endif()
    elseif(ANDROID)
        # .NET's names for the C library alone, which need no .NET for Android and no Java
        set(rid_arm64-v8a linux-bionic-arm64)
        set(rid_x86_64 linux-bionic-x64)
        set(rid_armeabi-v7a linux-bionic-arm)
        if(NOT DEFINED "rid_${ANDROID_ABI}")
            message(FATAL_ERROR "The C# plugin '${name}': .NET has no compiler for the Android ABI ${ANDROID_ABI}. Leave it out of "
                "build.targets.android.abis: arm64-v8a, armeabi-v7a and x86_64 can have plugins in C#")
        endif()
        set(rid "${rid_${ANDROID_ABI}}")
    elseif(IOS OR CMAKE_SYSTEM_NAME STREQUAL "Darwin")
        set(architecture "${CMAKE_OSX_ARCHITECTURES}")
        if(architecture STREQUAL "")
            set(architecture "${CMAKE_SYSTEM_PROCESSOR}")
        endif()
        set(rid_arm64 arm64)
        set(rid_x86_64 x64)
        if(NOT architecture MATCHES "^(arm64|x86_64)$")
            message(FATAL_ERROR "The C# plugin '${name}': a build with C# is for one architecture, arm64 or x86_64, not for "
                "'${architecture}' (CMAKE_OSX_ARCHITECTURES)")
        endif()
        if(NOT IOS)
            set(rid "osx-${rid_${architecture}}")
        # The name of the SDK, or the path that CMake found for it
        elseif(CMAKE_OSX_SYSROOT MATCHES "[iI][pP]hone[sS]imulator")
            set(rid "iossimulator-${rid_${architecture}}")
        else()
            set(rid "ios-${rid_${architecture}}")
        endif()
        set(linked ${IOS})
        if(rid STREQUAL "ios-x64")
            message(FATAL_ERROR "The C# plugin '${name}': an iPhone or iPad is arm64; x86_64 is for the simulator")
        endif()
    elseif(CMAKE_SYSTEM_NAME MATCHES "^(Windows|Linux)$" AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(AMD64|x86_64|ARM64|aarch64)$")
        set(system linux)
        if(WIN32)
            set(system win)
        endif()
        set(architecture x64)
        if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(ARM64|aarch64)$")
            set(architecture arm64)
        endif()
        set(rid "${system}-${architecture}")
        # .NET would link with this machine's libraries
        if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_CROSSCOMPILING)
            message(FATAL_ERROR "The C# plugin '${name}': a plugin in C# is built for Linux on Linux of the same architecture, not on "
                "${CMAKE_HOST_SYSTEM_NAME} ${CMAKE_HOST_SYSTEM_PROCESSOR}")
        endif()
    else()
        message(FATAL_ERROR "The C# plugin '${name}': C# plugins are built for Windows, Linux and macOS on x86_64 and arm64, Android, "
            "iOS and the web, not for ${CMAKE_SYSTEM_NAME} ${CMAKE_SYSTEM_PROCESSOR}")
    endif()

    find_program(N2_DOTNET dotnet DOC "The .NET SDK, for plugins written in C#" NO_CMAKE_FIND_ROOT_PATH)
    if(NOT N2_DOTNET)
        message(FATAL_ERROR "The C# plugin '${name}' needs the .NET SDK (dotnet), which is not on the PATH: https://dot.net "
            "(${N2_CSHARP_DIR}/global.json says which version)")
    endif()

    # ----- the publish -----
    # Everything it writes is in the build tree, but for NuGet's packages
    set(work "${CMAKE_CURRENT_BINARY_DIR}/csharp")
    # One for each configuration: Visual Studio builds several in a tree
    set(publish "${work}/publish/$<CONFIG>")
    set(options)
    set(environment)
    if(web)
        set(library "${publish}/${name}.a")
        set(runtime "")
        # The publish copies these there: N2CollectWebLibraries in plugins/csharp/N2CSharpPlugin.props, and N2MonoLibrary in
        # N2CSharpMono.targets
        if(backend STREQUAL "mono")
            set(files libmonosgen-2.0.a libmono-ee-interp.a libmono-icall-table.a libmono-wasm-eh-wasm.a libmono-wasm-nosimd.a
                libmono-component-debugger-stub-static.a libmono-component-diagnostics_tracing-stub-static.a
                libmono-component-hot_reload-stub-static.a libmono-component-marshal-ilgen-static.a libSystem.Native.a libz.a)
            set(javascript "")
            list(APPEND options "-p:N2Emcc=${CMAKE_C_COMPILER}" "-p:N2Emar=${CMAKE_AR}")
        else()
            set(files libbootstrapperdll.o libPortableRuntime.a libstandalonegc-disabled.a libaotminipal.a
                libWasmExceptionHandling.a libSystem.Native.a libSystem.Native.TimeZoneData.Invariant.a libStackTraceIpCanary.o)
            set(javascript "${publish}/pal_random.lib.js")
        endif()
        foreach(file IN LISTS files)
            list(APPEND runtime "${publish}/${file}")
        endforeach()
        list(APPEND options "-p:N2CSharpWebBackend=${backend}")
        if(N2ENGINE_WEB_PROFILE STREQUAL "size")
            list(APPEND options "-p:OptimizationPreference=Size")
        else()
            list(APPEND options "-p:OptimizationPreference=Speed")
        endif()
        # The compiler takes clang from <emsdk>/upstream/bin: that of the Emscripten this build uses
        cmake_path(SET emsdk NORMALIZE "${EMSCRIPTEN_ROOT_PATH}/../..")
        set(environment "EMSDK=${emsdk}")
    elseif(IOS)
        set(library "${publish}/${name}.a")
        # The publish copies these there: N2CollectAppleLibraries in plugins/csharp/N2CSharpPlugin.props
        set(files libbootstrapperdll.o libRuntime.WorkstationGC.a libeventpipe-disabled.a libstandalonegc-disabled.a
            libaotminipal.a libSystem.Native.a libSystem.IO.Compression.Native.a libbrotlienc.a libbrotlidec.a libbrotlicommon.a
            libSystem.Net.Security.Native.a libSystem.Security.Cryptography.Native.Apple.a)
        if(architecture STREQUAL "x86_64")
            list(APPEND files libRuntime.VxsortDisabled.a)
        endif()
        set(runtime "")
        foreach(file IN LISTS files)
            list(APPEND runtime "${publish}/${file}")
        endforeach()
        set(javascript "")
        if(CMAKE_OSX_DEPLOYMENT_TARGET)
            list(APPEND options "-p:AppleMinOSVersion=${CMAKE_OSX_DEPLOYMENT_TARGET}")
        endif()
    else()
        set(library "${publish}/${name}${CMAKE_SHARED_LIBRARY_SUFFIX}")
        set(runtime "")
        set(javascript "")
        if(APPLE AND CMAKE_OSX_DEPLOYMENT_TARGET)
            list(APPEND options "-p:AppleMinOSVersion=${CMAKE_OSX_DEPLOYMENT_TARGET}")
        endif()
        if(WIN32)
            # .NET finds Visual Studio's linker with vswhere, which is on nobody's PATH
            cmake_path(SET installer NORMALIZE "$ENV{ProgramFiles\(x86\)}/Microsoft Visual Studio/Installer")
            cmake_path(NATIVE_PATH installer installer)
            set(environment --modify "PATH=path_list_append:${installer}")
        elseif(ANDROID)
            # .NET links with the clang it finds first: the NDK's
            cmake_path(GET CMAKE_C_COMPILER PARENT_PATH ndk)
            cmake_path(NATIVE_PATH ndk ndk)
            set(environment --modify "PATH=path_list_prepend:${ndk}")
        endif()
    endif()
    cmake_path(GET project_file PARENT_PATH folder)
    # Not only *.cs: a project can embed a file, import a .props or list its sources
    file(GLOB_RECURSE found CONFIGURE_DEPENDS RELATIVE "${folder}" "${folder}/*")
    set(sources)
    foreach(file IN LISTS found)
        cmake_path(IS_PREFIX CMAKE_BINARY_DIR "${folder}/${file}" NORMALIZE built)
        if(NOT built AND NOT file MATCHES "^(bin|obj)/" AND NOT file MATCHES "(^|/)[.]")
            list(APPEND sources "${folder}/${file}")
        endif()
    endforeach()
    foreach(file IN LISTS arg_DEPENDS)
        cmake_path(ABSOLUTE_PATH file BASE_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" NORMALIZE)
        if(NOT EXISTS "${file}")
            message(FATAL_ERROR "The C# plugin '${name}': DEPENDS names ${file}, which is not there")
        endif()
        list(APPEND sources "${file}")
    endforeach()
    file(GLOB binding CONFIGURE_DEPENDS "${N2_CSHARP_DIR}/*.cs")
    if(web AND backend STREQUAL "mono")
        list(APPEND binding "${N2_CSHARP_DIR}/N2CSharpMono.targets" "${N2_CSHARP_DIR}/MonoEntry.c" "${N2_CSHARP_DIR}/../include/n2plugin.h")
    endif()
    # MSBuild takes environment variables as properties: Xcode sets TARGETNAME to the name of the target whose script runs, which
    # would be the name of the library
    add_custom_command(
        OUTPUT "${library}" ${runtime} ${javascript}
        COMMAND "${CMAKE_COMMAND}" -E env --unset=TARGETNAME DOTNET_CLI_TELEMETRY_OPTOUT=1 DOTNET_NOLOGO=1 ${environment}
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

    if(ANDROID)
        # Gradle packages the library of a target that CMake links, so CMake links one without contents and it is replaced
        add_custom_target("${name}_csharp" DEPENDS "${library}")
        add_library("${name}" SHARED "${N2_CSHARP_DIR}/AndroidLibrary.c")
        add_dependencies("${name}" "${name}_csharp")
        set_property(TARGET "${name}" APPEND PROPERTY LINK_DEPENDS "${library}")
        add_custom_command(TARGET "${name}" POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E copy "${library}" "$<TARGET_FILE:${name}>"
            VERBATIM)
        return()
    endif()
    if(NOT linked)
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

    # ----- linked into the web or iOS player -----
    get_property(other GLOBAL PROPERTY N2_CSHARP_LINKED_PLUGIN)
    if(other)
        message(FATAL_ERROR "The plugins '${other}' and '${name}' are both written in C#: a web or iOS player can hold one, because each brings "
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
    if(IOS)
        # What .NET links a library of its own with (Microsoft.NETCore.Native.Unix.targets); what no code uses is left out again
        target_link_libraries("${name}" INTERFACE "-framework CoreFoundation" "-framework Foundation" "-framework Security"
            "-framework Network" "-framework GSS" "-framework CryptoKit" -lc++ -lobjc -licucore -lz)
        target_link_options("${name}" INTERFACE -L/usr/lib/swift -Wl,-dead_strip_dylibs)
        return()
    endif()
    # What either runtime needs, WebAssembly exceptions, a heap that grows and a stack of 1 MB, every web build has
    # (cmake/N2EngineWeb.cmake).
    if(backend STREQUAL "mono")
        # The entry function is MonoEntry.c's, which starts the runtime first
        target_compile_definitions("${name}" PRIVATE n2_plugin_init=n2_mono_plugin_init)
        set(library_script "${N2_CSHARP_DIR}/mono.lib.js")
    else()
        # C# is compiled for this address: a pointer below it is a null reference
        target_link_options("${name}" INTERFACE -sGLOBAL_BASE=1024)
        set(library_script "${javascript}")
        # What the runtime's JavaScript reads of the module, added to the player's list by n2_link_project_plugins
        set_target_properties("${name}" PROPERTIES N2_WEB_RUNTIME_METHODS "HEAP16,HEAP32,HEAPU8")
    endif()
    target_link_options("${name}" INTERFACE "SHELL:--js-library \"${library_script}\"")
    # An option is no input: without this a change to the script links nothing again
    set_property(TARGET "${name}" APPEND PROPERTY INTERFACE_LINK_DEPENDS "${library_script}")
endfunction()
