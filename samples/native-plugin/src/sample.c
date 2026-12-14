/*
 * A sample N2Engine native plugin (issue #480; ../README.md): a few kernels over the numeric buffers a script makes
 * with Buffer.New, and four components: Spinner, which works on its own fields; Mover, which moves its object and
 * finds a child through the world table; Counter, which counts physics and pointer events; and Dice, whose random
 * stream lives in its instance and rides rollback snapshots (issue #546). It needs only n2plugin.h. Written so that it
 * also compiles as C++. Every symbol but the entry function is static: the web and iOS players link it in.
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

/* ----- the component "<plugin name>.Mover": moves its object, finds a child by name and lifts it (the world table,
 * docs/scripting-lua.html#native-world) ----- */

enum
{
    MOVER_VELOCITY,
    MOVER_TARGET,
    MOVER_LIFT,
    MOVER_FOUND,
    MOVER_FIELD_COUNT
};

#define MOVER_TARGET_CAPACITY 64

typedef struct mover
{
    n2_object target; /* the child found, kept across callbacks; 0 while none is */
} mover;

static void *mover_create(void *user)
{
    (void)user;
    return calloc(1, sizeof(mover));
}

static void mover_free(void *instance, void *user)
{
    (void)user;
    free(instance);
}

/* The world table, or null when the engine is older than it */
static const n2_world *world_of(const n2_component_call *call)
{
    if (call->struct_size < offsetof(n2_component_call, world) + sizeof(call->world))
    {
        return NULL;
    }
    return call->world;
}

static int mover_update(void *instance, const n2_component_call *call, char *error, uint32_t capacity)
{
    mover *self = (mover *)instance;
    n2_field_value *fields = call->fields;
    const n2_world *world = world_of(call);
    double position[3];
    double lifted[3] = {0.0, 0.0, 0.0};
    char name[MOVER_TARGET_CAPACITY + 1];
    uint32_t length;
    int i, code;
    if (world == NULL)
    {
        return fail(error, capacity, "the engine is older than this component: it has no world table");
    }

    /* Moves the object by velocity * delta_time, in its parent's space. An object without a transform stays. */
    code = world->get_position(world->context, call->self, N2_SPACE_LOCAL, position);
    if (code == N2_OK)
    {
        for (i = 0; i < 3; ++i)
        {
            position[i] += fields[MOVER_VELOCITY].number[i] * call->delta_time;
        }
        if (world->set_position(world->context, call->self, N2_SPACE_LOCAL, position) == N2_BAD_VALUE)
        {
            return fail(error, capacity, "the position left a float's range");
        }
    }
    else if (code != N2_NO_TRANSFORM)
    {
        return fail(error, capacity, "the object could not be read");
    }

    /* The handle found earlier stays good until the child is destroyed: then every call on it answers N2_GONE, and the
     * child is looked for again */
    lifted[1] = fields[MOVER_LIFT].number[0];
    if (self->target != 0 &&
        world->set_position(world->context, self->target, N2_SPACE_LOCAL, lifted) == N2_GONE)
    {
        self->target = 0;
    }
    if (self->target == 0)
    {
        length = fields[MOVER_TARGET].text.length;
        if (length > MOVER_TARGET_CAPACITY)
        {
            length = MOVER_TARGET_CAPACITY;
        }
        if (length > 0)
        {
            memcpy(name, fields[MOVER_TARGET].text.data, length);
        }
        name[length] = '\0';
        if (length > 0 && world->find_child(world->context, call->self, name, 0, &self->target) == N2_OK &&
            self->target != 0)
        {
            world->set_position(world->context, self->target, N2_SPACE_LOCAL, lifted);
        }
    }
    fields[MOVER_FOUND].integer = self->target != 0;
    return 0;
}

