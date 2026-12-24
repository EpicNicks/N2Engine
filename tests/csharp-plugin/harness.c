/* Plays the engine's part of n2plugin.h for a plugin written in C# (docs/testing.html#csharp-plugin): loads
 * tests/csharp-plugin, or has it linked in on the web, and checks that both sides agree on every struct, what is registered,
 * and what the callbacks do with the fields, the world and exceptions. The engine itself is not needed.
 *
 *   harness <library>             the checks
 *   harness <library> refused     an engine that is too old: the plugin says so, and its library is closed as the engine
 *                                 closes it
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "harness.h"

#if defined(_WIN32)
#include <windows.h>
#elif defined(__EMSCRIPTEN__)
#include <emscripten.h>
#include <emscripten/eventloop.h>
#else
#include <dlfcn.h>
#include <unistd.h>
#endif

static int failures = 0;

#define CHECK(condition)                                                                                               \
    do                                                                                                                 \
    {                                                                                                                  \
        if (!(condition))                                                                                              \
        {                                                                                                              \
            printf("harness.c:%d: not true: %s\n", __LINE__, #condition);                                              \
            ++failures;                                                                                                \
        }                                                                                                              \
    } while (0)
#define CHECK_TEXT(actual, expected)                                                                                   \
    do                                                                                                                 \
    {                                                                                                                  \
        if (strcmp((actual), (expected)) != 0)                                                                         \
        {                                                                                                              \
            printf("harness.c:%d: '%s' where '%s' was expected\n", __LINE__, (actual), (expected));                    \
            ++failures;                                                                                                \
        }                                                                                                              \
    } while (0)

/* ----- the host: keeps what the plugin registers ----- */

#define MAX_COMPONENTS 8
#define MAX_FIELDS 16

typedef struct component
{
    n2_component description;
    char name[65];
    n2_field fields[MAX_FIELDS]; /* name, options and default text are copied into the members below */
    char field_names[MAX_FIELDS][65];
    char options[MAX_FIELDS][4][32];
    char defaults[MAX_FIELDS][64];
} component;

static component components[MAX_COMPONENTS];
static int component_count = 0;

static struct
{
    char name[65];
    n2_function function;
    void *user;
} functions[8];
static int function_count = 0;

static char last_log[512];
static int last_level = -1;

static void host_log(void *context, int32_t level, const char *text)
{
    (void)context;
    last_level = level;
    snprintf(last_log, sizeof(last_log), "%s", text);
    printf("log %d: %s\n", (int)level, text);
}

static int host_register_function(void *context, const char *name, n2_function function, void *user)
{
    (void)context;
    snprintf(functions[function_count].name, sizeof(functions[0].name), "%s", name);
    functions[function_count].function = function;
    functions[function_count].user = user;
    ++function_count;
    return 0;
}

static int host_register_component(void *context, const n2_component *given)
{
    (void)context;
    CHECK(given->struct_size == sizeof(n2_component));
    CHECK(given->field_size == sizeof(n2_field));
    CHECK(component_count < MAX_COMPONENTS && given->field_count <= MAX_FIELDS);
    component *kept = &components[component_count++];
    kept->description = *given;
    snprintf(kept->name, sizeof(kept->name), "%s", given->name);
    for (uint32_t i = 0; i < given->field_count; ++i)
    {
        const n2_field *field = &given->fields[i];
        kept->fields[i] = *field;
        snprintf(kept->field_names[i], sizeof(kept->field_names[i]), "%s", field->name);
        for (uint32_t option = 0; option < field->option_count && option < 4; ++option)
        {
            snprintf(kept->options[i][option], sizeof(kept->options[i][option]), "%s", field->options[option]);
        }
        if (field->kind == N2_FIELD_STRING)
        {
            snprintf(kept->defaults[i], sizeof(kept->defaults[i]), "%.*s", (int)field->default_value.text.length,
                     field->default_value.text.length != 0 ? field->default_value.text.data : "");
        }
    }
    return 0;
}

