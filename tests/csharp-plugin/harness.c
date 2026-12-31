/* Plays the engine's part of n2plugin.h for a plugin written in C# (docs/testing.html#csharp-plugin): loads
 * tests/csharp-plugin, or has it linked in (N2_HARNESS_LINKED: the web and iOS, as their players do), and checks that both sides agree on every struct, what is registered,
 * and what the callbacks do with the fields, the world and exceptions. The engine itself is not needed.
 *
 *   harness <library>             the checks
 *   harness <library> refused     an engine that is too old: the plugin says so, and its library is closed as the engine
 *                                 closes it
 */
#include <math.h>
#include <stdarg.h>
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
#include <pthread.h>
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

/* What the plugin asked the engine for, a line each: the functions below write it down, and a check compares it */
static char calls[4096];

static void note(const char *format, ...)
{
    const size_t length = strlen(calls);
    va_list arguments;
    va_start(arguments, format);
    vsnprintf(calls + length, sizeof(calls) - length, format, arguments);
    va_end(arguments);
}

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
} functions[16];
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

/* The game's settings for the plugin, its events and the platform */
static char last_event[64];
static uint32_t last_event_size;

static const char *host_get_setting(void *context, const char *key)
{
    (void)context;
    return strcmp(key, "appId") == 0 ? "gr\xC3\xBCn" : strcmp(key, "empty") == 0 ? "" : NULL;
}

static int host_post_event(void *context, const char *name, const void *data, uint32_t size)
{
    (void)context;
    if (strcmp(name, "full") == 0)
    {
        return 1;
    }
    snprintf(last_event, sizeof(last_event), "%s=%.*s", name, (int)size, size != 0 ? (const char *)data : "");
    last_event_size = size;
    return 0;
}

static double last_profile;
static uint32_t host_profile_name(void *context, const char *name)
{
    (void)context;
    return (uint32_t)strlen(name);
}
static void host_profile_begin(void *context, uint32_t name)
{
    (void)context;
    last_profile += name;
}
static void host_profile_end(void *context)
{
    (void)context;
    last_profile += 0.5;
}
static void host_profile_counter(void *context, uint32_t name, double value)
{
    (void)context;
    last_profile = value + name;
}

