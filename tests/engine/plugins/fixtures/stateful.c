/*
 * A native plugin with simulation state (issue #480, rollback netcode): a running total that step(amount) folds numbers
 * into, with the save, load and hash callbacks that put it in rollback snapshots and the state hash. Needs only
 * n2plugin.h. engine_tests builds it as a library where libraries are loaded, and linked into itself everywhere
 * (StatefulPluginStatic.cpp), so it also compiles as C++.
 */
#include <n2plugin.h>

#include <stddef.h>
#include <stdio.h>

#include "stateful.h"

#ifndef N2_STATEFUL_PLUGIN_NAME
#define N2_STATEFUL_PLUGIN_NAME "n2stateful"
#endif

static n2_stateful_instance stateful_default;

static int stateful_fail(char *error, uint32_t capacity, const char *message)
{
    snprintf(error, capacity, "%s", message);
    return 1;
}

static void stateful_put(unsigned char *out, uint64_t value)
{
    int i;
    for (i = 0; i < 8; ++i)
    {
        out[i] = (unsigned char)((value >> (8 * i)) & 0xFFu);
    }
}

static uint64_t stateful_get(const unsigned char *bytes)
{
    uint64_t value = 0;
    int i;
    for (i = 0; i < 8; ++i)
    {
        value |= (uint64_t)bytes[i] << (8 * i);
    }
    return value;
}

/* step(amount): total = total * 31 + amount (wrapping), one step more */
static int stateful_step(void *user, const n2_value *args, uint32_t count, n2_value *result, char *error,
                         uint32_t capacity)
{
    n2_stateful_instance *instance = (n2_stateful_instance *)user;
    (void)result;
    if (count != 1 || args[0].type != N2_TYPE_INT)
    {
        return stateful_fail(error, capacity, "expects an integer");
    }
    instance->total = (int64_t)((uint64_t)instance->total * 31u + (uint64_t)args[0].as.integer);
    ++instance->steps;
    return 0;
}

/* total() -> integer */
static int stateful_total(void *user, const n2_value *args, uint32_t count, n2_value *result, char *error,
                          uint32_t capacity)
{
    (void)args;
    (void)count;
    (void)error;
    (void)capacity;
    result->type = N2_TYPE_INT;
    result->as.integer = ((const n2_stateful_instance *)user)->total;
    return 0;
}

static int stateful_save(void *user, n2_state_write_function write, void *writer, char *error, uint32_t capacity)
{
    const n2_stateful_instance *instance = (const n2_stateful_instance *)user;
    unsigned char bytes[N2_STATEFUL_BYTES];
    if (instance->fail_save != 0)
    {
        return stateful_fail(error, capacity, "asked to fail the save");
    }
    stateful_put(bytes, (uint64_t)instance->total);
    stateful_put(bytes + 8, instance->steps);
    /* In two pieces: a save may write as often as it likes */
    if (write(writer, bytes, 8) != 0 || write(writer, bytes + 8, 8) != 0)
    {
        return stateful_fail(error, capacity, "the engine refused the state");
    }
    return 0;
}

static int stateful_load(void *user, const void *data, uint64_t size, char *error, uint32_t capacity)
{
    n2_stateful_instance *instance = (n2_stateful_instance *)user;
    if (instance->fail_load != 0)
    {
        return stateful_fail(error, capacity, "asked to fail the load");
    }
    if (size != N2_STATEFUL_BYTES || data == NULL)
    {
        return stateful_fail(error, capacity, "the state is not 16 bytes");
    }
    instance->total = (int64_t)stateful_get((const unsigned char *)data);
    instance->steps = stateful_get((const unsigned char *)data + 8);
    return 0;
}

static int stateful_hash(void *user, uint64_t *hash, char *error, uint32_t capacity)
{
    const n2_stateful_instance *instance = (const n2_stateful_instance *)user;
    unsigned char bytes[N2_STATEFUL_BYTES];
    uint64_t value = 14695981039346656037u; /* FNV-1a */
    uint32_t i;
    if (instance->fail_hash != 0)
    {
        return stateful_fail(error, capacity, "asked to fail the hash");
    }
    stateful_put(bytes, (uint64_t)instance->total);
    stateful_put(bytes + 8, instance->steps);
    for (i = 0; i < N2_STATEFUL_BYTES; ++i)
    {
        value = (value ^ bytes[i]) * 1099511628211u;
    }
    *hash = value;
    return 0;
}

N2_PLUGIN_ENTRY(n2stateful)
{
    n2_state_hooks hooks;
    if (host->abi < N2_PLUGIN_ABI ||
        host->struct_size < offsetof(n2_host, register_state) + sizeof(host->register_state))
    {
        return stateful_fail(error, error_capacity, "the engine is older than this plugin");
    }
    info->abi = N2_PLUGIN_ABI;
    info->name = N2_STATEFUL_PLUGIN_NAME;
    info->version = "1.0";
    if (host->register_function(host->context, "step", stateful_step, &stateful_default) != 0 ||
        host->register_function(host->context, "total", stateful_total, &stateful_default) != 0)
    {
        return stateful_fail(error, error_capacity, "a function could not be registered");
    }
    hooks.struct_size = (uint32_t)sizeof(hooks);
    hooks.reserved = 0;
    hooks.user = &stateful_default;
    hooks.save = stateful_save;
    hooks.load = stateful_load;
    hooks.hash = stateful_hash;
    if (host->register_state(host->context, &hooks) != 0)
    {
        return stateful_fail(error, error_capacity, "the state callbacks could not be registered");
    }
    return 0;
}