static component *find_component(const char *name)
{
    for (int i = 0; i < component_count; ++i)
    {
        if (strcmp(components[i].name, name) == 0)
        {
            return &components[i];
        }
    }
    printf("the plugin registered no component '%s'\n", name);
    exit(1);
}

/* ----- the world: object 1 is the component's own, object 2 is "Player", component 5 a body on object 1 ----- */

static double positions[3][3];
static double body_mass = 1.0;
static int64_t body_serial;
static int64_t body_type = 0;
static int player_alive = 1;

static int is_object(n2_object object) { return object == 1 || (object == 2 && player_alive); }

static int copy_text(const char *text, char *buffer, uint32_t capacity, uint32_t *length)
{
    const uint32_t size = (uint32_t)strlen(text);
    if (capacity != 0)
    {
        const uint32_t copied = size < capacity - 1 ? size : capacity - 1;
        memcpy(buffer, text, copied);
        buffer[copied] = '\0';
    }
    if (length != NULL)
    {
        *length = size;
    }
    return N2_OK;
}

/* Longer than the room the binding tries first */
static char self_name[201];

static int world_get_name(void *context, n2_object object, char *buffer, uint32_t capacity, uint32_t *length)
{
    (void)context;
    return is_object(object) ? copy_text(object == 1 ? self_name : "Player", buffer, capacity, length) : N2_GONE;
}

static int world_get_active(void *context, n2_object object, int32_t *self, int32_t *in_hierarchy)
{
    (void)context;
    if (!is_object(object))
    {
        return N2_GONE;
    }
    if (self != NULL)
    {
        *self = 1;
    }
    if (in_hierarchy != NULL)
    {
        *in_hierarchy = 1;
    }
    return N2_OK;
}

static int world_find_object(void *context, n2_object in_scene_of, const char *name, n2_object *found)
{
    (void)context;
    if (!is_object(in_scene_of))
    {
        return N2_GONE;
    }
    *found = player_alive && strcmp(name, "Player") == 0 ? 2 : 0;
    return N2_OK;
}

static int world_destroy(void *context, n2_object object)
{
    (void)context;
    return is_object(object) ? N2_OK : N2_GONE;
}

static int world_remove_entity_value(void *context, n2_object object, n2_entity entity, n2_entity_type type)
{
    (void)context;
    return is_object(object) && entity.slot == 7 && entity.generation == 9 && type == 3 ? 1234 : -1;
}

static int world_get_position(void *context, n2_object object, uint32_t space, double *xyz)
{
    (void)context;
    (void)space;
    if (!is_object(object))
    {
        return N2_GONE;
    }
    memcpy(xyz, positions[object], sizeof(positions[object]));
    return N2_OK;
}

static int world_set_position(void *context, n2_object object, uint32_t space, const double *xyz)
{
    (void)context;
    CHECK(space == N2_SPACE_WORLD);
    if (!is_object(object))
    {
        return N2_GONE;
    }
    memcpy(positions[object], xyz, sizeof(positions[object]));
    return N2_OK;
}

static int world_add_component(void *context, n2_object object, const char *type_name, n2_component_handle *added)
{
    (void)context;
    CHECK(object == 1);
    CHECK_TEXT(type_name, "Rigidbody");
    *added = 5;
    return N2_OK;
}

static int world_get_field(void *context, n2_component_handle handle, const char *field, uint32_t *kind, n2_field_value *value)
{
    (void)context;
    CHECK(handle == 5);
    if (strcmp(field, "mass") == 0)
    {
        *kind = N2_FIELD_FLOAT;
        value->number[0] = body_mass;
        return N2_OK;
    }
    if (strcmp(field, "bodyType") == 0)
    {
        *kind = N2_FIELD_ENUM;
        value->integer = body_type;
        return N2_OK;
    }
    if (strcmp(field, "serial") == 0)
    {
        *kind = N2_FIELD_INT;
        value->integer = body_serial;
        return N2_OK;
    }
    return N2_NO_FIELD;
}