static int register_mover(const n2_host *host)
{
    static char marker[] = "Marker";
    n2_field fields[MOVER_FIELD_COUNT];
    n2_component component;

    describe(&fields[MOVER_VELOCITY], "velocity", N2_FIELD_VECTOR3, 0, "Units a second, in the parent's space");
    fields[MOVER_VELOCITY].default_value.number[0] = 1.0;
    describe(&fields[MOVER_TARGET], "target", N2_FIELD_STRING, 0, "The name of the child to find and lift");
    fields[MOVER_TARGET].default_value.text.data = marker;
    fields[MOVER_TARGET].default_value.text.length = (uint32_t)(sizeof(marker) - 1);
    fields[MOVER_TARGET].default_value.text.capacity = MOVER_TARGET_CAPACITY;
    describe(&fields[MOVER_LIFT], "lift", N2_FIELD_FLOAT, 0, "The found child's local height");
    fields[MOVER_LIFT].default_value.number[0] = 2.0;
    describe(&fields[MOVER_FOUND], "found", N2_FIELD_BOOL, N2_FIELD_READ_ONLY, "Whether the child was found");

    memset(&component, 0, sizeof(component));
    component.struct_size = (uint32_t)sizeof(component);
    component.field_size = (uint32_t)sizeof(n2_field);
    component.name = "Mover";
    component.fields = fields;
    component.field_count = MOVER_FIELD_COUNT;
    component.create_instance = mover_create;
    component.free_instance = mover_free;
    component.on_update = mover_update;
    return host->register_component(host->context, &component);
}

/* ----- the component "<plugin name>.Counter": counts the physics and pointer events its object gets
 * (docs/scripting-lua.html#native-events) ----- */

enum
{
    COUNTER_COLLISIONS,
    COUNTER_TRIGGERS,
    COUNTER_COLLISIONS_2D,
    COUNTER_TRIGGERS_2D,
    COUNTER_TOUCHING,
    COUNTER_NORMAL,
    COUNTER_CLICKS,
    COUNTER_HOVERED,
    COUNTER_FIELD_COUNT
};

/* Whether the engine calls a component's event callbacks: an older one would never call them, and say nothing */
static int has_events(const n2_host *host)
{
    return host->struct_size >= offsetof(n2_host, engine_features) + sizeof(host->engine_features) &&
           (host->engine_features & N2_FEATURE_EVENTS) != 0;
}

static void count(const n2_component_call *call, int field)
{
    ++call->fields[field].integer;
}

static int counter_collision_enter(void *instance, const n2_component_call *call, const n2_contact *contact,
                                   char *error, uint32_t capacity)
{
    int i;
    (void)instance;
    (void)error;
    (void)capacity;
    count(call, COUNTER_COLLISIONS);
    ++call->fields[COUNTER_TOUCHING].integer;
    for (i = 0; i < 3; ++i)
    {
        call->fields[COUNTER_NORMAL].number[i] = contact->normal[i];
    }
    return 0;
}

static int counter_collision_enter_2d(void *instance, const n2_component_call *call, const n2_contact *contact,
                                      char *error, uint32_t capacity)
{
    int i;
    (void)instance;
    (void)error;
    (void)capacity;
    count(call, COUNTER_COLLISIONS_2D);
    ++call->fields[COUNTER_TOUCHING].integer;
    for (i = 0; i < 3; ++i)
    {
        call->fields[COUNTER_NORMAL].number[i] = contact->normal[i];
    }
    return 0;
}

static int counter_collision_exit(void *instance, const n2_component_call *call, const n2_contact *contact,
                                  char *error, uint32_t capacity)
{
    (void)instance;
    (void)contact;
    (void)error;
    (void)capacity;
    --call->fields[COUNTER_TOUCHING].integer;
    return 0;
}

static int counter_trigger_enter(void *instance, const n2_component_call *call, const n2_contact *contact,
                                 char *error, uint32_t capacity)
{
    (void)instance;
    (void)contact;
    (void)error;
    (void)capacity;
    count(call, COUNTER_TRIGGERS);
    return 0;
}

static int counter_trigger_enter_2d(void *instance, const n2_component_call *call, const n2_contact *contact,
                                    char *error, uint32_t capacity)
{
    (void)instance;
    (void)contact;
    (void)error;
    (void)capacity;
    count(call, COUNTER_TRIGGERS_2D);
    return 0;
}

static int counter_click(void *instance, const n2_component_call *call, char *error, uint32_t capacity)
{
    (void)instance;
    (void)error;
    (void)capacity;
    count(call, COUNTER_CLICKS);
    return 0;
}

