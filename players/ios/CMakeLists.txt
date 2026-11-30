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

set(_n2_ios_resources "")
if(N2ENGINE_IOS_PACK)
    if(NOT EXISTS "${N2ENGINE_IOS_PACK}")
        message(FATAL_ERROR "N2ENGINE_IOS_PACK: ${N2ENGINE_IOS_PACK} does not exist (run n2build's cook step first)")
    endif()
    # Copied under the name the player looks for, whatever the cook step called it
    configure_file("${N2ENGINE_IOS_PACK}" "${CMAKE_CURRENT_BINARY_DIR}/bundle/game.n2pack" COPYONLY)
    set(_n2_ios_resources "${CMAKE_CURRENT_BINARY_DIR}/bundle/game.n2pack")
endif()

set(N2ENGINE_IOS_ICON_ASSETS "" CACHE PATH "The asset catalog with the app's icon (AppIcon); empty: no icon")
if(N2ENGINE_IOS_ICON_ASSETS)
    if(NOT IS_DIRECTORY "${N2ENGINE_IOS_ICON_ASSETS}")
        message(FATAL_ERROR "N2ENGINE_IOS_ICON_ASSETS names a folder that does not exist: ${N2ENGINE_IOS_ICON_ASSETS}")
    endif()
    list(APPEND _n2_ios_resources "${N2ENGINE_IOS_ICON_ASSETS}")
endif()

add_executable(n2ios MACOSX_BUNDLE
    src/IosMain.mm
    src/IosHost.hpp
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