static int world_set_field(void *context, n2_component_handle handle, const char *field, const n2_field_value *value)
{
    (void)context;
    CHECK(handle == 5);
    if (strcmp(field, "mass") == 0)
    {
        body_mass = value->number[0];
    }
    else if (strcmp(field, "serial") == 0)
    {
        body_serial = value->integer;
    }
    else
    {
        body_type = value->integer;
    }
    return N2_OK;
}

static int world_get_field_option(void *context, n2_component_handle handle, const char *field, uint32_t index, char *buffer,
                                  uint32_t capacity, uint32_t *length)
{
    static const char *const names[] = {"Dynamic", "Static", "Kinematic"};
    (void)context;
    (void)handle;
    CHECK_TEXT(field, "bodyType");
    return index < 3 ? copy_text(names[index], buffer, capacity, length) : N2_BAD_VALUE;
}

static n2_world world;

/* ----- a component as the engine has it: an instance, and the values of its fields ----- */

typedef struct object_component
{
    const component *type;
    void *instance;
    n2_field_value values[MAX_FIELDS];
    char texts[MAX_FIELDS][65];
    char error[N2_PLUGIN_ERROR_CAPACITY];
} object_component;

static object_component make(const char *name)
{
    object_component made;
    memset(&made, 0, sizeof(made));
    made.type = find_component(name);
    made.instance = made.type->description.create_instance(made.type->description.user);
    for (uint32_t i = 0; i < made.type->description.field_count; ++i)
    {
        made.values[i] = made.type->fields[i].default_value;
        if (made.type->fields[i].kind == N2_FIELD_STRING)
        {
            snprintf(made.texts[i], sizeof(made.texts[i]), "%s", made.type->defaults[i]);
            made.values[i].text.length = (uint32_t)strlen(made.texts[i]);
        }
    }
    return made;
}

static n2_component_call call_of(object_component *of, double delta_time)
{
    n2_component_call call;
    memset(&call, 0, sizeof(call));
    call.struct_size = sizeof(call);
    call.field_count = of->type->description.field_count;
    call.fields = of->values;
    call.user = of->type->description.user;
    call.delta_time = delta_time;
    call.self = 1;
    call.world = &world;
    for (uint32_t i = 0; i < call.field_count; ++i)
    {
        if (of->type->fields[i].kind == N2_FIELD_STRING)
        {
            of->values[i].text.data = of->texts[i];
        }
    }
    return call;
}

/* Runs a callback; what a failed one wrote is dropped, as the engine does */
static int run(object_component *of, n2_component_function function, double delta_time)
{
    object_component before = *of;
    n2_component_call call = call_of(of, delta_time);
    of->error[0] = '\0';
    const int code = function(of->instance, &call, of->error, sizeof(of->error));
    if (code != 0)
    {
        memcpy(of->values, before.values, sizeof(of->values));
        memcpy(of->texts, before.texts, sizeof(of->texts));
    }
    return code;
}

static uint32_t field_index(const object_component *of, const char *name)
{
    for (uint32_t i = 0; i < of->type->description.field_count; ++i)
    {
        if (strcmp(of->type->field_names[i], name) == 0)
        {
            return i;
        }
    }
    printf("there is no field '%s'\n", name);
    exit(1);
}

#define VALUE(of, name) (of).values[field_index(&(of), name)]

static const char *text_of(object_component *of, const char *name)
{
    static char text[65];
    const uint32_t i = field_index(of, name);
    snprintf(text, sizeof(text), "%.*s", (int)of->values[i].text.length, of->texts[i]);
    return text;
}

/* ----- the checks ----- */

static int call_function(const char *name, const n2_value *arguments, uint32_t count, n2_value *result, char *error)
{
    for (int i = 0; i < function_count; ++i)
    {
        if (strcmp(functions[i].name, name) == 0)
        {
            memset(result, 0, sizeof(*result));
            error[0] = '\0';
            return functions[i].function(functions[i].user, arguments, count, result, error, N2_PLUGIN_ERROR_CAPACITY);
        }
    }
    printf("the plugin registered no function '%s'\n", name);
    exit(1);
}

