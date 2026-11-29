/* A library with no plugin entry point: PluginRegistry::Load must say so (tests/engine/scripting/NativePluginTests.cpp) */
#include <n2plugin.h>

N2_PLUGIN_EXPORT int n2_not_the_entry(void)
{
    return 0;
}
