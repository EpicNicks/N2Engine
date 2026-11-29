// libn2game.so, loaded by players/android's N2Activity (a GameActivity): the player (AndroidPlayer.hpp) as it is, running
// the game packed in the APK's assets.
#include <game-activity/native_app_glue/android_native_app_glue.h>

#include "AndroidPlayer.hpp"

extern "C" void android_main(android_app *app)
{
    N2Engine::Android::RunPlayer(app, {});
}