static void check_layout(void)
{
    enum { room = 65536 };
    static char lines[room + 1];
    n2_value argument, result;
    char error[N2_PLUGIN_ERROR_CAPACITY];
    memset(&argument, 0, sizeof(argument));
    argument.type = N2_TYPE_BUFFER;
    argument.as.buffer.data = lines;
    argument.as.buffer.count = room;
    argument.as.buffer.element = N2_ELEMENT_U8;
    CHECK(call_function("layout", &argument, 1, &result, error) == 0);
    CHECK(result.type == N2_TYPE_INT && result.as.integer > 0 && result.as.integer < room);

    const size_t count = sizeof(N2_LAYOUT) / sizeof(N2_LAYOUT[0]);
    char *line = strtok(lines, "\n");
    for (size_t i = 0; i < count; ++i, line = strtok(NULL, "\n"))
    {
        char expected[256];
        snprintf(expected, sizeof(expected), "%s %u %u", N2_LAYOUT[i].name, (unsigned)N2_LAYOUT[i].offset, (unsigned)N2_LAYOUT[i].size);
        CHECK_TEXT(line != NULL ? line : "(nothing)", expected);
    }
    CHECK(line == NULL);
    printf("layout: %u structs and members, pointers of %u bytes\n", (unsigned)count, (unsigned)sizeof(void *));
}

static void check_functions(void)
{
    n2_value argument, result;
    char error[N2_PLUGIN_ERROR_CAPACITY];
    memset(&argument, 0, sizeof(argument));
    argument.type = N2_TYPE_NUMBER;
    argument.as.number = 5.0;
    CHECK(call_function("half", &argument, 1, &result, error) == 0 && result.type == N2_TYPE_NUMBER && result.as.number == 2.5);
    argument.type = N2_TYPE_INT;
    argument.as.integer = 3;
    CHECK(call_function("half", &argument, 1, &result, error) == 0 && result.as.number == 1.5);
    CHECK(call_function("half", NULL, 0, &result, error) == 0 && result.type == N2_TYPE_NIL);
    argument.type = N2_TYPE_BOOL;
    argument.as.boolean = 0;
    CHECK(call_function("not", &argument, 1, &result, error) == 0 && result.type == N2_TYPE_BOOL && result.as.boolean == 1);
    CHECK(call_function("half", &argument, 1, &result, error) != 0);
    CHECK_TEXT(error, "argument 1 is not a number");
    CHECK(call_function("not", NULL, 0, &result, error) != 0);
}