static int counter_hover(void *instance, const n2_component_call *call, char *error, uint32_t capacity)
{
    (void)instance;
    (void)error;
    (void)capacity;
    call->fields[COUNTER_HOVERED].integer = 1;
    return 0;
}

static int counter_leave(void *instance, const n2_component_call *call, char *error, uint32_t capacity)
{
    (void)instance;
    (void)error;
    (void)capacity;
    call->fields[COUNTER_HOVERED].integer = 0;
    return 0;
}

static int register_counter(const n2_host *host)
{
    n2_field fields[COUNTER_FIELD_COUNT];
    n2_component component;

    describe(&fields[COUNTER_COLLISIONS], "collisions", N2_FIELD_INT, N2_FIELD_READ_ONLY, "3D collisions begun");
    describe(&fields[COUNTER_TRIGGERS], "triggers", N2_FIELD_INT, N2_FIELD_READ_ONLY, "3D triggers entered");
    describe(&fields[COUNTER_COLLISIONS_2D], "collisions2d", N2_FIELD_INT, N2_FIELD_READ_ONLY, "2D collisions begun");
    describe(&fields[COUNTER_TRIGGERS_2D], "triggers2d", N2_FIELD_INT, N2_FIELD_READ_ONLY, "2D triggers entered");
    describe(&fields[COUNTER_TOUCHING], "touching", N2_FIELD_INT, N2_FIELD_READ_ONLY,
             "Collisions begun and not yet ended, 3D and 2D");
    describe(&fields[COUNTER_NORMAL], "normal", N2_FIELD_VECTOR3, N2_FIELD_READ_ONLY,
             "The first point's normal of the last collision begun");
    describe(&fields[COUNTER_CLICKS], "clicks", N2_FIELD_INT, N2_FIELD_READ_ONLY, "Clicks on the object");
    describe(&fields[COUNTER_HOVERED], "hovered", N2_FIELD_BOOL, N2_FIELD_READ_ONLY, "Whether the pointer is over it");

    memset(&component, 0, sizeof(component));
    component.struct_size = (uint32_t)sizeof(component);
    component.field_size = (uint32_t)sizeof(n2_field);
    component.name = "Counter";
    component.fields = fields;
    component.field_count = COUNTER_FIELD_COUNT;
    component.on_collision_enter = counter_collision_enter;
    component.on_collision_exit = counter_collision_exit;
    component.on_trigger_enter = counter_trigger_enter;
    component.on_collision_enter_2d = counter_collision_enter_2d;
    component.on_collision_exit_2d = counter_collision_exit;
    component.on_trigger_enter_2d = counter_trigger_enter_2d;
    component.on_mouse_enter = counter_hover;
    component.on_mouse_exit = counter_leave;
    component.on_mouse_up_as_button = counter_click;
    return host->register_component(host->context, &component);
}

/* ----- the component "<plugin name>.Dice": rolls a die every fixed step. Its random stream is in its instance, not in
 * a field, and the instance state callbacks put it in rollback snapshots and the state hash
 * (docs/netcode.html#component-state), so a rollback rolls the same numbers again ----- */

enum
{
    DICE_SIDES,
    DICE_LAST,
    DICE_FIELD_COUNT
};

/* The instance: a xorshift32 stream and the number of rolls */
typedef struct dice
{
    uint32_t stream;
    uint32_t reserved; /* zero: the struct has no padding, but its bytes are written whole and hashed by the engine */
    uint64_t rolls;
} dice;

#define DICE_STATE_BYTES 12u

static void *dice_create(void *user)
{
    dice *self = (dice *)calloc(1, sizeof(dice));
    (void)user;
    if (self != NULL)
    {
        self->stream = 0x9E3779B9u;
    }
    return self;
}

static int dice_fixed_update(void *instance, const n2_component_call *call, char *error, uint32_t capacity)
{
    dice *self = (dice *)instance;
    int64_t sides;
    uint32_t x = self->stream;
    if (call->field_count != DICE_FIELD_COUNT)
    {
        return fail(error, capacity, "unexpected fields");
    }
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    self->stream = x;
    ++self->rolls;
    sides = call->fields[DICE_SIDES].integer;
    call->fields[DICE_LAST].integer = (int64_t)(x % (uint32_t)(sides >= 2 ? sides : 2)) + 1;
    return 0;
}

