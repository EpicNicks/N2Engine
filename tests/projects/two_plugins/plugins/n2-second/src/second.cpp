// The two_plugins test project's second plugin (docs/scripting-lua.html#native-plugins-static). Its name is
// "n2-second", so its entry macro takes n2_second. Its helpers are named like the sample plugin's and sit in an unnamed
// namespace: linked into one program with the sample, each plugin keeps its own.
#include <n2plugin.h>

#include <cstdint>
#include <cstdio>

namespace
{
    int fail(char *error, std::uint32_t capacity, const char *message)
    {
        std::snprintf(error, capacity, "%s", message);
        return 1;
    }

    /// sum(i32) -> integer
    int sum(void *, const n2_value *args, std::uint32_t count, n2_value *result, char *error, std::uint32_t capacity)
    {
        if (count < 1 || args[0].type != N2_TYPE_BUFFER || args[0].as.buffer.element != N2_ELEMENT_I32)
        {
            return fail(error, capacity, "expects an i32 Buffer");
        }
        const n2_buffer &values = args[0].as.buffer;
        std::int64_t total = 0;
        for (std::uint64_t i = 0; i < values.count; ++i)
        {
            total += static_cast<const std::int32_t *>(values.data)[i];
        }
        result->type = N2_TYPE_INT;
        result->as.integer = total;
        return 0;
    }
}

N2_PLUGIN_ENTRY(n2_second)
{
    if (host->abi < N2_PLUGIN_ABI || host->struct_size < sizeof(n2_host))
    {
        return fail(error, error_capacity, "the engine is older than this plugin");
    }
    info->abi = N2_PLUGIN_ABI;
    info->name = "n2-second";
    info->version = "1.0";
    if (host->register_function(host->context, "sum", sum, nullptr) != 0)
    {
        return fail(error, error_capacity, "a function could not be registered");
    }
    return 0;
}