static int platform_known;
static int host_get_platform(void *context, n2_platform *platform)
{
    (void)context;
    if (!platform_known || platform->struct_size != sizeof(n2_platform))
    {
        return 1;
    }
    platform->kind = N2_PLATFORM_ANDROID;
    platform->activity = &platform_known;
    return 0;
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

/* As the engine: its own types come first, and a plugin's get their numbers once it has loaded */
static const char *const engine_types[] = {"Position", "Rotation", "Scale", "Velocity", "Lifetime", "Tint", "Parent", "Look",
                                           "Sprite", "Networked", "Body", "BodyShape", "Steering", "Seek", "Flee"};
enum { TYPE_POSITION = 0, TYPE_VELOCITY = 3, TYPE_TINT = 5, TYPE_HEAT = 100, TYPE_FROZEN = 101 };

/* The struct Heat of src/Things.cs */
typedef struct heat
{
    float degrees;
    uint8_t on;
    int32_t count;
    int32_t now;
    float two[2], three[3], four[4], glow[4], turn[4];
    n2_entity source;
    n2_asset_id skin;
} heat;

static struct
{
    char name[65];
    n2_entity_component description;
    n2_entity_field fields[MAX_FIELDS];
    char field_names[MAX_FIELDS][65];
    heat defaults;
} entity_components[2];
static uint32_t entity_component_count = 0;

static struct
{
    n2_system description;
    char text[160]; /* its name, what it writes, reads and leaves out */
} systems[2];
static uint32_t system_count = 0;

static n2_state_hooks state_hooks;

static int host_register_entity_component(void *context, const n2_entity_component *given)
{
    (void)context;
    CHECK(given->struct_size == sizeof(n2_entity_component) && given->field_size == sizeof(n2_entity_field));
    CHECK(entity_component_count < 2 && given->field_count <= MAX_FIELDS && given->size <= sizeof(heat));
    const uint32_t kept = entity_component_count++;
    entity_components[kept].description = *given;
    snprintf(entity_components[kept].name, sizeof(entity_components[kept].name), "%s", given->name);
    for (uint32_t i = 0; i < given->field_count; ++i)
    {
        entity_components[kept].fields[i] = given->fields[i];
        snprintf(entity_components[kept].field_names[i], sizeof(entity_components[kept].field_names[i]), "%s", given->fields[i].name);
    }
    memcpy(&entity_components[kept].defaults, given->defaults, given->size);
    return 0;
}

static int host_register_system(void *context, const n2_system *given)
{
    (void)context;
    CHECK(given->struct_size == sizeof(n2_system) && system_count < 2);
    systems[system_count].description = *given;
    calls[0] = '\0';
    note("%s", given->name);
    for (uint32_t i = 0; i < given->write_count; ++i)
    {
        note(" writes %s", given->writes[i]);
    }
    for (uint32_t i = 0; i < given->read_count; ++i)
    {
        note(" reads %s", given->reads[i]);
    }
    for (uint32_t i = 0; i < given->without_count; ++i)
    {
        note(" without %s", given->without[i]);
    }
    snprintf(systems[system_count].text, sizeof(systems[0].text), "%s", calls);
    ++system_count;
    return 0;
}

static int host_register_state(void *context, const n2_state_hooks *hooks)
{
    (void)context;
    CHECK(hooks->struct_size == sizeof(n2_state_hooks));
    state_hooks = *hooks;
    return 0;
}

static n2_entity_type host_find_entity_type(void *context, const char *name)
{
    (void)context;
    for (uint32_t i = 0; i < sizeof(engine_types) / sizeof(engine_types[0]); ++i)
    {
        if (strcmp(engine_types[i], name) == 0)
        {
            return i;
        }
    }
    return N2_NO_ENTITY_TYPE;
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

/* ----- the world: object 1 is the component's own, object 2 is "Player". Components of object 1: 5, a body, and 6, a Joint ----- */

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

static heat kept_heat;
static int has_heat = 0;

static int world_remove_entity_value(void *context, n2_object object, n2_entity entity, n2_entity_type type)
{
    (void)context;
    if (type == TYPE_HEAT)
    {
        const int had = has_heat;
        has_heat = 0;
        return had ? N2_OK : N2_NO_FIELD;
    }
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

static const char *const joint_fields[] = {"target", "body", "two", "three", "four", "turn", "tint"};
static const uint32_t joint_kinds[] = {N2_FIELD_OBJECT, N2_FIELD_COMPONENT, N2_FIELD_VECTOR2, N2_FIELD_VECTOR3,
                                       N2_FIELD_VECTOR4, N2_FIELD_QUATERNION, N2_FIELD_COLOR};
static n2_field_value joint[7];

static int joint_field(const char *name)
{
    for (int i = 0; i < 7; ++i)
    {
        if (strcmp(joint_fields[i], name) == 0)
        {
            return i;
        }
    }
    return -1;
}

static int world_get_field(void *context, n2_component_handle handle, const char *field, uint32_t *kind, n2_field_value *value)
{
    (void)context;
    if (handle == 6)
    {
        const int i = joint_field(field);
        if (i < 0)
        {
            return N2_NO_FIELD;
        }
        *kind = joint_kinds[i];
        *value = joint[i];
        return N2_OK;
    }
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
    if (handle == 6)
    {
        joint[joint_field(field)] = *value;
        return N2_OK;
    }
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

static int world_find_component(void *context, n2_object object, const char *type_name, n2_component_handle *found)
{
    (void)context;
    *found = object == 1 && strcmp(type_name, "Joint") == 0 ? 6 : 0;
    return N2_OK;
}

static int world_get_component_at(void *context, n2_object object, uint32_t index, n2_component_handle *found)
{
    static const n2_component_handle all[] = {5, 0, 6}; /* the plugin of the second is not loaded */
    (void)context;
    CHECK(object == 1);
    if (index >= 3)
    {
        return N2_BAD_VALUE;
    }
    *found = all[index];
    return N2_OK;
}

static int world_get_component_type(void *context, n2_component_handle handle, char *buffer, uint32_t capacity, uint32_t *length)
{
    (void)context;
    return handle == 6 ? copy_text("Joint", buffer, capacity, length) : N2_GONE;
}

static int joint_active = 1;

static int world_get_component_active(void *context, n2_component_handle handle, int32_t *active)
{
    (void)context;
    *active = joint_active;
    return handle == 6 ? N2_OK : N2_GONE;
}

static int world_set_component_active(void *context, n2_component_handle handle, int32_t active)
{
    (void)context;
    joint_active = active;
    return handle == 6 ? N2_OK : N2_GONE;
}

static int world_get_layer(void *context, n2_object object, int32_t *layer)
{
    (void)context;
    *layer = 7;
    return object == 1 ? N2_OK : N2_GONE;
}

static int world_set_layer(void *context, n2_object object, int32_t layer, int32_t recursive)
{
    (void)context;
    note("layer of %d: %d %d\n", (int)object, (int)layer, (int)recursive);
    return N2_OK;
}

static int world_get_layer_mask(void *context, const char *name, uint32_t *mask)
{
    (void)context;
    *mask = strcmp(name, "Enemy") == 0 ? 1u << 5 : 1u << 4;
    return strcmp(name, "Enemy") == 0 || strcmp(name, "Wall") == 0 ? N2_OK : N2_BAD_VALUE;
}

static int world_push_body(void *context, n2_object object, uint32_t dimensions, uint32_t push, const double *xyz)
{
    (void)context;
    if (object != 1)
    {
        return N2_NO_BODY;
    }
    note("push %u %u: %g %g %g\n", (unsigned)dimensions, (unsigned)push, xyz[0], xyz[1], xyz[2]);
    return N2_OK;
}

static int world_get_velocity(void *context, n2_object object, uint32_t dimensions, double *linear, double *angular)
{
    (void)context;
    CHECK(object == 1);
    for (int i = 0; i < 3; ++i)
    {
        if (linear != NULL)
        {
            linear[i] = dimensions == N2_PHYSICS_2D && i == 2 ? 0.0 : 1.0 + i;
        }
        if (angular != NULL)
        {
            angular[i] = dimensions == N2_PHYSICS_2D && i != 2 ? 0.0 : 4.0 + i;
        }
    }
    return N2_OK;
}

static int world_set_velocity(void *context, n2_object object, uint32_t dimensions, const double *linear, const double *angular)
{
    (void)context;
    CHECK(object == 1 && (linear == NULL) != (angular == NULL));
    const double *given = linear != NULL ? linear : angular;
    note("%s velocity %u: %g %g %g\n", linear != NULL ? "linear" : "angular", (unsigned)dimensions, given[0], given[1], given[2]);
    return N2_OK;
}

static int find_hits(const char *what, const n2_query *query, n2_hit *hits, uint32_t capacity, uint32_t *found, uint32_t count)
{
    CHECK(query->struct_size == sizeof(n2_query) && query->hit_size == sizeof(n2_hit));
    if (capacity < count) /* asked again, with more room */
    {
        *found = count;
    }
    else
    {
        note("%s %u %u, flags %u, layers %u, from %g %g %g", what, (unsigned)query->dimensions, (unsigned)query->shape,
             (unsigned)query->flags, (unsigned)query->layer_mask, query->origin[0], query->origin[1], query->origin[2]);
        if (query->direction[2] != 0.0 || query->direction[1] != 0.0)
        {
            note(", way %g %g %g, most %g", query->direction[0], query->direction[1], query->direction[2], query->max_distance);
        }
        if (query->radius != 0.0)
        {
            note(", radius %g", query->radius);
        }
        if (query->shape == N2_SHAPE_CAPSULE)
        {
            note(", end %g %g %g", query->end[0], query->end[1], query->end[2]);
        }
        if (query->shape == N2_SHAPE_BOX)
        {
            note(", half %g %g %g, turn %g %g %g %g, angle %g", query->half_extents[0], query->half_extents[1], query->half_extents[2],
                 query->rotation[0], query->rotation[1], query->rotation[2], query->rotation[3], query->angle);
        }
        note("\n");
        *found = count;
    }
    for (uint32_t i = 0; i < count && i < capacity; ++i)
    {
        const n2_hit hit = {2, 100 + i, {i, 1.0, 2.0}, {0.0, 1.0, 0.0}, i + 0.5};
        hits[i] = hit;
    }
    return N2_OK;
}

static int world_cast(void *context, const n2_query *query, n2_hit *hits, uint32_t capacity, uint32_t *found)
{
    (void)context;
    const int moves = query->direction[0] != 0.0 || query->direction[1] != 0.0 || query->direction[2] != 0.0;
    return find_hits("cast", query, hits, capacity, found, !moves ? 0 : (query->flags & N2_QUERY_ALL) != 0 ? 20 : 1);
}

static int world_overlap(void *context, const n2_query *query, n2_hit *hits, uint32_t capacity, uint32_t *found)
{
    (void)context;
    return find_hits("overlap", query, hits, capacity, found, 20);
}

/* ----- its entities: 40 of them, one less for each component that a question names. Those made have the slots from 10 on ----- */

static uint32_t next_slot = 10;

static void note_values(const n2_entity_value *values, uint32_t value_count)
{
    for (uint32_t i = 0; i < value_count; ++i)
    {
        /* A value may lie anywhere: the engine copies its bytes */
        float first[3];
        memcpy(first, values[i].value, sizeof(first));
        if (values[i].type == TYPE_HEAT)
        {
            heat given;
            memcpy(&given, values[i].value, sizeof(given));
            note(", heat %g %d", given.degrees, (int)given.count);
            kept_heat = given;
            has_heat = 1;
        }
        else
        {
            note(", %u: %g %g %g", (unsigned)values[i].type, first[0], first[1], first[2]);
        }
    }
    note("\n");
}

static int world_create_entities(void *context, n2_object object, const n2_entity_value *values, uint32_t value_count,
                                 uint32_t count, n2_entity *created)
{
    (void)context;
    CHECK(object == 1);
    note("create %u", (unsigned)count);
    note_values(values, value_count);
    for (uint32_t i = 0; i < count; ++i)
    {
        const n2_entity made = {next_slot++, 1};
        created[i] = made;
    }
    return N2_OK;
}

static int world_spawn_entities(void *context, n2_object object, const char *prefab, const n2_entity_value *values,
                                uint32_t value_count, uint32_t count, n2_entity *created)
{
    note("%s: ", prefab);
    return world_create_entities(context, object, values, value_count, count, created);
}

static int world_destroy_entity(void *context, n2_object object, n2_entity entity)
{
    (void)context;
    CHECK(object == 1);
    note("destroy %u %u\n", (unsigned)entity.slot, (unsigned)entity.generation);
    return entity.generation != 0 ? N2_OK : N2_GONE;
}

static int world_get_entity_value(void *context, n2_object object, n2_entity entity, n2_entity_type type, void *value)
{
    (void)context;
    CHECK(object == 1);
    if (entity.generation == 0)
    {
        return N2_GONE;
    }
    if (type != TYPE_HEAT || !has_heat)
    {
        return N2_NO_FIELD;
    }
    memcpy(value, &kept_heat, sizeof(kept_heat));
    return N2_OK;
}

static int world_set_entity_value(void *context, n2_object object, n2_entity entity, n2_entity_type type, const void *value)
{
    (void)context;
    CHECK(object == 1 && entity.slot == 10 && type == TYPE_HEAT);
    memcpy(&kept_heat, value, sizeof(kept_heat));
    return N2_OK;
}

static void check_types(const n2_entity_type *types, uint32_t type_count)
{
    static const n2_entity_type asked[] = {TYPE_HEAT, TYPE_FROZEN, TYPE_POSITION};
    CHECK(type_count <= 3);
    for (uint32_t i = 0; i < type_count; ++i)
    {
        CHECK(types[i] == asked[i]);
    }
}

static int world_count_entities(void *context, n2_object object, const n2_entity_type *types, uint32_t type_count, uint64_t *count)
{
    (void)context;
    CHECK(object == 1);
    check_types(types, type_count);
    *count = 40 - type_count;
    return N2_OK;
}

static int world_find_entities(void *context, n2_object object, const n2_entity_type *types, uint32_t type_count, n2_entity *entities,
                               uint64_t capacity, uint64_t *count)
{
    world_count_entities(context, object, types, type_count, count);
    for (uint32_t i = 0; i < *count && i < capacity; ++i)
    {
        const n2_entity found = {i, 1};
        entities[i] = found;
    }
    return N2_OK;
}

static int world_find_entities_near(void *context, n2_object object, const double point[3], double radius, const n2_entity_type *types,
                                    uint32_t type_count, n2_near_entity *found, uint64_t capacity, uint64_t *count)
{
    CHECK(point[0] == 1.0 && point[1] == 2.0 && point[2] == 3.0 && radius == 4.0);
    world_count_entities(context, object, types, type_count, count);
    for (uint32_t i = 0; i < *count && i < capacity; ++i)
    {
        const n2_near_entity near_one = {{i, 1}, (float)i + 0.5f};
        found[i] = near_one;
    }
    return N2_OK;
}

static int world_raycast_entities(void *context, n2_object object, const double from[3], const double direction[3], double max_distance,
                                  const n2_entity_type *types, uint32_t type_count, n2_entity *entity, double *distance, double point[3])
{
    (void)context;
    CHECK(object == 1 && from[2] == 3.0 && direction[2] == 1.0 && max_distance == 9.0);
    check_types(types, type_count);
    const n2_entity met = {8, 1}, none = {0, 0};
    *entity = type_count == 0 ? met : none;
    *distance = 2.5;
    point[0] = from[0];
    point[1] = from[1];
    point[2] = from[2] + 2.5;
    return N2_OK;
}

static int world_find_asset(void *context, const char *text, n2_asset_id *asset)
{
    (void)context;
    if (strcmp(text, "Cube") != 0)
    {
        return N2_GONE;
    }
    asset->bytes[15] = 1;
    return N2_OK;
}

static int world_crowd_spawn(void *context, n2_component_handle crowd, uint32_t count, const double *position, uint32_t *spawned)
{
    (void)context;
    note("crowd %d: %u", (int)crowd, (unsigned)count);
    if (position != NULL)
    {
        note(" at %g %g %g", position[0], position[1], position[2]);
    }
    note("\n");
    *spawned = count * 3 / 4;
    return N2_OK;
}

static int world_crowd_clear(void *context, n2_component_handle crowd)
{
    (void)context;
    note("crowd %d: clear\n", (int)crowd);
    return N2_OK;
}

static int world_crowd_count(void *context, n2_component_handle crowd, uint64_t *count)
{
    (void)context;
    CHECK(crowd == 6);
    *count = 165;
    return N2_OK;
}

static int world_crowd_set_value(void *context, n2_component_handle crowd, n2_entity_type type, const void *value)
{
    (void)context;
    note("crowd %d: %u %g\n", (int)crowd, (unsigned)type, *(const float *)value);
    return N2_OK;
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

static void check_host_functions(void)
{
    n2_value result;
    char error[N2_PLUGIN_ERROR_CAPACITY];
    CHECK(call_function("setting", NULL, 0, &result, error) == 0);
    CHECK_TEXT(last_log, "gr\xC3\xBCn, empty, not set");
    CHECK(call_function("post", NULL, 0, &result, error) == 0 && result.as.boolean == 1);
    CHECK_TEXT(last_event, "closed=gr\xC3\xBCn");
    CHECK(last_event_size == 5);
    CHECK(call_function("profile", NULL, 0, &result, error) == 0 && last_profile == 4 + 100.0 + 4 + 0.5);
    CHECK(call_function("post_full", NULL, 0, &result, error) == 0 && result.as.boolean == 0);
    CHECK(call_function("platform", NULL, 0, &result, error) == 0 && result.type == N2_TYPE_NIL);
    platform_known = 1;
    CHECK(call_function("platform", NULL, 0, &result, error) == 0 && result.as.integer == N2_PLATFORM_ANDROID);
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

/* The component Reach asks for one group of functions by its number, checks the answers, and fails if one is wrong */
static void check_reach(int64_t what, const char *said, const char *expected_calls)
{
    object_component of = make("Reach");
    VALUE(of, "what").integer = what;
    calls[0] = '\0';
    CHECK(run(&of, of.type->description.on_update, 0.0) == 0);
    CHECK_TEXT(of.error, "");
    CHECK_TEXT(text_of(&of, "said"), said);
    CHECK_TEXT(calls, expected_calls);
    of.type->description.free_instance(of.instance, of.type->description.user);
}

static void check_world_classes(void)
{
    check_reach(1, "4 nobody has this one: the value or index cannot be used", "layer of 1: 3 0\nlayer of 1: 4 1\n");
    check_reach(2, "",
                "cast 3 0, flags 2, layers 6, from 1 2 3, way 0 0 -1, most 50\n"
                "cast 3 0, flags 1, layers 0, from 1 2 3, way 0 0 -1, most 0\n"
                "cast 3 1, flags 0, layers 0, from 1 2 3, way 0 0 -1, most 0, radius 0.5\n"
                "cast 3 3, flags 0, layers 0, from 1 2 3, way 0 0 -1, most 0, radius 0.25, end 1 4 3\n"
                "overlap 3 1, flags 0, layers 0, from 1 2 3, radius 2\n"
                "overlap 3 2, flags 0, layers 0, from 1 2 3, half 1 2 3, turn 0 0 0 1, angle 0\n"
                "overlap 3 2, flags 0, layers 2, from 1 2 3, half 1 2 3, turn 1 0 0 0, angle 0\n"
                "overlap 3 3, flags 0, layers 0, from 1 2 3, radius 0.25, end 1 4 3\n"
                "cast 3 0, flags 0, layers 0, from 1 2 3\n");
    check_reach(3, "",
                "cast 2 0, flags 0, layers 0, from 1 2 0, way 0 -1 0, most 5\n"
                "cast 2 0, flags 1, layers 0, from 1 2 0, way 0 -1 0, most 0\n"
                "cast 2 1, flags 0, layers 0, from 1 2 0, way 0 -1 0, most 0, radius 0.5\n"
                "cast 2 2, flags 0, layers 0, from 1 2 0, way 0 -1 0, most 0, half 1 2 0, turn 0 0 0 0, angle 0.75\n"
                "overlap 2 1, flags 2, layers 0, from 1 2 0, radius 2\n"
                "overlap 2 2, flags 0, layers 0, from 1 2 0, half 1 2 0, turn 0 0 0 0, angle 0.75\n");
    check_reach(4, "6 a push: the object has no such body (Rigidbody or Rigidbody2D)",
                "push 3 0: 1 2 3\npush 3 1: 4 5 6\nlinear velocity 3: 7 8 9\nangular velocity 3: 0 1 0\n"
                "push 2 0: 1 2 0\npush 2 1: 3 4 0\npush 2 2: 0 0 5\npush 2 3: 0 0 -6\n"
                "linear velocity 2: 7 8 0\nangular velocity 2: 0 0 9\n");
    joint[0].integer = 2;
    check_reach(5, "4 body: the field is of another kind than the type asked for", "");
    CHECK(joint[0].integer == 1 && joint[1].integer == 5 && joint[6].number[1] == 0.5);
    check_reach(6, "ComponentRef 6 GameObject 1", "");
    check_reach(7, "",
                "create 1, 0: 1 2 3, heat 30 5\ncreate 3, 0: 1 2 3, heat 30 5\ncreate 1\n"
                "res://fish.prefab: create 1\nres://fish.prefab: create 2, 0: 1 2 3, heat 30 5\n"
                "destroy 10 1\ndestroy 0 0\n");
    check_reach(8, "", "crowd 6: 100 1\ncrowd 6: 200\ncrowd 6: 20 at 1 2 3\ncrowd 6: clear\n");
    check_reach(9, "4 the entity component Unregistered is not registered", "");
}

/* ----- systems ----- */

static void check_entity_types(void)
{
    static const char *const names[] = {"degrees", "on", "count", "now", "two", "three", "four", "glow", "turn", "source", "skin"};
    static const uint32_t kinds[] = {N2_FIELD_FLOAT, N2_FIELD_BOOL, N2_FIELD_INT, N2_FIELD_INT, N2_FIELD_VECTOR2, N2_FIELD_VECTOR3,
                                     N2_FIELD_VECTOR4, N2_FIELD_COLOR, N2_FIELD_QUATERNION, N2_FIELD_ENTITY, N2_FIELD_ASSET_ID};
    static const uint32_t offsets[] = {offsetof(heat, degrees), offsetof(heat, on), offsetof(heat, count), offsetof(heat, now),
                                       offsetof(heat, two), offsetof(heat, three), offsetof(heat, four), offsetof(heat, glow),
                                       offsetof(heat, turn), offsetof(heat, source), offsetof(heat, skin)};
    CHECK(entity_component_count == 2);
    CHECK_TEXT(entity_components[0].name, "Heat");
    CHECK_TEXT(entity_components[1].name, "Frozen");
    const n2_entity_component *type = &entity_components[0].description;
    CHECK(type->size == sizeof(heat) && type->alignment == 4 && type->field_count == 11);
    for (uint32_t i = 0; i < 11; ++i)
    {
        CHECK_TEXT(entity_components[0].field_names[i], names[i]);
        CHECK(entity_components[0].fields[i].kind == kinds[i] && entity_components[0].fields[i].offset == offsets[i]);
    }
    const heat *defaults = &entity_components[0].defaults;
    CHECK(defaults->degrees == 20.0f && defaults->on == 1 && defaults->count == 5 && defaults->now == 1);
    CHECK(defaults->three[2] == 3.0f && defaults->turn[3] == 1.0f && defaults->source.generation == 0);
    CHECK(entity_components[1].description.size == 1 && entity_components[1].description.field_count == 0);

    CHECK(system_count == 2);
    CHECK_TEXT(systems[0].text, "Cool writes Heat reads Velocity without Frozen");
    CHECK_TEXT(systems[1].text, "Change reads Heat without other.Asleep");
    CHECK(systems[0].description.stage == N2_STAGE_FIXED && systems[0].description.order == 5 && systems[0].description.flags == 0);
    CHECK(systems[1].description.stage == N2_STAGE_FRAME && systems[1].description.order == 0);
    CHECK(systems[1].description.flags == N2_SYSTEM_SERIAL);

    n2_value result;
    char error[N2_PLUGIN_ERROR_CAPACITY];
    CHECK(call_function("entity_layout", NULL, 0, &result, error) == 0);
    CHECK_TEXT(error, "");
}

/* One worker's part: chunks of its own, as the engine's loop gives them out */
enum { SYSTEM_THREADS = 4, SYSTEM_ROUNDS = 50, CHUNK_SIZE = 256 };

typedef struct work
{
    uint32_t worker;
    int failed;
    n2_entity entities[CHUNK_SIZE];
    heat heats[CHUNK_SIZE];
    n2_velocity velocities[CHUNK_SIZE];
} work;

static void run_work(work *of)
{
    void *const columns[] = {of->heats, of->velocities};
    for (int round = 0; round < SYSTEM_ROUNDS; ++round)
    {
        char error[N2_PLUGIN_ERROR_CAPACITY] = "";
        n2_chunk chunk;
        memset(&chunk, 0, sizeof(chunk));
        chunk.struct_size = sizeof(chunk);
        chunk.count = CHUNK_SIZE;
        chunk.entities = of->entities;
        chunk.columns = columns;
        chunk.delta_time = 0.5;
        chunk.worker = of->worker;
        if (systems[0].description.update(systems[0].description.user, &chunk, error, sizeof(error)) != 0)
        {
            printf("worker %u: %s\n", (unsigned)of->worker, error);
            of->failed = 1;
            return;
        }
    }
}

#if defined(_WIN32)
static DWORD WINAPI work_thread(void *of)
{
    run_work(of);
    return 0;
}
#elif !defined(__EMSCRIPTEN__)
static void *work_thread(void *of)
{
    run_work(of);
    return NULL;
}
#endif

/* The engine's worker threads run a system beside its main thread. On the web there is only the main thread. */
static void check_threads(void)
{
    static work all[SYSTEM_THREADS];
    for (uint32_t worker = 0; worker < SYSTEM_THREADS; ++worker)
    {
        all[worker].worker = worker;
        for (uint32_t i = 0; i < CHUNK_SIZE; ++i)
        {
            const n2_entity entity = {worker * CHUNK_SIZE + i, 1};
            all[worker].entities[i] = entity;
            all[worker].heats[i] = entity_components[0].defaults;
            all[worker].velocities[i].x = (float)(i % 8 + worker);
        }
    }
#if defined(_WIN32)
    HANDLE threads[SYSTEM_THREADS];
    for (int i = 1; i < SYSTEM_THREADS; ++i)
    {
        threads[i] = CreateThread(NULL, 0, &work_thread, &all[i], 0, NULL);
        CHECK(threads[i] != NULL);
    }
    run_work(&all[0]);
    for (int i = 1; i < SYSTEM_THREADS; ++i)
    {
        WaitForSingleObject(threads[i], INFINITE);
        CloseHandle(threads[i]);
    }
#elif !defined(__EMSCRIPTEN__)
    pthread_t threads[SYSTEM_THREADS];
    for (int i = 1; i < SYSTEM_THREADS; ++i)
    {
        CHECK(pthread_create(&threads[i], NULL, &work_thread, &all[i]) == 0);
    }
    run_work(&all[0]);
    for (int i = 1; i < SYSTEM_THREADS; ++i)
    {
        pthread_join(threads[i], NULL);
    }
#else
    for (int i = 0; i < SYSTEM_THREADS; ++i)
    {
        run_work(&all[i]);
    }
#endif
    for (uint32_t worker = 0; worker < SYSTEM_THREADS; ++worker)
    {
        int cold = 0, wrong = all[worker].failed;
        for (uint32_t i = 0; i < CHUNK_SIZE; ++i)
        {
            cold += 20.0f - (float)(i % 8 + worker) * 0.5f * SYSTEM_ROUNDS < 0.0f;
        }
        for (uint32_t i = 0; i < CHUNK_SIZE; ++i)
        {
            const float degrees = 20.0f - (float)(i % 8 + worker) * 0.5f * SYSTEM_ROUNDS;
            wrong += all[worker].heats[i].degrees != degrees || all[worker].heats[i].count != (degrees < 0.0f ? cold : 5);
        }
        CHECK(wrong == 0);
    }
}

static int command_create(void *context, const n2_entity_value *values, uint32_t value_count, uint32_t count)
{
    CHECK(context == calls);
    note("create %u", (unsigned)count);
    note_values(values, value_count);
    return N2_OK;
}

static int command_destroy(void *context, n2_entity entity)
{
    CHECK(context == calls);
    note("destroy %u\n", (unsigned)entity.slot);
    return N2_OK;
}

static int command_set(void *context, n2_entity entity, n2_entity_type type, const void *value)
{
    CHECK(context == calls);
    note("set %u %u: %g\n", (unsigned)entity.slot, (unsigned)type, *(const float *)value);
    return entity.generation != 0 ? N2_OK : N2_BAD_VALUE;
}

static int command_remove(void *context, n2_entity entity, n2_entity_type type)
{
    CHECK(context == calls);
    note("remove %u %u\n", (unsigned)entity.slot, (unsigned)type);
    return N2_OK;
}

static const char *change(uint32_t slot)
{
    static const n2_entity_commands commands = {sizeof(n2_entity_commands), 0, &command_create, &command_destroy, &command_set,
                                                &command_remove};
    static char error[N2_PLUGIN_ERROR_CAPACITY];
    static heat heats[2];
    const n2_entity entities[] = {{slot, 1}, {slot + 50, 1}};
    void *const columns[] = {heats};
    n2_chunk chunk;
    memset(&chunk, 0, sizeof(chunk));
    chunk.struct_size = sizeof(chunk);
    chunk.count = 2;
    chunk.entities = entities;
    chunk.columns = columns;
    chunk.commands = &commands;
    chunk.commands_context = calls;
    calls[0] = error[0] = '\0';
    const int code = systems[1].description.update(systems[1].description.user, &chunk, error, sizeof(error));
    CHECK((code != 0) == (error[0] != '\0'));
    return error;
}

static void check_systems(void)
{
    static const char *const only_its_chunk = ": an entity system calls nothing of the engine but its Chunk";
    char expected[128];
    CHECK_TEXT(change(1), "");
    CHECK_TEXT(calls, "create 2, 0: 1 2 3, heat 20 5\nset 1 5: 1\nremove 1 100\ndestroy 51\n");
    CHECK_TEXT(change(2), "InvalidOperationException: a system's message");
    CHECK_TEXT(change(3), "the system Change does not write Velocity: EntitySystem.Writes says so");
    snprintf(expected, sizeof(expected), "the log%s", only_its_chunk);
    CHECK_TEXT(change(4), expected);
    snprintf(expected, sizeof(expected), "Position%s", only_its_chunk);
    CHECK_TEXT(change(5), expected);
    CHECK(strncmp(change(6), "the entity component Unregistered is not registered", 51) == 0);
    CHECK_TEXT(change(7), "Set: the value or index cannot be used");
    check_threads();
    /* The main thread, which ran systems too, may call the engine again */
    joint_active = 1;
    check_reach(6, "ComponentRef 6 GameObject 1", "");
}

/* What the plugin keeps beside its components */
static void check_plugin_state(void)
{
    char error[N2_PLUGIN_ERROR_CAPACITY] = "";
    n2_value argument, result;
    memset(&argument, 0, sizeof(argument));
    argument.type = N2_TYPE_INT;
    argument.as.integer = 77;
    CHECK(call_function("score", &argument, 1, &result, error) == 0);
    saved state;
    memset(&state, 0, sizeof(state));
    CHECK(state_hooks.save(state_hooks.user, &write_saved, &state, error, sizeof(error)) == 0);
    CHECK(state.size == 8 && state.bytes[0] == 77 && state.bytes[1] == 0);
    uint64_t expected = 14695981039346656037ull, hash = 0, other = 0; /* FNV-1a */
    for (int i = 0; i < 8; ++i)
    {
        expected = (expected ^ state.bytes[i]) * 1099511628211ull;
    }
    CHECK(state_hooks.hash(state_hooks.user, &hash, error, sizeof(error)) == 0 && hash == expected);

    argument.as.integer = 78;
    CHECK(call_function("score", &argument, 1, &result, error) == 0);
    CHECK(state_hooks.hash(state_hooks.user, &other, error, sizeof(error)) == 0 && other != hash);
    CHECK(state_hooks.load(state_hooks.user, state.bytes, state.size, error, sizeof(error)) == 0);
    CHECK(state_hooks.hash(state_hooks.user, &other, error, sizeof(error)) == 0 && other == hash);
    CHECK(state_hooks.load(state_hooks.user, state.bytes, 3, error, sizeof(error)) != 0);
    CHECK_TEXT(error, "the saved state is too short");
    CHECK(state_hooks.load(state_hooks.user, state.bytes, 9, error, sizeof(error)) != 0);
    CHECK_TEXT(error, "LoadState left bytes of the saved state unread");

    object_component hashed = make("Hashed");
    const n2_component *type = &hashed.type->description;
    CHECK(type->save_instance != NULL && type->hash_instance != NULL);
    CHECK(type->hash_instance(hashed.instance, type->user, &hash, error, sizeof(error)) == 0 && hash == 42);
    type->free_instance(hashed.instance, type->user);
}

#ifdef N2_HARNESS_LINKED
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
#if defined(N2_HARNESS_LINKED)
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
    world.find_component = &world_find_component;
    world.get_component_at = &world_get_component_at;
    world.get_component_type = &world_get_component_type;
    world.get_component_active = &world_get_component_active;
    world.set_component_active = &world_set_component_active;
    world.get_layer = &world_get_layer;
    world.set_layer = &world_set_layer;
    world.get_layer_mask = &world_get_layer_mask;
    world.push_body = &world_push_body;
    world.get_velocity = &world_get_velocity;
    world.set_velocity = &world_set_velocity;
    world.cast = &world_cast;
    world.overlap = &world_overlap;
    world.create_entities = &world_create_entities;
    world.spawn_entities = &world_spawn_entities;
    world.destroy_entity = &world_destroy_entity;
    world.get_entity_value = &world_get_entity_value;
    world.set_entity_value = &world_set_entity_value;
    world.count_entities = &world_count_entities;
    world.find_entities = &world_find_entities;
    world.find_entities_near = &world_find_entities_near;
    world.raycast_entities = &world_raycast_entities;
    world.find_asset = &world_find_asset;
    world.crowd_spawn = &world_crowd_spawn;
    world.crowd_clear = &world_crowd_clear;
    world.crowd_count = &world_crowd_count;
    world.crowd_set_value = &world_crowd_set_value;

    static n2_host host;
    host.struct_size = sizeof(host);
    host.abi = N2_PLUGIN_ABI;
    host.log = &host_log;
    host.register_function = &host_register_function;
    host.register_component = &host_register_component;
    host.register_state = &host_register_state;
    host.register_entity_component = &host_register_entity_component;
    host.register_system = &host_register_system;
    host.find_entity_type = &host_find_entity_type;
    host.get_setting = &host_get_setting;
    host.post_event = &host_post_event;
    host.get_platform = &host_get_platform;
    host.profile_name = &host_profile_name;
    host.profile_begin = &host_profile_begin;
    host.profile_end = &host_profile_end;
    host.profile_counter = &host_profile_counter;
    host.engine_features = N2_FEATURE_WORLD | N2_FEATURE_EVENTS | N2_FEATURE_FIELDS | N2_FEATURE_COMPONENT_STATE |
                           N2_FEATURE_ENGINE_COMPONENTS | N2_FEATURE_SPAWN | N2_FEATURE_PHYSICS | N2_FEATURE_INPUT |
                           N2_FEATURE_ENTITIES | N2_FEATURE_SETTINGS | N2_FEATURE_POST_EVENT | N2_FEATURE_PLATFORM |
                           N2_FEATURE_PROFILER;
    n2_plugin_info info;
    memset(&info, 0, sizeof(info));
    info.struct_size = sizeof(info);
    char error[N2_PLUGIN_ERROR_CAPACITY] = "";

    /* An engine older than what the binding needs, then one without a feature that a component's callbacks need, then one
     * without entities. All are refused, and the plugin starts all the same when it is asked again */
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
    host.engine_features &= ~(uint64_t)N2_FEATURE_ENTITIES;
    CHECK(init(&host, &info, error, sizeof(error)) != 0);
    CHECK_TEXT(error, "the engine has no entities, which Heat needs");
    host.engine_features |= N2_FEATURE_ENTITIES;
    component_count = function_count = 0;
    error[0] = '\0';
#if !defined(N2_HARNESS_LINKED)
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
    *entity_components[0].description.type = TYPE_HEAT;
    *entity_components[1].description.type = TYPE_FROZEN;

    check_layout();
    check_functions();
    check_host_functions();
    /* An older engine: its table may have anything in the place of these functions */
    host.engine_features &= ~(uint64_t)(N2_FEATURE_SETTINGS | N2_FEATURE_POST_EVENT | N2_FEATURE_PLATFORM);
    host.get_setting = NULL;
    host.post_event = NULL;
    host.get_platform = NULL;
    n2_value answer;
    CHECK(call_function("setting", NULL, 0, &answer, error) == 0);
    CHECK_TEXT(last_log, "not set, not set, not set");
    CHECK(call_function("post", NULL, 0, &answer, error) == 0 && answer.as.boolean == 0);
    CHECK(call_function("platform", NULL, 0, &answer, error) == 0 && answer.type == N2_TYPE_NIL);
    check_description();
    check_fields();
    check_exceptions();
    check_garbage();
    check_world();
    check_sample();
    check_state();
    check_world_classes();
    check_entity_types();
    check_systems();
    check_plugin_state();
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
