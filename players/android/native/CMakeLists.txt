# libn2game.so, the Android player's native library (build targets stage 8; docs/android.html). Added by the root
# CMakeLists.txt when Gradle configures this repository with the NDK (players/android/app/build.gradle): the GameActivity
# prefab (androidx.games:games-activity) is found through the paths the Android Gradle plugin hands CMake.
# A plain NDK configure (no Gradle, so no prefab) builds the engine for Android without the player: CI's compile check
find_package(game-activity CONFIG QUIET)
if(NOT game-activity_FOUND)
    message(STATUS "Android: no GameActivity prefab (not a Gradle build): libn2game.so is not built, the engine is")
    return()
endif()

# The player as a library (AndroidPlayer.hpp: RunPlayer and its hooks), for libn2game.so and for another app's native
# code, built from an N2ENGINE_EXTRA_TARGET_DIR folder with its own android_main. Its headers use engine and GameActivity
# types, so those links are PUBLIC. Such a folder cannot see this folder's imported GameActivity target: it calls
# find_package(game-activity) itself, and keeps GameActivity's native entry point with the link option below
add_library(n2androidplayer STATIC
    src/AndroidPlayer.cpp
    src/AndroidHost.cpp
    src/AndroidGamepads.cpp
)
target_include_directories(n2androidplayer PUBLIC src)
target_link_libraries(n2androidplayer
    PUBLIC
        engine
        renderer
        MathCore::math
        game-activity::game-activity_static
    PRIVATE
        android
        log
)

add_library(n2game SHARED
    src/AndroidMain.cpp
)
target_link_libraries(n2game PRIVATE n2androidplayer)
set_target_properties(n2androidplayer n2game PROPERTIES
    CXX_STANDARD 23
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)
# GameActivity's Java side calls this native entry point by name: keep it although nothing in C++ refers to it
target_link_options(n2game PRIVATE "-u" "Java_com_google_androidgamesdk_GameActivity_initializeNativeCode")
# The module check against what the game uses, as the desktop player does on link
n2_check_project_modules(n2game)
# The game's native plugins (build.plugins) as libraries for this ABI, which the player loads from the app's native
# library folder (cmake/N2EnginePlugins.cmake). Gradle builds and packages them because it names them as targets
n2_add_project_plugin_libraries("${N2ENGINE_PROJECT}")