/* The state as 12 little-endian bytes (stream, rolls): the same on every platform. One write. */
static int dice_save(void *instance, void *user, n2_state_write_function write, void *writer, char *error,
                     uint32_t capacity)
{
    const dice *self = (const dice *)instance;
    unsigned char bytes[DICE_STATE_BYTES];
    int i;
    (void)user;
    for (i = 0; i < 4; ++i)
    {
        bytes[i] = (unsigned char)((self->stream >> (8 * i)) & 0xFFu);
    }
    for (i = 0; i < 8; ++i)
    {
        bytes[4 + i] = (unsigned char)((self->rolls >> (8 * i)) & 0xFFu);
    }
    if (write(writer, bytes, sizeof(bytes)) != 0)
    {
        return fail(error, capacity, "the engine refused the state");
    }
    return 0;
}

/* The bytes may come from another peer: checked before they are taken */
static int dice_load(void *instance, void *user, const void *data, uint64_t size, char *error, uint32_t capacity)
{
    dice *self = (dice *)instance;
    const unsigned char *bytes = (const unsigned char *)data;
    uint32_t stream = 0;
    uint64_t rolls = 0;
    int i;
    (void)user;
    if (size != DICE_STATE_BYTES || data == NULL)
    {
        return fail(error, capacity, "the state is not 12 bytes");
    }
    for (i = 0; i < 4; ++i)
    {
        stream |= (uint32_t)bytes[i] << (8 * i);
    }
    for (i = 0; i < 8; ++i)
    {
        rolls |= (uint64_t)bytes[4 + i] << (8 * i);
    }
    if (stream == 0)
    {
        return fail(error, capacity, "a xorshift stream is never 0");
    }
    self->stream = stream;
    self->rolls = rolls;
    return 0;
}

/* No hash_instance: the engine hashes the 12 bytes the save writes */

static int has_component_state(const n2_host *host)
{
    return host->struct_size >= offsetof(n2_host, engine_features) + sizeof(host->engine_features) &&
           (host->engine_features & N2_FEATURE_COMPONENT_STATE) != 0;
}

static int register_dice(const n2_host *host)
{
    n2_field fields[DICE_FIELD_COUNT];
    n2_component component;

    describe(&fields[DICE_SIDES], "sides", N2_FIELD_INT, N2_FIELD_RANGE, "Faces of the die");
    fields[DICE_SIDES].default_value.integer = 6;
    fields[DICE_SIDES].minimum = 2.0;
    fields[DICE_SIDES].maximum = 100.0;
    describe(&fields[DICE_LAST], "last", N2_FIELD_INT, N2_FIELD_REPLICATED | N2_FIELD_READ_ONLY, "The last roll");

    memset(&component, 0, sizeof(component));
    component.struct_size = (uint32_t)sizeof(component);
    component.field_size = (uint32_t)sizeof(n2_field);
    component.name = "Dice";
    component.fields = fields;
    component.field_count = DICE_FIELD_COUNT;
    component.create_instance = dice_create;
    component.free_instance = spinner_free; /* free() as well */
    component.on_fixed_update = dice_fixed_update;
    /* An engine without the bit ignores these callbacks without a word. The die still rolls there, its stream outside
     * that engine's snapshots as any instance's memory is, so the component is registered without them rather than
     * refused */
    if (has_component_state(host))
    {
        component.save_instance = dice_save;
        component.load_instance = dice_load;
    }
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
    if (register_spinner(host) != 0 || register_mover(host) != 0)
    {
        return fail(error, error_capacity, "a component could not be registered");
    }
    /* Counter is nothing without the events, so an engine that would not call them does not get it. A plugin that
     * cannot do without such a component refuses to load instead (docs/scripting-lua.html#native-events). */
    if (has_events(host) && register_counter(host) != 0)
    {
        return fail(error, error_capacity, "the Counter component could not be registered");
    }
    if (register_dice(host) != 0)
    {
        return fail(error, error_capacity, "the Dice component could not be registered");
    }
    host->log(host->context, N2_LOG_INFO, "ready");
    return 0;
}