static void check_description(void)
{
    const component *type = find_component("Everything");
    static const char *const names[] = {"on", "count", "big", "ratio", "exact", "text", "two", "three", "four", "turn", "tint", "doing"};
    static const uint32_t kinds[] = {N2_FIELD_BOOL, N2_FIELD_INT, N2_FIELD_INT, N2_FIELD_FLOAT, N2_FIELD_FLOAT, N2_FIELD_STRING,
                                     N2_FIELD_VECTOR2, N2_FIELD_VECTOR3, N2_FIELD_VECTOR4, N2_FIELD_QUATERNION, N2_FIELD_COLOR, N2_FIELD_ENUM};
    CHECK(type->description.field_count == 12);
    for (uint32_t i = 0; i < 12; ++i)
    {
        CHECK_TEXT(type->field_names[i], names[i]);
        CHECK(type->fields[i].kind == kinds[i]);
    }
    CHECK(type->description.flags == N2_COMPONENT_SINGLETON);
    CHECK(type->fields[0].default_value.integer == 1);
    CHECK(type->fields[1].default_value.integer == 7);
    CHECK(type->fields[1].flags == N2_FIELD_RANGE && type->fields[1].maximum == 100.0 && type->fields[1].tooltip != NULL);
    CHECK(type->fields[2].default_value.integer == (int64_t)1 << 40 && type->fields[2].flags == N2_FIELD_HIDDEN);
    CHECK(type->fields[3].default_value.number[0] == 0.5 && type->fields[3].replication_step == 0.25);
    CHECK(type->fields[4].default_value.number[0] == 0.1);
    CHECK_TEXT(type->defaults[5], "gr\xC3\xBCn");
    CHECK(type->fields[5].default_value.text.capacity == 8);
    CHECK(type->fields[8].default_value.number[3] == 4.0);
    CHECK(type->fields[9].default_value.number[3] == 1.0);
    CHECK(type->fields[11].option_count == 3 && type->fields[11].default_value.integer == 1);
    CHECK_TEXT(type->options[11][2], "Done");

    /* Only what the class has an interface for */
    CHECK(type->description.on_attach != NULL && type->description.on_update != NULL && type->description.on_destroy != NULL);
    CHECK(type->description.on_enable == NULL && type->description.on_fixed_update == NULL && type->description.on_late_update == NULL);
    CHECK(type->description.on_trigger_enter_2d != NULL && type->description.on_trigger_enter == NULL);
    CHECK(type->description.on_mouse_down != NULL && type->description.on_mouse_up == NULL);
    CHECK(type->description.save_instance == NULL && type->description.load_instance == NULL);
    CHECK(find_component("Dice")->description.save_instance != NULL && find_component("Dice")->description.hash_instance == NULL);
}

static void check_fields(void)
{
    object_component of = make("Everything");
    const n2_component *type = &of.type->description;
    CHECK(of.instance != NULL);
    CHECK(run(&of, type->on_attach, 0.0) == 0);

    /* A float member does not round the double of a field it only read, and an int member does not cut 64 bits */
    VALUE(of, "count").integer = 0;
    VALUE(of, "ratio").number[0] = 0.1;
    const object_component before = of;
    CHECK(run(&of, type->on_update, 0.0) == 0);
    CHECK(memcmp(before.values, of.values, sizeof(before.values[0]) * 5) == 0);
    CHECK_TEXT(text_of(&of, "text"), "gr\xC3\xBCn");

    VALUE(of, "count").integer = 1;
    CHECK(run(&of, type->on_update, 0.125) == 0);
    CHECK(VALUE(of, "on").integer == 0 && VALUE(of, "big").integer == ((int64_t)1 << 40) + 1);
    CHECK(VALUE(of, "ratio").number[0] == 0.25 && VALUE(of, "exact").number[0] == 0.125);
    CHECK_TEXT(text_of(&of, "text"), "caf\xC3\xA9");
    CHECK(VALUE(of, "two").number[1] == 4.0 && VALUE(of, "three").number[2] == 4.0 && VALUE(of, "four").number[0] == 4.0);
    CHECK(VALUE(of, "turn").number[0] == 1.0 && VALUE(of, "turn").number[3] == 0.0);
    CHECK(VALUE(of, "tint").number[1] == 0.5 && VALUE(of, "tint").number[3] == 0.25 && VALUE(of, "doing").integer == 2);

    /* A text over its capacity: the length says so, and the bytes stay */
    VALUE(of, "count").integer = 2;
    CHECK(run(&of, type->on_update, 0.0) == 0);
    CHECK(VALUE(of, "text").text.length == 9);
    VALUE(of, "text").text.length = 5;
    CHECK_TEXT(text_of(&of, "text"), "caf\xC3\xA9");

    n2_contact contact;
    memset(&contact, 0, sizeof(contact));
    contact.struct_size = sizeof(contact);
    contact.other = 2;
    contact.relative_velocity[2] = -3.0;
    n2_component_call call = call_of(&of, 0.0);
    CHECK(type->on_trigger_enter_2d(of.instance, &call, &contact, of.error, sizeof(of.error)) == 0);
    CHECK(VALUE(of, "three").number[2] == -3.0 && VALUE(of, "count").integer == 2);
    CHECK(run(&of, type->on_mouse_down, 0.0) == 0 && VALUE(of, "on").integer == 1);

    CHECK(run(&of, type->on_destroy, 0.0) == 0);
    CHECK(last_level == N2_LOG_WARN);
    CHECK_TEXT(last_log, "destroyed");
    type->free_instance(of.instance, type->user);
}

