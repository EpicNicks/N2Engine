# The iOS player (build targets stage 10; docs/apple.html): an app bundle around the engine, with the game's pack as a
# bundle resource. Added by the root CMakeLists.txt for -DCMAKE_SYSTEM_NAME=iOS (the Xcode generator). n2build's apple
# flow (tools/n2build/lib/apple.mjs) configures it with:
#   N2ENGINE_IOS_PACK         the game's pack (n2build's cook step); without it the app is built with no game
#   N2ENGINE_IOS_BUNDLE_ID    build.targets.ios.appId (com.n2engine.game by default)
#   N2ENGINE_IOS_NAME         the name under the icon (build.targets.ios.displayName, else the project's name)
#   N2ENGINE_IOS_VERSION, N2ENGINE_IOS_BUILD   CFBundleShortVersionString and CFBundleVersion
#   N2ENGINE_IOS_ICON_ASSETS  the asset catalog holding the AppIcon set (n2build writes it from the project's icon);
#                             empty: no icon
#   N2ENGINE_IOS_ORIENTATIONS the directions allowed, separated by commas (build.targets.ios.orientations): portrait,
#                             landscape-left, portrait-upside-down, landscape-right (where the top of the device points)
set(N2ENGINE_IOS_PACK "" CACHE FILEPATH "The game's pack, put in the app bundle as game.n2pack")
set(N2ENGINE_IOS_BUNDLE_ID "com.n2engine.game" CACHE STRING "The app's bundle identifier")
set(N2ENGINE_IOS_NAME "N2Engine Game" CACHE STRING "The app's display name")
set(N2ENGINE_IOS_VERSION "1.0.0" CACHE STRING "The app's version")
set(N2ENGINE_IOS_BUILD "1" CACHE STRING "The app's build number")
set(N2ENGINE_IOS_ORIENTATIONS "portrait,landscape-left,portrait-upside-down,landscape-right" CACHE STRING
    "The directions allowed, separated by commas")

#   N2ENGINE_IOS_SDKS         a JSON file with what the native plugins bring (tools/n2build/lib/ios-sdks.mjs): keys for the
#                             Info.plist, frameworks, resources; empty: nothing. N2ENGINE_IOS_SDKS_ID: its hash, so that
#                             another one configures again
set(N2ENGINE_IOS_SDKS "" CACHE FILEPATH "What the native plugins bring, as n2build wrote it")
set(N2ENGINE_IOS_SDKS_ID "" CACHE STRING "A hash of N2ENGINE_IOS_SDKS")
set(N2_IOS_PLUGIN_KEYS "")
set(_n2_ios_resources "")
set(_n2_ios_sdks "{\"frameworks\": [], \"systemFrameworks\": [], \"resources\": []}")
if(N2ENGINE_IOS_SDKS)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${N2ENGINE_IOS_SDKS}")
    file(READ "${N2ENGINE_IOS_SDKS}" _n2_ios_sdks ENCODING UTF-8)
    string(JSON N2_IOS_PLUGIN_KEYS GET "${_n2_ios_sdks}" plist)
endif()
# The texts of a list in that file, or of one key of its objects
function(_n2_ios_list out list)
    set(found "")
    string(JSON count LENGTH "${_n2_ios_sdks}" ${list})
    if(count GREATER 0)
        math(EXPR last "${count} - 1")
        foreach(i RANGE ${last})
            string(JSON value GET "${_n2_ios_sdks}" ${list} ${i} ${ARGN})
            list(APPEND found "${value}")
        endforeach()
    endif()
    set(${out} "${found}" PARENT_SCOPE)
endfunction()

# UIKit names an interface orientation after the side the home button is on, which is opposite the device's top
set(_n2_ios_portrait "UIInterfaceOrientationPortrait")
set(_n2_ios_portrait-upside-down "UIInterfaceOrientationPortraitUpsideDown")
set(_n2_ios_landscape-left "UIInterfaceOrientationLandscapeRight")
set(_n2_ios_landscape-right "UIInterfaceOrientationLandscapeLeft")
string(REPLACE "," ";" _n2_ios_directions "${N2ENGINE_IOS_ORIENTATIONS}")
set(N2_IOS_ORIENTATIONS "")
foreach(_n2_direction IN LISTS _n2_ios_directions)
    if(NOT DEFINED _n2_ios_${_n2_direction})
        message(FATAL_ERROR "N2ENGINE_IOS_ORIENTATIONS: '${_n2_direction}' is not portrait, portrait-upside-down, landscape-left or landscape-right")
    endif()
    string(APPEND N2_IOS_ORIENTATIONS "<string>${_n2_ios_${_n2_direction}}</string>")
