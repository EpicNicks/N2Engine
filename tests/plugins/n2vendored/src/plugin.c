#include <n2plugin.h>

#include "vendor.h"

#include <stdio.h>

/* answer() -> what the other library says */
static int answer(void *user, const n2_value *args, uint32_t count, n2_value *result, char *error, uint32_t capacity)
{
    (void)user;
    (void)args;
    (void)count;
    (void)error;
    (void)capacity;
    result->type = N2_TYPE_INT;
    result->as.integer = vendor_answer();
    return 0;
}

N2_PLUGIN_ENTRY(n2vendored)
{
    if (host->abi < N2_PLUGIN_ABI)
    {
        snprintf(error, error_capacity, "the engine is older than this plugin");
        return 1;
    }
    info->abi = N2_PLUGIN_ABI;
    info->name = "n2vendored";
    info->version = "1.0";
    return host->register_function(host->context, "answer", answer, NULL);
}