static void check_exceptions(void)
{
    object_component of = make("Everything");
    const n2_component_function update = of.type->description.on_update;
    VALUE(of, "count").integer = 3;
    CHECK(run(&of, update, 0.0) != 0);
    CHECK_TEXT(of.error, "InvalidOperationException: a message of the plugin \xE2\x9C\x93");
    /* Cut to the room there is, between two characters */
    n2_component_call call = call_of(&of, 0.0);
    char cut[54];
    memset(cut, 'x', sizeof(cut));
    CHECK(update(of.instance, &call, cut, sizeof(cut)) != 0);
    CHECK_TEXT(cut, "InvalidOperationException: a message of the plugin ");
    CHECK(update(of.instance, &call, NULL, 0) != 0);

    VALUE(of, "count").integer = 4;
    CHECK(run(&of, update, 0.0) != 0 && strncmp(of.error, "NullReferenceException", 22) == 0);
    VALUE(of, "count").integer = 5;
    CHECK(run(&of, update, 0.0) != 0 && strncmp(of.error, "KeyNotFoundException", 20) == 0);
    VALUE(of, "count").integer = 9;
    CHECK(run(&of, update, 0.0) != 0);
    CHECK_TEXT(of.error, "Destroy: the object or component is gone");
    VALUE(of, "count").integer = 10;
    CHECK(run(&of, update, 0.0) == 0 && VALUE(of, "big").integer == N2_GONE);
    VALUE(of, "count").integer = 11;
    CHECK(run(&of, update, 0.0) == 0 && VALUE(of, "big").integer == 1234);

    /* It goes on after them, and what the failed ones wrote is not in the members */
    VALUE(of, "count").integer = 0;
    CHECK(run(&of, update, 0.0) == 0);
    CHECK_TEXT(text_of(&of, "text"), "gr\xC3\xBCn");

    VALUE(of, "count").integer = 7;
    CHECK(run(&of, update, 0.0) == 0);
    CHECK_TEXT(text_of(&of, "text"), "0.51.5");
    of.type->description.free_instance(of.instance, of.type->description.user);

    /* A constructor that throws: no instance, and the log says why */
    CHECK(make("Broken").instance == NULL);
    CHECK(last_level == N2_LOG_ERROR);
    CHECK_TEXT(last_log, "NotSupportedException: no more");
}

static void check_garbage(void)
{
    object_component of = make("Everything");
    for (int round = 1; round <= 3; ++round)
    {
        VALUE(of, "count").integer = 6;
        CHECK(run(&of, of.type->description.on_update, 0.0) == 0);
        CHECK(VALUE(of, "big").integer == 2000 * round && VALUE(of, "doing").integer == 2);
    }
    of.type->description.free_instance(of.instance, of.type->description.user);
}

static void check_world(void)
{
    object_component of = make("Everything");
    CHECK(run(&of, of.type->description.on_attach, 0.0) == 0);
    VALUE(of, "count").integer = 8;
    memset(self_name, 'n', 200);
    CHECK(run(&of, of.type->description.on_update, 0.0) == 0);
    CHECK(strlen(last_log) == 202 && last_log[200] == ' ' && last_log[201] == '1');
    CHECK(body_serial == ((int64_t)1 << 53) + 1);
    CHECK(body_mass == 2.0 && body_type == 2 && VALUE(of, "exact").number[0] == 2.0);
    /* "Kinematic" is longer than the field's 8 bytes */
    CHECK(VALUE(of, "text").text.length == 9);
    of.type->description.free_instance(of.instance, of.type->description.user);
}