endforeach()
if(N2_IOS_ORIENTATIONS STREQUAL "")
    message(FATAL_ERROR "N2ENGINE_IOS_ORIENTATIONS names no direction")
endif()

if(N2ENGINE_IOS_PACK)
    if(NOT EXISTS "${N2ENGINE_IOS_PACK}")
        message(FATAL_ERROR "N2ENGINE_IOS_PACK: ${N2ENGINE_IOS_PACK} does not exist (run n2build's cook step first)")
    endif()
    # Copied under the name the player looks for, whatever the cook step called it
    configure_file("${N2ENGINE_IOS_PACK}" "${CMAKE_CURRENT_BINARY_DIR}/bundle/game.n2pack" COPYONLY)
    list(APPEND _n2_ios_resources "${CMAKE_CURRENT_BINARY_DIR}/bundle/game.n2pack")
endif()

set(N2ENGINE_IOS_ICON_ASSETS "" CACHE PATH "The asset catalog with the app's icon (AppIcon); empty: no icon")
if(N2ENGINE_IOS_ICON_ASSETS)
    if(NOT IS_DIRECTORY "${N2ENGINE_IOS_ICON_ASSETS}")
        message(FATAL_ERROR "N2ENGINE_IOS_ICON_ASSETS names a folder that does not exist: ${N2ENGINE_IOS_ICON_ASSETS}")
    endif()
    list(APPEND _n2_ios_resources "${N2ENGINE_IOS_ICON_ASSETS}")
endif()

# OpenAL Soft is in the app as a framework (n2_ios_embed_openal below), and the LGPL asks for its text wherever it goes
if(N2ENGINE_USE_AUDIO)
    list(APPEND _n2_ios_resources "${CMAKE_SOURCE_DIR}/licenses/OpenAL-Soft-LICENSE.txt")
endif()

_n2_ios_list(_n2_ios_plugin_resources resources)
list(APPEND _n2_ios_resources ${_n2_ios_plugin_resources})

