/*
 * A sample N2Engine native plugin (issue #480; ../README.md): a few kernels over the numeric buffers a script makes
 * with Buffer.New, and a component, Spinner. It needs only n2plugin.h. Written so that it also compiles as C++.
 */
#include <n2plugin.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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

/* ----- the component "<plugin name>.Spinner": turns an angle, and counts the whole turns ----- */

/* The fields, in the order they are declared: the index of each in n2_component_call.fields */
enum
{
    SPINNER_SPEED,
    SPINNER_ANGLE,
    SPINNER_TURNS,
    SPINNER_UPDATES,
    SPINNER_RUNNING,
    SPINNER_DIRECTION,
    SPINNER_LABEL,
    SPINNER_AXIS,
    SPINNER_TINT,
    SPINNER_FIELD_COUNT
};

/* What the plugin keeps for one component, beside the fields the engine keeps */
typedef struct spinner
{
    int64_t updates; /* since the component was attached */
} spinner;

static void *spinner_create(void *user)
{
    (void)user;
    return calloc(1, sizeof(spinner));
}

static void spinner_free(void *instance, void *user)
{
    (void)user;
    free(instance);
}

static int spinner_attach(void *instance, const n2_component_call *call, char *error, uint32_t capacity)
{
    (void)instance;
    if (call->field_count != SPINNER_FIELD_COUNT)
    {
        return fail(error, capacity, "unexpected fields");
    }
    call->fields[SPINNER_UPDATES].integer = 0;
    return 0;
}

static int spinner_update(void *instance, const n2_component_call *call, char *error, uint32_t capacity)
{
    spinner *self = (spinner *)instance;
    n2_field_value *fields = call->fields;
    double angle, direction;
    int64_t whole;
    ++self->updates;
    fields[SPINNER_UPDATES].integer = self->updates;
    if (fields[SPINNER_RUNNING].integer == 0)
    {
        return 0;
    }
    direction = fields[SPINNER_DIRECTION].integer == 0 ? 1.0 : -1.0;
    angle = fields[SPINNER_ANGLE].number[0] + direction * fields[SPINNER_SPEED].number[0] * call->delta_time;
    if (!(angle > -1e15 && angle < 1e15))
    {
        return fail(error, capacity, "the angle is too large");
    }
    /* Into 0 to 360 degrees, without the C math library */
    whole = (int64_t)(angle / 360.0);
    angle -= (double)whole * 360.0;
    if (angle < 0.0)
    {
        angle += 360.0;
        --whole;
    }
    fields[SPINNER_ANGLE].number[0] = angle;
    fields[SPINNER_TURNS].integer += whole;
    return 0;
}

static void describe(n2_field *field, const char *name, uint32_t kind, uint32_t flags, const char *tooltip)
{
    memset(field, 0, sizeof(*field));
    field->name = name;
    field->kind = kind;
    field->flags = flags;
    field->tooltip = tooltip;
}

static int register_spinner(const n2_host *host)
{
    static const char *const directions[] = {"Forward", "Backward"};
    static char label[] = "spinner";
    n2_field fields[SPINNER_FIELD_COUNT];
    n2_component component;

    describe(&fields[SPINNER_SPEED], "speed", N2_FIELD_FLOAT, N2_FIELD_RANGE | N2_FIELD_REPLICATED,
             "Degrees a second");
    fields[SPINNER_SPEED].default_value.number[0] = 90.0;
    fields[SPINNER_SPEED].maximum = 3600.0;
    describe(&fields[SPINNER_ANGLE], "angle", N2_FIELD_FLOAT, N2_FIELD_REPLICATED, "Degrees, 0 to 360");
    describe(&fields[SPINNER_TURNS], "turns", N2_FIELD_INT, N2_FIELD_REPLICATED | N2_FIELD_READ_ONLY, "Whole turns");
    describe(&fields[SPINNER_UPDATES], "updates", N2_FIELD_INT, N2_FIELD_READ_ONLY, NULL);
    describe(&fields[SPINNER_RUNNING], "running", N2_FIELD_BOOL, 0, NULL);
    fields[SPINNER_RUNNING].default_value.integer = 1;
    describe(&fields[SPINNER_DIRECTION], "direction", N2_FIELD_ENUM, 0, NULL);
    fields[SPINNER_DIRECTION].options = directions;
    fields[SPINNER_DIRECTION].option_count = 2;
    describe(&fields[SPINNER_LABEL], "label", N2_FIELD_STRING, N2_FIELD_REPLICATED, NULL);
    fields[SPINNER_LABEL].default_value.text.data = label;
    fields[SPINNER_LABEL].default_value.text.length = (uint32_t)(sizeof(label) - 1);
    fields[SPINNER_LABEL].default_value.text.capacity = 32;
    describe(&fields[SPINNER_AXIS], "axis", N2_FIELD_VECTOR3, 0, NULL);
    fields[SPINNER_AXIS].default_value.number[1] = 1.0;
    describe(&fields[SPINNER_TINT], "tint", N2_FIELD_COLOR, 0, NULL);
    fields[SPINNER_TINT].default_value.number[0] = 1.0;
    fields[SPINNER_TINT].default_value.number[1] = 1.0;
    fields[SPINNER_TINT].default_value.number[2] = 1.0;
    fields[SPINNER_TINT].default_value.number[3] = 1.0;

    memset(&component, 0, sizeof(component));
    component.struct_size = (uint32_t)sizeof(component);
    component.field_size = (uint32_t)sizeof(n2_field);
    component.name = "Spinner";
    component.fields = fields;
    component.field_count = SPINNER_FIELD_COUNT;
    component.create_instance = spinner_create;
    component.free_instance = spinner_free;
    component.on_attach = spinner_attach;
    component.on_update = spinner_update;
    /* The host copies the description before it returns, so it can live on this stack */
    return host->register_component(host->context, &component);
}

N2_PLUGIN_ENTRY(n2sample)
{
    /* register_component is not in every ABI 1 host's table */
    if (host->abi < N2_PLUGIN_ABI ||
        host->struct_size < offsetof(n2_host, register_component) + sizeof(host->register_component))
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
    if (register_spinner(host) != 0)
    {
        return fail(error, error_capacity, "the Spinner component could not be registered");
    }
    host->log(host->context, N2_LOG_INFO, "ready");
    return 0;
}