/* The sample's components */
static void check_sample(void)
{
    object_component follower = make("Follower");
    const n2_component_function update = follower.type->description.on_update;
    memset(positions, 0, sizeof(positions));
    positions[2][0] = 3.0;
    CHECK(run(&follower, update, 0.5) == 0);
    CHECK(positions[1][0] == 1.5 && VALUE(follower, "state").integer == 1);
    CHECK(run(&follower, update, 0.5) == 0 && positions[1][0] == 2.0);
    CHECK(run(&follower, update, 0.5) == 0 && VALUE(follower, "state").integer == 2);
    player_alive = 0;
    CHECK(run(&follower, update, 0.5) == 0 && VALUE(follower, "state").integer == 0);
    player_alive = 1;
    follower.type->description.free_instance(follower.instance, follower.type->description.user);
}

typedef struct saved
{
    unsigned char bytes[64];
    uint64_t size;
    int refuse;
} saved;

static int write_saved(void *writer, const void *data, uint64_t size)
{
    saved *to = writer;
    if (to->refuse || to->size + size > sizeof(to->bytes))
    {
        return 1;
    }
    memcpy(to->bytes + to->size, data, (size_t)size);
    to->size += size;
    return 0;
}

static void check_state(void)
{
    object_component dice = make("Dice");
    const n2_component *type = &dice.type->description;
    int64_t rolls[5];
    saved state;
    memset(&state, 0, sizeof(state));
    CHECK(run(&dice, type->on_fixed_update, 0.02) == 0);
    CHECK(type->save_instance(dice.instance, type->user, &write_saved, &state, dice.error, sizeof(dice.error)) == 0);
    CHECK(state.size == 4);
    for (int i = 0; i < 5; ++i)
    {
        CHECK(run(&dice, type->on_fixed_update, 0.02) == 0);
        rolls[i] = VALUE(dice, "last").integer;
        CHECK(rolls[i] >= 1 && rolls[i] <= 6);
    }
    CHECK(type->load_instance(dice.instance, type->user, state.bytes, state.size, dice.error, sizeof(dice.error)) == 0);
    for (int i = 0; i < 5; ++i)
    {
        CHECK(run(&dice, type->on_fixed_update, 0.02) == 0 && VALUE(dice, "last").integer == rolls[i]);
    }
    CHECK(type->load_instance(dice.instance, type->user, state.bytes, 3, dice.error, sizeof(dice.error)) != 0);
    CHECK_TEXT(dice.error, "the saved state is too short");
    CHECK(type->load_instance(dice.instance, type->user, NULL, 0, dice.error, sizeof(dice.error)) != 0);
    unsigned char zeros[5] = {1, 0, 0, 0, 0};
    CHECK(type->load_instance(dice.instance, type->user, zeros, 5, dice.error, sizeof(dice.error)) != 0);
    CHECK_TEXT(dice.error, "LoadState left bytes of the saved state unread");
    state.refuse = 1;
    CHECK(type->save_instance(dice.instance, type->user, &write_saved, &state, dice.error, sizeof(dice.error)) != 0);
    CHECK_TEXT(dice.error, "the engine refused the saved state");
    type->free_instance(dice.instance, type->user);
}

#ifdef __EMSCRIPTEN__
int n2_plugin_init_n2cstest(N2_PLUGIN_ENTRY_PARAMETERS);
#endif

#if defined(__EMSCRIPTEN__)
static void check_later(void *user)
{
    (void)user;
    CHECK_TEXT(last_log, "later");
    printf("C# plugin: %s\n", failures == 0 ? "ok" : "FAILED");
    emscripten_force_exit(failures == 0 ? 0 : 1);
}
#endif