add_executable(n2ios MACOSX_BUNDLE
    src/IosMain.mm
    src/IosHost.hpp
    src/IosGamepads.mm
    src/IosGamepads.hpp
    ${_n2_ios_resources}
)
if(_n2_ios_resources)
    set_source_files_properties(${_n2_ios_resources} PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
endif()
target_include_directories(n2ios PRIVATE src)
target_link_libraries(n2ios PRIVATE
    engine
    renderer
    MathCore::math
    "-framework UIKit"
    "-framework QuartzCore"
    "-framework CoreGraphics"
    "-framework AVFoundation"
    "-framework GameController"
    "-framework CoreHaptics"
    "-framework Foundation"
)
set_target_properties(n2ios PROPERTIES
    CXX_STANDARD 23
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
    OUTPUT_NAME "N2Game"
    MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/Info.plist.in"
    MACOSX_BUNDLE_GUI_IDENTIFIER "${N2ENGINE_IOS_BUNDLE_ID}"
    MACOSX_BUNDLE_BUNDLE_NAME "${N2ENGINE_IOS_NAME}"
    MACOSX_BUNDLE_SHORT_VERSION_STRING "${N2ENGINE_IOS_VERSION}"
    MACOSX_BUNDLE_BUNDLE_VERSION "${N2ENGINE_IOS_BUILD}"
    XCODE_ATTRIBUTE_PRODUCT_BUNDLE_IDENTIFIER "${N2ENGINE_IOS_BUNDLE_ID}"
    XCODE_ATTRIBUTE_TARGETED_DEVICE_FAMILY "1,2"
    XCODE_ATTRIBUTE_CLANG_ENABLE_OBJC_ARC "YES"
)
target_compile_options(n2ios PRIVATE -fobjc-arc)
if(N2ENGINE_IOS_ICON_ASSETS)
    # Xcode compiles the catalog into the app and writes the icon's keys into its Info.plist
    set_target_properties(n2ios PROPERTIES XCODE_ATTRIBUTE_ASSETCATALOG_COMPILER_APPICON_NAME "AppIcon")
endif()
n2_check_project_modules(n2ios)
# The game's native plugins (build.plugins) are compiled from its plugins/ folder and linked into the app, which may load
# no library of its own from elsewhere (cmake/N2EnginePlugins.cmake). A build with no project lists none
n2_link_project_plugins(n2ios "${N2ENGINE_PROJECT}")

# ---- the SDKs those plugins bring (docs/apple.html#plugins-sdk) ----
_n2_ios_list(_n2_ios_frameworks frameworks path)
_n2_ios_list(_n2_ios_dynamic frameworks dynamic)
_n2_ios_list(_n2_ios_system systemFrameworks)
foreach(_n2_framework IN LISTS _n2_ios_system)
    target_link_libraries(n2ios PRIVATE "-framework ${_n2_framework}")
endforeach()
set(_n2_ios_embedded "")
set(_n2_index 0)
foreach(_n2_framework _n2_dynamic IN ZIP_LISTS _n2_ios_frameworks _n2_ios_dynamic)
    target_link_libraries(n2ios PRIVATE "${_n2_framework}")
    # An object library links nothing, so each plugin's sources are told where the headers are (-F for its folder)
    string(JSON _n2_count LENGTH "${_n2_ios_sdks}" frameworks ${_n2_index} plugins)
    math(EXPR _n2_last "${_n2_count} - 1")
    foreach(_n2_i RANGE ${_n2_last})
        string(JSON _n2_plugin GET "${_n2_ios_sdks}" frameworks ${_n2_index} plugins ${_n2_i})
        target_include_directories("${_n2_plugin}" PRIVATE "${_n2_framework}")
    endforeach()
    if(_n2_dynamic)
        list(APPEND _n2_ios_embedded "${_n2_framework}")
    else()
        set(_n2_ios_static ON)
    endif()
    math(EXPR _n2_index "${_n2_index} + 1")
endforeach()

# ---- what the app loads from its own Frameworks folder (docs/apple.html#ios-libraries) ----
set_target_properties(n2ios PROPERTIES
    XCODE_EMBED_FRAMEWORKS "${_n2_ios_embedded}"
    XCODE_EMBED_FRAMEWORKS_CODE_SIGN_ON_COPY ON
    XCODE_EMBED_FRAMEWORKS_REMOVE_HEADERS_ON_COPY ON
)
# OpenAL Soft is a library of its own (LGPL), and an app can load one only as a framework it holds. It is not called like
# Apple's OpenAL.framework. The root CMakeLists.txt calls this once it has fetched OpenAL Soft, which is after this folder
function(n2_ios_embed_openal)
    get_target_property(type OpenAL TYPE)
    if(NOT type STREQUAL "SHARED_LIBRARY")
        return()
    endif()
    set_property(TARGET OpenAL PROPERTY VERSION)
    set_property(TARGET OpenAL PROPERTY SOVERSION)
    set_target_properties(OpenAL PROPERTIES
        OUTPUT_NAME OpenALSoft
        FRAMEWORK TRUE
        MACOSX_FRAMEWORK_IDENTIFIER org.openal-soft.openal
        MACOSX_FRAMEWORK_BUNDLE_VERSION 1.24.0
        MACOSX_FRAMEWORK_SHORT_VERSION_STRING 1.24.0
        MACOSX_RPATH ON
        XCODE_ATTRIBUTE_SKIP_INSTALL YES
    )
    get_target_property(embedded n2ios XCODE_EMBED_FRAMEWORKS)
    if(NOT embedded)
        set(embedded "")
    endif()
    list(APPEND embedded OpenAL)
    set_target_properties(n2ios PROPERTIES XCODE_EMBED_FRAMEWORKS "${embedded}")
endfunction()

# The run path is the app's own folder and nothing of this machine's: the app has to start on another one
set_target_properties(n2ios PROPERTIES BUILD_WITH_INSTALL_RPATH ON INSTALL_RPATH "/usr/lib/swift;@executable_path/Frameworks")
if(_n2_ios_static)
    # Categories in a static library are linked only with -ObjC; one with Swift in it names Swift's own libraries
    target_link_options(n2ios PRIVATE "-ObjC" "-L$(TOOLCHAIN_DIR)/usr/lib/swift/$(PLATFORM_NAME)" "-L$(SDKROOT)/usr/lib/swift")
endif()
