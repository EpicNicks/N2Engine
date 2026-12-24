/* The entry function of a C# plugin that is linked into the player (cmake/N2CSharpPlugin.cmake). C# exports one name,
 * n2_plugin_init, in every build; the player asks for n2_plugin_init_<name>. */
#include <n2plugin.h>

#define N2_ENTRY_OF(name) N2_PLUGIN_ENTRY(name)

int n2_plugin_init(N2_PLUGIN_ENTRY_PARAMETERS);

N2_ENTRY_OF(N2_CSHARP_PLUGIN_NAME)
{
    return n2_plugin_init(host, info, error, error_capacity);
}
