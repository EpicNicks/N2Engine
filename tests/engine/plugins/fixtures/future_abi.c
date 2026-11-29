/* A plugin that says it was built for a newer ABI (tests/engine/scripting/NativePluginTests.cpp) */
#include <n2plugin.h>

N2_PLUGIN_ENTRY(n2future)
{
    (void)host;
    (void)error;
    (void)error_capacity;
    info->abi = N2_PLUGIN_ABI + 1u;
    info->name = "n2future";
    return 0;
}