int main(int argc, char **argv)
{
    setvbuf(stdout, NULL, _IONBF, 0); /* what was said before a crash */
    n2_plugin_init_function init = NULL;
#if defined(__EMSCRIPTEN__)
    init = &n2_plugin_init_n2cstest;
#elif defined(_WIN32)
    HMODULE library = argc > 1 ? LoadLibraryA(argv[1]) : NULL;
    if (library != NULL)
    {
        init = (n2_plugin_init_function)(void *)GetProcAddress(library, "n2_plugin_init");
    }
#else
    void *library = argc > 1 ? dlopen(argv[1], RTLD_NOW | RTLD_LOCAL) : NULL;
    if (library != NULL)
    {
        init = (n2_plugin_init_function)dlsym(library, "n2_plugin_init");
    }
#endif
    if (init == NULL)
    {
        printf("no n2_plugin_init in %s\n", argc > 1 ? argv[1] : "(no library given)");
        return 1;
    }

    world.struct_size = sizeof(world);
    world.get_name = &world_get_name;
    world.get_active = &world_get_active;
    world.find_object = &world_find_object;
    world.destroy = &world_destroy;
    world.remove_entity_value = &world_remove_entity_value;
    world.get_position = &world_get_position;
    world.set_position = &world_set_position;
    world.add_component = &world_add_component;
    world.get_field = &world_get_field;
    world.set_field = &world_set_field;
    world.get_field_option = &world_get_field_option;

    static n2_host host;
    host.struct_size = sizeof(host);
    host.abi = N2_PLUGIN_ABI;
    host.log = &host_log;
    host.register_function = &host_register_function;
    host.register_component = &host_register_component;
    host.engine_features = N2_FEATURE_WORLD | N2_FEATURE_EVENTS | N2_FEATURE_FIELDS | N2_FEATURE_COMPONENT_STATE |
                           N2_FEATURE_ENGINE_COMPONENTS | N2_FEATURE_SPAWN | N2_FEATURE_PHYSICS | N2_FEATURE_INPUT;
    n2_plugin_info info;
    memset(&info, 0, sizeof(info));
    info.struct_size = sizeof(info);
    char error[N2_PLUGIN_ERROR_CAPACITY] = "";

    /* An engine older than what the binding needs, then one without a feature that a component's callbacks need. Both are
     * refused, and the plugin starts all the same when it is asked again */
    const int refused = argc > 2 && strcmp(argv[2], "refused") == 0;
    host.struct_size = offsetof(n2_host, engine_features);
    CHECK(init(&host, &info, error, sizeof(error)) != 0);
    CHECK_TEXT(error, "the engine is older than this plugin");
    CHECK(info.abi == N2_PLUGIN_ABI);
    host.struct_size = sizeof(host);
    host.engine_features &= ~(uint64_t)N2_FEATURE_EVENTS;
    CHECK(init(&host, &info, error, sizeof(error)) != 0);
    CHECK_TEXT(error, "the engine is older than what component Follower needs");
    host.engine_features |= N2_FEATURE_EVENTS;
#if !defined(__EMSCRIPTEN__)
    if (refused)
    {
        /* .NET's runtime has a thread of its own by now: its code must stay where it is */
#if defined(_WIN32)
        FreeLibrary(library);
        Sleep(1500);
#else
        dlclose(library);
        usleep(1500000);
#endif
        printf("refused: %s\n", failures == 0 ? "ok" : "FAILED");
        return failures == 0 ? 0 : 1;
    }
#endif
    (void)refused;

    const int code = init(&host, &info, error, sizeof(error));
    CHECK_TEXT(error, code == 0 ? error : "");
    CHECK(code == 0);
    if (code != 0)
    {
        return 1;
    }
    CHECK_TEXT(info.name, "n2cstest");
    CHECK_TEXT(info.version, "2.5");

    check_layout();
    check_functions();
    check_description();
    check_fields();
    check_exceptions();
    check_garbage();
    check_world();
    check_sample();
    check_state();
#if defined(__EMSCRIPTEN__)
    /* What C# does after the callback, on the page's event loop. On the desktop it is on a thread of .NET's own. */
    n2_value result;
    CHECK(call_function("later", NULL, 0, &result, error) == 0);
    emscripten_set_timeout(&check_later, 500.0, NULL);
#else
    printf("C# plugin: %s\n", failures == 0 ? "ok" : "FAILED");
#endif
    return failures == 0 ? 0 : 1;
}
