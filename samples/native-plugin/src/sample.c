/*
 * A sample N2Engine native plugin (issue #480; ../README.md): a few kernels over the numeric buffers a script makes
 * with Buffer.New. It needs only n2plugin.h. Written so that it also compiles as C++.
 */
#include <n2plugin.h>

#include <stdio.h>

/* The name Plugins.Get takes; a build can give another */
#ifndef N2_SAMPLE_PLUGIN_NAME
#define N2_SAMPLE_PLUGIN_NAME "n2sample"
#endif

static int fail(char *error, uint32_t capacity, const char *message)
{
    snprintf(error, capacity, "%s", message);
    return 1;
}

/* The argument as a buffer of floats, or null */
static const n2_buffer *floats(const n2_value *args, uint32_t count, uint32_t index)
{
    if (index >= count || args[index].type != N2_TYPE_BUFFER || args[index].as.buffer.element != N2_ELEMENT_F32)
    {
        return NULL;
    }
    return &args[index].as.buffer;
}

static int number(const n2_value *args, uint32_t count, uint32_t index, double *out)
{
    if (index >= count)
    {
        return 0;
    }
    if (args[index].type == N2_TYPE_NUMBER)
    {
        *out = args[index].as.number;
        return 1;
    }
    if (args[index].type == N2_TYPE_INT)
    {
        *out = (double)args[index].as.integer;
        return 1;
    }
    return 0;
}

static void give_number(n2_value *result, double value)
{
    result->type = N2_TYPE_NUMBER;
    result->as.number = value;
}

/* sum(f32) -> number */
static int sum(void *user, const n2_value *args, uint32_t count, n2_value *result, char *error, uint32_t capacity)
{
    const n2_buffer *values = floats(args, count, 0);
    double total = 0.0;
    uint64_t i;
    (void)user;
    if (values == NULL)
    {
        return fail(error, capacity, "expects an f32 Buffer");
    }
    for (i = 0; i < values->count; ++i)
    {
        total += ((const float *)values->data)[i];
    }
    give_number(result, total);
    return 0;
}

/* sum_squares(f32) -> number */
static int sum_squares(void *user, const n2_value *args, uint32_t count, n2_value *result, char *error, uint32_t capacity)
{
    const n2_buffer *values = floats(args, count, 0);
    double total = 0.0;
    uint64_t i;
    (void)user;
    if (values == NULL)
    {
        return fail(error, capacity, "expects an f32 Buffer");
    }
    for (i = 0; i < values->count; ++i)
    {
        const double value = ((const float *)values->data)[i];
        total += value * value;
    }
    give_number(result, total);
    return 0;
}

/* saxpy(a, x, y): y = a * x + y, in place */
static int saxpy(void *user, const n2_value *args, uint32_t count, n2_value *result, char *error, uint32_t capacity)
{
    const n2_buffer *x = floats(args, count, 1);
    const n2_buffer *y = floats(args, count, 2);
    double a = 0.0;
    uint64_t i;
    (void)user;
    (void)result;
    if (!number(args, count, 0, &a) || x == NULL || y == NULL)
    {
        return fail(error, capacity, "expects a number and two f32 Buffers");
    }
    if (x->count != y->count)
    {
        return fail(error, capacity, "the buffers differ in size");
    }
    for (i = 0; i < x->count; ++i)
    {
        float *target = (float *)y->data + i;
        *target = (float)(a * ((const float *)x->data)[i] + *target);
    }
    return 0;
}

N2_PLUGIN_ENTRY(n2sample)
{
    if (host->abi < N2_PLUGIN_ABI || host->struct_size < sizeof(n2_host))
    {
        return fail(error, error_capacity, "the engine is older than this plugin");
    }
    info->abi = N2_PLUGIN_ABI;
    info->name = N2_SAMPLE_PLUGIN_NAME;
    info->version = "1.0";
    if (host->register_function(host->context, "sum", sum, NULL) != 0 ||
        host->register_function(host->context, "sum_squares", sum_squares, NULL) != 0 ||
        host->register_function(host->context, "saxpy", saxpy, NULL) != 0)
    {
        return fail(error, error_capacity, "a function could not be registered");
    }
    host->log(host->context, N2_LOG_INFO, "ready");
    return 0;
}
