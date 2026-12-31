/*
 * The N2Engine native plugin interface (docs/scripting-lua.html#native-plugins, issue #480). C, and the only file a
 * plugin needs from the engine: a plugin links nothing of it.
 *
 * A plugin exports one function, written with N2_PLUGIN_ENTRY, and registers functions that Lua calls through
 * Plugins.Get(name), and component types that objects can have. Rules of the boundary:
 *   - Each side frees only what it allocated. Pointers given to a function are valid during that call only; a string
 *     handed to the host is copied before the host function returns.
 *   - No C++ exception and no longjmp may leave a plugin function.
 *   - The host calls a plugin on its main thread, and the host functions are for that thread only, but for n2_host.log and
 *     n2_host.post_event, which any thread may call. A plugin may use threads of its own. One that outlives the call it was
 *     started in may call those two functions and nothing else of the host, and it must cope with the end of the process.
 *   - A library stays loaded until the process ends.
 */
#ifndef N2PLUGIN_H
#define N2PLUGIN_H

#include <stddef.h>
#include <stdint.h>

/* Raised on an incompatible change of this header. The host refuses a plugin built for a higher number. */
#define N2_PLUGIN_ABI 1u

/* The room a function has for its error message, terminating zero included */
#define N2_PLUGIN_ERROR_CAPACITY 512u

/* The most arguments a plugin function receives */
#define N2_PLUGIN_MAX_ARGUMENTS 16u

#ifdef __cplusplus
extern "C" {
#endif

/* n2_value.type */
#define N2_TYPE_NIL 0u
#define N2_TYPE_BOOL 1u
#define N2_TYPE_INT 2u
#define N2_TYPE_NUMBER 3u
#define N2_TYPE_BUFFER 4u

/* n2_buffer.element */
#define N2_ELEMENT_F32 0u /* float */
#define N2_ELEMENT_F64 1u /* double */
#define N2_ELEMENT_I32 2u /* int32_t */
#define N2_ELEMENT_U8 3u  /* uint8_t */

/* A flat array a script made with Buffer.New: the plugin reads and writes the script's own memory, nothing is copied.
 * n2_buffer and n2_value have one layout for a given ABI number. */
typedef struct n2_buffer
{
    void *data;
    uint64_t count;   /* elements, not bytes */
    uint32_t element; /* N2_ELEMENT_* */
    uint32_t reserved;
} n2_buffer;

typedef struct n2_value
{
    uint32_t type; /* N2_TYPE_* */
    uint32_t reserved;
    union
    {
        int32_t boolean;
        int64_t integer;
        double number;
        n2_buffer buffer;
    } as;
} n2_value;

/*
 * A function Lua can call. `args` holds `argument_count` values. `result` starts as nil; the function may set it to a
 * boolean, an integer or a number. Returns 0, or any other value with a message in `error` (zero-terminated, at most
 * `error_capacity` bytes), which the script receives as a Lua error.
 */
typedef int (*n2_function)(void *user, const n2_value *args, uint32_t argument_count, n2_value *result, char *error,
                           uint32_t error_capacity);

/* n2_host.log levels */
#define N2_LOG_INFO 0
#define N2_LOG_WARN 1
#define N2_LOG_ERROR 2

/*
 * Components (docs/scripting-lua.html#native-components). A plugin describes a component type: its name, its fields and
 * its lifecycle callbacks, and registers it with n2_host.register_component. The engine adds it to objects as
 * "<plugin name>.<component name>", keeps the values of its fields, and saves, shows and replicates them as those of its
 * own components. The plugin reads and writes the values during a callback.
 */

/* n2_field.kind. The comment says which member of n2_field_value holds it. */
#define N2_FIELD_BOOL 1u       /* integer: 0 or 1 (any other value written is 1) */
#define N2_FIELD_INT 2u        /* integer */
#define N2_FIELD_FLOAT 3u      /* number[0] */
#define N2_FIELD_STRING 4u     /* text */
#define N2_FIELD_VECTOR2 5u    /* number: x, y */
#define N2_FIELD_VECTOR3 6u    /* number: x, y, z */
#define N2_FIELD_VECTOR4 7u    /* number: x, y, z, w */
#define N2_FIELD_QUATERNION 8u /* number: x, y, z, w */
#define N2_FIELD_COLOR 9u      /* number: r, g, b, a */
#define N2_FIELD_ENUM 10u      /* integer: the index of one of the field's options */

/* Kinds only n2_world.get_field and set_field know, for the fields of the engine's own components and of scripts: an
 * n2_field of a plugin's component cannot be of them. */
#define N2_FIELD_OBJECT 11u    /* integer: an n2_object, 0 for none */
#define N2_FIELD_COMPONENT 12u /* integer: an n2_component_handle, 0 for none */
#define N2_FIELD_ASSET 13u     /* text: the asset's UUID, empty for none; set_field takes its res:// path too */
#define N2_FIELD_JSON 14u      /* text: anything else (a list, a material, ...), as the JSON a scene saves for it */

/* n2_field.flags */
/* N2_FIELD_RANGE: INT and FLOAT. The inspector keeps the value within [minimum, maximum], and replication clamps it to
 * them (a value the editor sets or the network applies is clamped; a callback's writes and loaded data are not). A
 * replicated FLOAT with a range and no replication_step is sent as 16 bits across the range.
 * N2_FIELD_REPLICATED: a network server sends the value to its clients. A FLOAT holds a double but is sent at float
 * precision, and while it holds a value beyond a float's range it is not sent (a warning is logged once). */
#define N2_FIELD_RANGE 1u
#define N2_FIELD_REPLICATED 2u
#define N2_FIELD_READ_ONLY 4u  /* shown by the inspector, not editable there */
#define N2_FIELD_HIDDEN 8u     /* not shown by the inspector (still saved) */

/* n2_component.flags */
#define N2_COMPONENT_SINGLETON 1u /* at most one on an object */

/* Limits of a description */
#define N2_PLUGIN_MAX_COMPONENTS 256u /* of one plugin */
#define N2_PLUGIN_MAX_FIELDS 64u      /* of one component. An object replicates at most 64 fields (900 bytes) of all its
                                         components together: loading warns of a component that takes over half */
#define N2_PLUGIN_MAX_OPTIONS 256u    /* of an enum field; each at most 64 bytes */
#define N2_PLUGIN_MAX_TEXT 4096u      /* the most bytes a string field can hold */
#define N2_PLUGIN_DEFAULT_TEXT 256u   /* what a string field holds when its capacity is given as 0 */
#define N2_PLUGIN_MAX_TOOLTIP 1024u

/* A string field's value: UTF-8 of `length` bytes. In a callback `data` is the host's, `capacity` + 1 bytes of it: to
 * change the value, write at most `capacity` bytes there and set `length`. */
typedef struct n2_text
{
    char *data;
    uint32_t length;
    uint32_t capacity;
} n2_text;

/* One field's value. Which member holds it follows from the field's kind. Passed in arrays: the layout is fixed for an
 * ABI number. */
typedef union n2_field_value
{
    int64_t integer;
    double number[4];
    n2_text text;
} n2_field_value;

/*
 * One field of a component. Zero the struct and set what the field uses. The host steps through an array of them by
 * n2_component.field_size, so members can be appended.
 */
typedef struct n2_field
{
    const char *name; /* letters, digits and '_', not first a digit, at most 64; the key in the saved data. Not "uuid",
                         "isActive", "resourcePath", "scriptData" or "scriptUUID". */
    uint32_t kind;    /* N2_FIELD_* */
    uint32_t flags;   /* N2_FIELD_* flags */
    /* A new component's value. For a string, `data` and `length` are the text (data may be null when length is 0) and
     * `capacity` is the most bytes the field holds (0: N2_PLUGIN_DEFAULT_TEXT). A quaternion of all zeros is the
     * identity. */
    n2_field_value default_value;
    double minimum;          /* with N2_FIELD_RANGE */
    double maximum;          /* with N2_FIELD_RANGE */
    double replication_step; /* FLOAT and vectors: above 0, replicated as a whole number of these steps; else 0 */
    const char *const *options; /* ENUM: the names, as saved and shown; null for other kinds */
    uint32_t option_count;
    uint32_t reserved;       /* 0 */
    const char *tooltip;     /* may be null */
} n2_field;

/*
 * The world (docs/scripting-lua.html#native-world): what a component's callback may look at and change beyond its own
 * fields. Not part of the first ABI 1 headers: n2_component_call carries it only when its struct_size covers `world`.
 *
 * An object is named by a handle, an n2_object: a number, 0 meaning none. A handle stays usable across callbacks and is
 * checked on every use: once its object is destroyed (its teardown over) or its scene unloaded, every function given it
 * answers N2_GONE. A number is never handed out twice in a process. Handles are this process's own: never save, hash or
 * send one, nor put one in register_state's bytes.
 *
 * Each function returns N2_OK or one of the codes below, and writes its results only on N2_OK. They work only during a
 * component callback, on the thread that runs it; at another time they answer N2_NOT_NOW (logged once). None of them
 * runs a callback: set_active, set_component_active, set_parent and destroy take effect after the callback that asked
 * returns, and a new object's or component's callbacks begin with the scene's next attach pass.
 */
typedef uint64_t n2_object;

/* A component, a plugin's or the engine's, named the same way: a number, 0 meaning none, never reused */
typedef uint64_t n2_component_handle;

/* What an n2_world function returns */
#define N2_OK 0
#define N2_GONE 1         /* the object (or component) is gone, its scene unloaded, or the handle is 0 or never given */
#define N2_NO_TRANSFORM 2 /* the object has no transform (GameObject::HasPositionable) */
#define N2_NO_FIELD 3     /* the component's type has no field of that name */
#define N2_BAD_VALUE 4    /* a null pointer, a number that is not finite or beyond a float, an index out of range, ... */
#define N2_NOT_NOW 5      /* not during a component callback, or not on its thread */
#define N2_NO_BODY 6      /* the object has no Rigidbody (or no Rigidbody2D, for the 2D functions) */
#define N2_NO_ACTION 7    /* no input action of that name, no such map, or no window */
#define N2_REFUSED 8      /* the engine would not do it, and logged why (each reason once) */

/* The space of a transform function's values */
#define N2_SPACE_LOCAL 0u /* relative to the parent's transform (the world's for a root object) */
#define N2_SPACE_WORLD 1u

/* The longest name or tag a find function takes, in bytes */
#define N2_WORLD_MAX_NAME 4096u

/* ----- Physics (docs/scripting-lua.html#native-physics) ----- */

/* Which physics world a function means: the 3D one (Rigidbody, BoxCollider, ...) or the 2D one (Rigidbody2D, ...), whose
 * vectors use x and y and whose rotations are about z */
#define N2_PHYSICS_2D 2u
#define N2_PHYSICS_3D 3u

/* push_body: what the vector is */
#define N2_PUSH_FORCE 0u           /* over the next step: for a push that lasts, called every on_fixed_update */
#define N2_PUSH_IMPULSE 1u         /* at once: a jump, a hit */
#define N2_PUSH_TORQUE 2u          /* 2D only: z turns the body, over the next step */
#define N2_PUSH_ANGULAR_IMPULSE 3u /* 2D only: z turns the body, at once */

/* n2_query.shape */
#define N2_SHAPE_RAY 0u     /* cast only */
#define N2_SHAPE_SPHERE 1u  /* radius; a circle in 2D */
#define N2_SHAPE_BOX 2u     /* half_extents, with rotation (3D) or angle (2D). 3D: overlap only */
#define N2_SHAPE_CAPSULE 3u /* origin and end are the centres of its two round ends; radius. 3D only */

/* n2_query.flags */
#define N2_QUERY_ALL 1u             /* cast: every collider along the ray, nearest first, not just the nearest. Rays only */
#define N2_QUERY_IGNORE_TRIGGERS 2u /* go through trigger colliders. Not for a 3D sphere's cast */

/* What cast and overlap look for. Zero it, then set struct_size, hit_size, dimensions and what the shape uses. */
typedef struct n2_query
{
    uint32_t struct_size; /* sizeof(n2_query) */
    uint32_t hit_size;    /* sizeof(n2_hit): how far apart the caller's hits are */
    uint32_t dimensions;  /* N2_PHYSICS_3D or N2_PHYSICS_2D */
    uint32_t shape;       /* N2_SHAPE_* */
    uint32_t flags;       /* N2_QUERY_* */
    uint32_t layer_mask;  /* the layers it can hit, a bit each (get_layer_mask); 0: every layer but Ignore Raycast */
    double origin[3];     /* the ray's start, or the shape's centre, in world space */
    double direction[3];  /* cast: need not be of length 1; one of length zero hits nothing */
    double max_distance;  /* cast: 0 for no limit */
    double radius;        /* SPHERE and CAPSULE */
    double end[3];        /* CAPSULE */
    double half_extents[3]; /* BOX */
    double rotation[4];   /* a 3D BOX's: x, y, z, w; all zero for none */
    double angle;         /* a 2D BOX's: radians, counter-clockwise */
} n2_query;

/* One collider found. An overlap sets the object and the collider only. */
typedef struct n2_hit
{
    n2_object object;             /* the collider's object */
    n2_component_handle collider; /* the collider itself, for get_field */
    double point[3];              /* where it was hit, in world space */
    double normal[3];             /* the surface's direction there */
    double distance;              /* from the start; 0 for a start inside the collider */
} n2_hit;

/* ----- Input (docs/scripting-lua.html#native-input) ----- */

/* n2_action.phase, as a script's ActionPhase */
#define N2_PHASE_WAITING 0u
#define N2_PHASE_STARTED 1u
#define N2_PHASE_PERFORMED 2u
#define N2_PHASE_CANCELLED 3u

/* n2_action.flags */
#define N2_ACTION_STARTED 1u   /* it began this frame (a button went down) */
#define N2_ACTION_PERFORMED 2u /* it is in effect after its first frame */
#define N2_ACTION_ENDED 4u     /* it ended this frame (a button went up); not when its map was disabled or switched */
#define N2_ACTION_ACTIVE 8u    /* it is in effect: STARTED or PERFORMED (a button is held) */

/* A named action's state this frame. The caller sets struct_size to sizeof(n2_action). */
typedef struct n2_action
{
    uint32_t struct_size;
    uint32_t phase; /* N2_PHASE_* */
    uint32_t flags; /* N2_ACTION_* */
    int32_t pressed; /* 1 when the value is anything but zero: a script's GetBoolValue */
    double number;  /* the value as one number: 0 or 1, an axis, or a stick's length: GetFloatValue */
    double x, y;    /* the value as two: a stick, or the number in x: GetVector2Value */
} n2_action;

/*
 * ----- Entities (docs/entities.html#plugins; N2_FEATURE_ENTITIES) -----
 *
 * Many simple things beside a scene's objects: an entity is a handle and a set of plain structs, which lie in arrays that
 * systems walk on several threads. A plugin describes structs of its own (n2_host.register_entity_component) and systems
 * (register_system), and its components make, read and count entities through n2_world.
 */

/* An entity's handle; a generation of 0 is none. Like an object's it is never given out twice, and it is refused once the
 * entity is gone. It belongs to one scene, and may be a field of an entity component. */
typedef struct n2_entity
{
    uint32_t slot;
    uint32_t generation;
} n2_entity;

/* An entity component type in this process: from n2_host.find_entity_type or n2_entity_component.type. Never save one. */
typedef uint32_t n2_entity_type;
#define N2_NO_ENTITY_TYPE 0xFFFFFFFFu

/* The engine's entity component types, as they lie in memory, by the names "Position", "Rotation", "Scale", "Velocity",
 * "Lifetime", "Tint", "Parent", "Look", "Sprite", "Networked", "Body", "BodyShape", "Steering", "Seek" and "Flee" (find_entity_type
 * says whether the engine has it) */
typedef struct n2_position
{
    float x, y, z; /* in the world, also with a parent */
} n2_position;
typedef struct n2_rotation
{
    float x, y, z, w;
} n2_rotation;
typedef struct n2_scale
{
    float x, y, z;
} n2_scale;
typedef struct n2_velocity
{
    float x, y, z; /* units a second: the engine's MoveSystem adds it to the position each fixed tick, or to the one in n2_parent */
} n2_velocity;
typedef struct n2_lifetime
{
    float seconds; /* the engine's LifetimeSystem counts it down and destroys the entity at 0 */
} n2_lifetime;
typedef struct n2_tint
{
    float r, g, b, a; /* a Crowd multiplies its colour by it */
} n2_tint;
/* The entity follows another: each fixed tick the engine writes its position, rotation and scale from these, which are
 * relative to the parent, and destroys it when the parent is gone. Without a parent (zeros) they are in the world. */
typedef struct n2_parent
{
    n2_entity entity;
    n2_position position;
    n2_rotation rotation;
    n2_scale scale;
} n2_parent;
/* An asset by its UUID, zeros for none: n2_world.find_asset gives it */
typedef struct n2_asset_id
{
    uint8_t bytes[16];
} n2_asset_id;
/* The entity is drawn as this mesh, at its position, rotation and scale. A material of zeros is drawn lit white. */
typedef struct n2_look
{
    n2_asset_id mesh;
    n2_asset_id materials[4]; /* of the mesh's first four submeshes */
} n2_look;
/* The entity is drawn as a flat picture in its x, y plane, in its tint: an image, or zeros for a plain shape */
typedef struct n2_sprite
{
    n2_asset_id texture;
    float size[2];          /* 1, 1 */
    float pivot[2];         /* 0.5, 0.5: where the entity's position is within the size */
    float region_offset[2]; /* the part of the texture shown, in uv with v up: its lower left corner */
    float region_size[2];   /* 1, 1 */
    int32_t sorting_order;  /* lower draws first */
    uint8_t flip_x;
    uint8_t flip_y;
    uint8_t additive; /* 1: added to what is behind it, for glows */
    uint8_t circle;   /* 1: a circle of that size instead of a rectangle */
} n2_sprite;
/* In a session of a server and clients, the server sends the entity to the clients, which get those from it alone */
typedef struct n2_networked
{
    int32_t id;     /* the same number on every machine; the server gives it. 0 until then */
    float radius;   /* 0: every client has it. Else those whose observer is this near. */
    float priority; /* 1: how much sooner than others it goes when not everything fits */
    int32_t jump;   /* change it when you put the entity somewhere else, and clients do not show it gliding there */
} n2_networked;

/* How much room the entity takes up: a ball around its position. Those that steer keep off it, and find_entities_near and
 * raycast_entities go by it. */
typedef struct n2_body
{
    float radius; /* 0.5 */
} n2_body;
#define N2_BODY_BOX 0
#define N2_BODY_CAPSULE 1 /* standing along its own y axis */
/* What the entity is for find_entities_near and raycast_entities instead of the ball: a box or a capsule. It turns with the
 * entity's rotation; its scale does not count. Those that steer go by n2_body alone. */
typedef struct n2_body_shape
{
    int32_t kind;          /* N2_BODY_BOX */
    float half_extents[3]; /* 0.5, 0.5, 0.5: of a box, from its middle to its sides */
    float radius;          /* 0.5: of a capsule */
    float height;          /* 2: of a capsule, with its round ends */
    float offset[3];       /* of its middle from the entity's position, turned with it */
} n2_body_shape;
#define N2_STEER_GROUND 0  /* in x and z */
#define N2_STEER_PICTURE 1 /* in x and y, for 2D games */
#define N2_STEER_SPACE 2   /* in all three; it does not look ahead there */
/* The engine sets the entity's velocity each fixed tick, to where n2_seek and n2_flee want it and past the others */
typedef struct n2_steering
{
    float speed;        /* 3.5: the most, in units a second */
    float acceleration; /* 20: units a second, a second; 0: at once */
    float spacing;      /* 0.25: how much room it likes between its body and another */
    float look_ahead;   /* 1: it goes round whom it would run into within so many seconds; 0: it does not */
    float turn_speed;   /* 0: degrees a second its rotation turns to where it goes */
    int32_t plane;      /* N2_STEER_* */
} n2_steering;
typedef struct n2_seek
{
    float target[3];
    n2_entity entity;        /* when it is alive, the engine sets `target` to where it is */
    float slowing_distance;  /* 1: it slows down from this far */
    float stopping_distance; /* 0.1: and stands from this far */
} n2_seek;
typedef struct n2_flee
{
    float from[3];
    n2_entity entity; /* as in n2_seek, for `from` */
    float distance;   /* 10: farther away than this it does not mind */
} n2_flee;

/* What find_entities_near found */
typedef struct n2_near_entity
{
    n2_entity entity;
    float distance; /* to its edge; below 0 for a point inside it */
} n2_near_entity;

/* A component and its value, for a new entity: `value` has the type's bytes, or null for its defaults */
typedef struct n2_entity_value
{
    n2_entity_type type;
    uint32_t reserved;
    const void *value;
} n2_entity_value;

/* The kind of a field that names an entity (n2_entity). Entity component fields only. */
#define N2_FIELD_ENTITY 15u
/* The kind of a field that names an asset (n2_asset_id). Entity component fields only: N2_FIELD_ASSET is text. */
#define N2_FIELD_ASSET_ID 16u

typedef struct n2_entity_field
{
    const char *name;
    /* N2_FIELD_BOOL (one byte), INT (int32_t), FLOAT, VECTOR2, VECTOR3, VECTOR4, QUATERNION, COLOR (floats, not doubles, in
     * the order of their letters), ENTITY or ASSET_ID */
    uint32_t kind;
    uint32_t offset; /* in the struct */
} n2_entity_field;

/* An entity component type: a plain struct, which is copied as bytes and forgotten. The fields are what scripts and the
 * tools see of it; bytes that none covers are zero in a new one. */
typedef struct n2_entity_component
{
    uint32_t struct_size; /* sizeof(n2_entity_component) */
    uint32_t field_size;  /* sizeof(n2_entity_field) */
    const char *name;     /* letters, digits and '_': the type is "<plugin>.<name>" */
    uint32_t size;        /* at most 1024 */
    uint32_t alignment;   /* 1, 2, 4, 8 or 16 */
    const n2_entity_field *fields;
    uint32_t field_count;
    uint32_t reserved;
    const void *defaults; /* `size` bytes, or null for zeros */
    n2_entity_type *type; /* kept: the type is written here when the plugin has loaded. May be null */
} n2_entity_component;

/* Changes a system asks for. They are made when it has finished with every chunk, chunk by chunk and in the order asked,
 * so they come out the same however many threads ran it. A change to an entity that is gone by then does nothing. Each
 * returns N2_OK, or N2_BAD_VALUE for an unknown type or a null pointer. */
typedef struct n2_entity_commands
{
    uint32_t struct_size;
    uint32_t reserved;
    int (*create)(void *context, const n2_entity_value *values, uint32_t value_count, uint32_t count);
    int (*destroy)(void *context, n2_entity entity);
    /* Adds the component, or sets the one there is; a null value is the defaults */
    int (*set)(void *context, n2_entity entity, n2_entity_type type, const void *value);
    int (*remove)(void *context, n2_entity entity, n2_entity_type type);
} n2_entity_commands;

/* What a system gets: some of the entities that have what it named, their data in arrays. Valid during the call only. */
typedef struct n2_chunk
{
    uint32_t struct_size;
    uint32_t count;            /* how long each array is */
    const n2_entity *entities; /* the handles */
    void *const *columns;      /* one array per component: those of n2_system.writes, then those of n2_system.reads */
    double delta_time;
    uint32_t worker; /* which thread, for scratch memory: it differs from run to run, so no result may depend on it */
    uint32_t reserved;
    const n2_entity_commands *commands;
    void *commands_context; /* pass it to the functions of `commands` */
} n2_chunk;

/*
 * Called for each chunk, SEVERAL AT ONCE ON DIFFERENT THREADS. It may touch the chunk's arrays, its commands, and data that
 * nobody writes meanwhile. It calls no other function of the engine: not n2_world's, not the host's. With N2_SYSTEM_SERIAL
 * the chunks come one after another on the main thread, and the same holds. Non-zero, with a message in `error`, is a
 * failure: it is logged (each message once), what the system asked for through commands is dropped, and the frame goes on.
 */
typedef int (*n2_system_function)(void *user, const n2_chunk *chunk, char *error, uint32_t error_capacity);

/* When a system runs */
#define N2_STAGE_FIXED 0u /* every fixed tick, after on_fixed_update and before the physics step: what the game depends on */
#define N2_STAGE_FRAME 1u /* every frame, after on_late_update and before drawing: what is only seen */

#define N2_SYSTEM_SERIAL 1u /* n2_system.flags: one chunk after another, on the main thread */

/* Component types are named as "Position" (the engine's, or this plugin's own when it has one of that name) or
 * "<plugin>.<name>". A system naming one that is not there when a scene first has entities is left out, with an error. */
typedef struct n2_system
{
    uint32_t struct_size; /* sizeof(n2_system) */
    uint32_t flags;       /* N2_SYSTEM_* */
    const char *name;     /* letters, digits and '_': the system is "<plugin>.<name>" */
    uint32_t stage;       /* N2_STAGE_* */
    int32_t order;        /* lowest first within a stage; the engine's own have 1000 */
    const char *const *writes;
    const char *const *reads;
    const char *const *without; /* entities that have one of these are left out */
    uint32_t write_count;
    uint32_t read_count;
    uint32_t without_count;
    uint32_t reserved;
    n2_system_function update;
    void *user;
} n2_system;

/* The most entity component types and the most systems one plugin may register, and the most components a system names */
#define N2_PLUGIN_MAX_ENTITY_TYPES 256u
#define N2_PLUGIN_MAX_SYSTEMS 256u
#define N2_SYSTEM_MAX_COMPONENTS 64u

/* Functions are only appended to n2_world: call one that a later header added only when world->struct_size covers it */
typedef struct n2_world
{
    uint32_t struct_size;
    uint32_t reserved;
    void *context; /* pass it back to the functions below */

    /* ----- Objects ----- */

    /* The object's name or tag, UTF-8. Writes at most `capacity` - 1 bytes and a terminating zero into `buffer` (nothing
     * when `capacity` is 0, and `buffer` may then be null), and the whole length in bytes into `length` unless it is null:
     * the text was cut when *length >= capacity. */
    int (*get_name)(void *context, n2_object object, char *buffer, uint32_t capacity, uint32_t *length);
    int (*get_tag)(void *context, n2_object object, char *buffer, uint32_t capacity, uint32_t *length);
    /* The object's own active flag, and whether it is active in the hierarchy (its parents too); either may be null */
    int (*get_active)(void *context, n2_object object, int32_t *self, int32_t *in_hierarchy);
    /* Sets the object's own active flag (0 or not) after the callback returns: get_active answers the old value until
     * then. Several of them take effect in the order they were made. */
    int (*set_active)(void *context, n2_object object, int32_t active);
    /* 0 for a root object */
    int (*get_parent)(void *context, n2_object object, n2_object *parent);
    int (*get_child_count)(void *context, n2_object object, uint32_t *count);
    /* N2_BAD_VALUE for an index past the last child */
    int (*get_child)(void *context, n2_object object, uint32_t index, n2_object *child);
    /* A child named exactly `name`: the first such child, or with `recursive` non-zero, failing that, the first found in
     * each child's descendants in turn (a script's FindChild and FindChildRecursive); 0 when none is */
    int (*find_child)(void *context, n2_object object, const char *name, int32_t recursive, n2_object *child);
    /* The first object of `in_scene_of`'s scene named `name`, or tagged `tag`; 0 when none is, or when that object is in
     * no scene */
    int (*find_object)(void *context, n2_object in_scene_of, const char *name, n2_object *found);
    int (*find_object_with_tag)(void *context, n2_object in_scene_of, const char *tag, n2_object *found);
    /* Destroys the object and its children as a script's GameObject:Destroy does: at the end of the frame, with its
     * components' on_disable and on_destroy. Destroying one already being destroyed does nothing. An object in no scene
     * is gone at once (its components never attached), so its handle answers N2_GONE from then on. */
    int (*destroy)(void *context, n2_object object);

    /* ----- Transforms: N2_NO_TRANSFORM for an object without one ----- */

    /* x, y, z in `space` (N2_SPACE_*) */
    int (*get_position)(void *context, n2_object object, uint32_t space, double *xyz);
    int (*set_position)(void *context, n2_object object, uint32_t space, const double *xyz);
    /* A quaternion x, y, z, w. A rotation set is normalised; one of length zero (or below 1e-30) is refused. */
    int (*get_rotation)(void *context, n2_object object, uint32_t space, double *xyzw);
    int (*set_rotation)(void *context, n2_object object, uint32_t space, const double *xyzw);
    /* x, y, z. The world scale is the one a script's Positionable:GetScale and SetScale use: per axis, with no shear, and
     * a world scale set under a parent with a zero axis keeps the local value on that axis. */
    int (*get_scale)(void *context, n2_object object, uint32_t space, double *xyz);
    int (*set_scale)(void *context, n2_object object, uint32_t space, const double *xyz);

    /* ----- Fields of plugin components (docs/scripting-lua.html#native-fields). Appended after the first n2_world:
     * call them only when world->struct_size covers them, or check N2_FEATURE_FIELDS. ----- */

    /* The first component of type `type_name` on the object, or 0 when it has none: "<plugin>.<component>" for this
     * plugin's or another's, and from an engine with N2_FEATURE_ENGINE_COMPONENTS the engine's own by the name a scene saves
     * ("Rigidbody", "Light", "LuaComponent", ...). A component whose plugin is not loaded is not found. The handle is
     * checked as an object's is: N2_GONE once the component is removed or its object is gone. */
    int (*find_component)(void *context, n2_object object, const char *type_name, n2_component_handle *found);
    /* The field's value, in the member its kind uses (n2_field.kind), and its kind into `kind` unless it is null. For a
     * string the caller gives the room: value->text.data and value->text.capacity; at most capacity bytes are copied, and
     * NO terminating zero is added (unlike get_name) and text.length is the whole length, so the text was cut when length > capacity. With
     * a capacity of 0 only the length is written. During the component's own callback the value is the one it had when
     * the callback began: the callback has its fields in call->fields. N2_NO_FIELD for a name the type does not have. */
    int (*get_field)(void *context, n2_component_handle component, const char *field, uint32_t *kind,
                     n2_field_value *value);
    /* Sets the field as the editor does: a value outside a range is clamped to it, and a read-only field
     * (N2_FIELD_READ_ONLY) or a value the field cannot take (not finite, beyond a float, a string over its capacity or
     * not UTF-8, an index outside the options, a quaternion of length zero) is N2_BAD_VALUE, setting nothing. A string is text.data and text.length. N2_NOT_NOW for a component
     * whose own callback runs (the calling one among them: its fields are written back when the callback returns; write
     * call->fields instead). N2_NO_FIELD for a name the type does not have. */
    int (*set_field)(void *context, n2_component_handle component, const char *field, const n2_field_value *value);

    /* ----- Any component (docs/scripting-lua.html#native-engine-components). Everything from here to the end of the table
     * came with N2_FEATURE_ENGINE_COMPONENTS, N2_FEATURE_SPAWN, N2_FEATURE_PHYSICS and N2_FEATURE_INPUT, in one engine
     * version: check the bits, or that world->struct_size covers a function. -----
     *
     * With them get_field and set_field take the engine's components too. A field is named as in a scene file, and its
     * first '_' may be left out ("mass" is a Rigidbody's "_mass"); a LuaComponent's are its script's fields. */

    /* The object's components in their order: N2_BAD_VALUE for an index past the last. One whose plugin is not loaded is 0. */
    int (*get_component_at)(void *context, n2_object object, uint32_t index, n2_component_handle *component);
    /* The component's type name, copied as get_name copies */
    int (*get_component_type)(void *context, n2_component_handle component, char *buffer, uint32_t capacity,
                              uint32_t *length);
    int (*get_component_object)(void *context, n2_component_handle component, n2_object *object);
    /* The component's own active flag (its "enabled"); setting it takes effect as set_active does, but calls no
     * on_enable or on_disable: those follow the object */
    int (*get_component_active)(void *context, n2_component_handle component, int32_t *active);
    int (*set_component_active)(void *context, n2_component_handle component, int32_t active);
    /* The name of an ENUM field's option, copied as get_name copies: N2_BAD_VALUE for an index past the last option or a
     * field of another kind */
    int (*get_field_option)(void *context, n2_component_handle component, const char *field, uint32_t index, char *buffer,
                            uint32_t capacity, uint32_t *length);
    /* Adds a component by its type name, the engine's or a plugin's. It attaches with the scene's next attach pass, so its
     * fields can be set first and none of its callbacks runs now. N2_REFUSED: no such type, a second one of a type an object
     * can have once, or a NetworkObject. */
    int (*add_component)(void *context, n2_object object, const char *type_name, n2_component_handle *added);

    /* ----- Making objects (docs/scripting-lua.html#native-spawn; N2_FEATURE_SPAWN) ----- */

    /* A new object with a transform, named `name`: the last child of `parent`, or with a parent of 0 a root of
     * `in_scene_of`'s scene. It is there at once, at the parent's place (or the origin). */
    int (*create_object)(void *context, n2_object in_scene_of, n2_object parent, const char *name, n2_object *created);
    /* A copy of a prefab, by its res:// path or its UUID, placed likewise; `created` is its root. `position` (x, y, z) and
     * `rotation` (x, y, z, w) are world values, and null keeps the prefab's own. Its components attach with the scene's
     * next attach pass; its scripts are loaded now. N2_REFUSED as a script's Prefab.Instantiate fails: no such prefab, over
     * 10,000 objects, too deep, or a NetworkObject in it during a network session. */
    int (*instantiate_prefab)(void *context, n2_object in_scene_of, n2_object parent, const char *prefab,
                              const double *position, const double *rotation, n2_object *created);
    /* Moves the object under `parent` (0: makes it a root), when the callback returns, as set_active. With `keep_world`
     * non-zero it stays where it is in the world, else its local transform is kept. N2_BAD_VALUE for itself or one of its
     * descendants, and for a hierarchy that would be too deep. */
    int (*set_parent)(void *context, n2_object object, n2_object parent, int32_t keep_world);
    int (*set_name)(void *context, n2_object object, const char *name);
    int (*set_tag)(void *context, n2_object object, const char *tag);
    /* A layer is 0 to 31; with `recursive` non-zero its descendants' too */
    int (*get_layer)(void *context, n2_object object, int32_t *layer);
    int (*set_layer)(void *context, n2_object object, int32_t layer, int32_t recursive);

    /* ----- Physics (docs/scripting-lua.html#native-physics; N2_FEATURE_PHYSICS). `dimensions` is N2_PHYSICS_3D or
     * N2_PHYSICS_2D. A body that is not dynamic is not moved by these. One that has not attached yet (added in this
     * frame) keeps a velocity set on it and starts with it; a push does nothing to it. ----- */

    /* N2_NO_BODY for an object without one; `push` is N2_PUSH_*, with x, y, z (2D: x, y, and z for a turn) */
    int (*push_body)(void *context, n2_object object, uint32_t dimensions, uint32_t push, const double *xyz);
    /* Units and radians a second, in world space; either may be null. In 2D the angular one is about z. */
    int (*get_velocity)(void *context, n2_object object, uint32_t dimensions, double *linear, double *angular);
    int (*set_velocity)(void *context, n2_object object, uint32_t dimensions, const double *linear, const double *angular);
    /* Moves a ray or a shape through the loaded scene. `found` is 1 or 0, or with N2_QUERY_ALL how many it hit; at most
     * `capacity` are written to `hits`, which may be null when it is 0. N2_BAD_VALUE for a combination not offered. */
    int (*cast)(void *context, const n2_query *query, n2_hit *hits, uint32_t capacity, uint32_t *found);
    /* Every collider that touches a shape, each once; `found` may be more than `capacity` */
    int (*overlap)(void *context, const n2_query *query, n2_hit *hits, uint32_t capacity, uint32_t *found);
    /* The bit of a layer by its name, to be or-ed into n2_query.layer_mask: N2_BAD_VALUE for a name no layer has */
    int (*get_layer_mask)(void *context, const char *name, uint32_t *mask);

    /* ----- Input (docs/scripting-lua.html#native-input; N2_FEATURE_INPUT) ----- */

    /* An action of the map named `map`, or of the current map when it is null. N2_NO_ACTION when there is none. It is this
     * machine's input: in a network game, only the player's own object may read it. */
    int (*get_action)(void *context, const char *map, const char *action, n2_action *state);

    /* ----- Entities (docs/entities.html#plugins; N2_FEATURE_ENTITIES), those of `in_scene_of`'s scene. They change at
     * once. N2_BAD_VALUE for an object in no scene, an unknown type and a null pointer. ----- */

    /* Makes `count` alike; `created` has room for as many handles, or is null. With a "Parent" they are placed at once, here
     * and in set_entity_value: N2_GONE when the parent is gone, N2_BAD_VALUE for a circle of parents. */
    int (*create_entities)(void *context, n2_object in_scene_of, const n2_entity_value *values, uint32_t value_count,
                           uint32_t count, n2_entity *created);
    /* N2_GONE for one that is gone, here and below */
    int (*destroy_entity)(void *context, n2_object in_scene_of, n2_entity entity);
    /* Copies the component into `value`, which has the type's size; N2_NO_FIELD when the entity has none */
    int (*get_entity_value)(void *context, n2_object in_scene_of, n2_entity entity, n2_entity_type type, void *value);
    /* Adds the component, or sets the one there is; a null value is the defaults */
    int (*set_entity_value)(void *context, n2_object in_scene_of, n2_entity entity, n2_entity_type type, const void *value);
    int (*remove_entity_value)(void *context, n2_object in_scene_of, n2_entity entity, n2_entity_type type);
    /* How many have all of `types` (none: how many there are) */
    int (*count_entities)(void *context, n2_object in_scene_of, const n2_entity_type *types, uint32_t type_count,
                          uint64_t *count);

    /* A Crowd component's own entities. N2_BAD_VALUE for a component of another type. crowd_spawn makes `count`, or fewer
     * when the crowd is full, around `position` (null: around its object), and says how many in `spawned` (may be null). */
    int (*crowd_spawn)(void *context, n2_component_handle crowd, uint32_t count, const double *position, uint32_t *spawned);
    int (*crowd_clear)(void *context, n2_component_handle crowd);
    int (*crowd_count)(void *context, n2_component_handle crowd, uint64_t *count);
    /* What those spawned from now on start with, as Crowd::SetComponent; a null value is the defaults */
    int (*crowd_set_value)(void *context, n2_component_handle crowd, n2_entity_type type, const void *value);

    /* The asset that `text` names, which is loaded: a res:// path, the name of a built-in mesh ("Cube", "Sphere", "Quad"), or
     * "" for none. N2_GONE when there is no such asset. Comes with N2_FEATURE_ENTITIES. */
    int (*find_asset)(void *context, const char *text, n2_asset_id *asset);
    /* The entities that have all of `types` (one at least): the first `capacity` of them go into `entities`, which may be null
     * with a capacity of 0, and how many there are into `count`. In the store's order. Comes with N2_FEATURE_ENTITIES. */
    int (*find_entities)(void *context, n2_object in_scene_of, const n2_entity_type *types, uint32_t type_count,
                         n2_entity *entities, uint64_t capacity, uint64_t *count);
    /* A prefab's objects as entities, `count` times: the root, with `values` in the place of its own, and all that is under it.
     * `prefab` is a res:// path or a UUID; `created` has room for the `count` roots, or is null. N2_GONE and N2_BAD_VALUE as
     * create_entities; N2_REFUSED, with the reason in the log, for a prefab that is not there or has a NetworkObject. */
    int (*spawn_entities)(void *context, n2_object in_scene_of, const char *prefab, const n2_entity_value *values,
                          uint32_t value_count, uint32_t count, n2_entity *created);
    /* The entities within `radius` of a point that have all of `types` (none: any), the nearest first: by its edge for one with
     * a body, else by its position. The first `capacity` go into `found`, and how many there are into `count`. The nearest one
     * alone is a capacity of 1. Comes with N2_FEATURE_ENTITIES. */
    int (*find_entities_near)(void *context, n2_object in_scene_of, const double point[3], double radius,
                              const n2_entity_type *types, uint32_t type_count, n2_near_entity *found, uint64_t capacity,
                              uint64_t *count);
    /* The first entity with a body that a ray meets, how far it is and where; an `entity` of generation 0 when there is none.
     * One that the ray starts in is not met. `distance` and `point` may be null. Comes with N2_FEATURE_ENTITIES. */
    int (*raycast_entities)(void *context, n2_object in_scene_of, const double from[3], const double direction[3],
                            double max_distance, const n2_entity_type *types, uint32_t type_count, n2_entity *entity,
                            double *distance, double point[3]);
} n2_world;

/* What a callback gets. Valid during the call only. */
typedef struct n2_component_call
{
    uint32_t struct_size;
    uint32_t field_count;
    n2_field_value *fields; /* in the order they were declared; read and write */
    void *user;             /* n2_component.user */
    double delta_time;      /* seconds, in on_update, on_fixed_update and on_late_update; else 0 */

    /* ----- Appended after ABI 1's first fields: read them only when struct_size covers them, that is when
     * struct_size >= offsetof(n2_component_call, world) + sizeof(call->world). An older engine's call ends above. ----- */

    n2_object self;         /* the component's object */
    const n2_world *world;  /* the world table; the pointer stays valid until the process ends */
} n2_component_call;

/*
 * A lifecycle callback. Returns 0, or any other value with a message in `error`: the values it wrote are then dropped,
 * and the first failure of each component is logged. `instance` is what create_instance returned (null without one).
 */
typedef int (*n2_component_function)(void *instance, const n2_component_call *call, char *error,
                                     uint32_t error_capacity);

/*
 * What a physics callback gets besides the call (docs/scripting-lua.html#native-events), from the receiver's side.
 * Valid during the call only. Members are only appended: read one past the first ones only when struct_size covers it.
 */
typedef struct n2_contact
{
    uint32_t struct_size;
    uint32_t point_count;         /* the contact points of the first touching pair of colliders; 0 for a trigger, and
                                     when the engine reports none (an exit) */
    n2_object other;              /* the other object (a world table handle); 0 when the engine names none, or when
                                     that object's teardown is over */
    double point[3];              /* the first contact point, in world space; zeros without one. 2D: z is 0 */
    double normal[3];             /* at that point, from the other collider to this one; zeros without one. 2D: z is 0 */
    double relative_velocity[3];  /* this body's velocity minus the other's (2D: after the step's solve); zeros for a
                                     trigger. 2D: z is 0 */
} n2_contact;

/* A physics callback: a component callback with the contact (delta_time is 0). Returns as n2_component_function
 * does. */
typedef int (*n2_contact_function)(void *instance, const n2_component_call *call, const n2_contact *contact,
                                   char *error, uint32_t error_capacity);

/* The most bytes one save may write: a plugin's state (n2_state_hooks) or one component instance's. The saves of all
 * plugins and all component instances in one snapshot are limited to twice this together. */
#define N2_PLUGIN_MAX_STATE_BYTES (4u * 1024u * 1024u)
#define N2_PLUGIN_MAX_INSTANCE_STATE_BYTES N2_PLUGIN_MAX_STATE_BYTES

/* Given to a save callback: appends `size` bytes to what is saved. `writer` is the pointer the callback received, valid
 * during that call only. Returns 0, or non-zero when refused (a null `data`, or more than the limit in all); the save has
 * then failed whatever the callback returns. One write of the whole state is fine, and is the cheapest. */
typedef int (*n2_state_write_function)(void *writer, const void *data, uint64_t size);

/*
 * A component instance's own simulation state (docs/netcode.html#component-state): what create_instance returned, put in
 * rollback snapshots and the state hash of the objects with a NetworkObject, as the replicated fields are. The rules of
 * n2_state_hooks below apply: the main thread, nothing thrown, no pointers or handles in the bytes (they may travel to a
 * player who joins late, whose load must check them), and save and hash must not change the state. A save runs every
 * simulation tick of a rollback session, so keep it cheap: one write of a plain struct is best.
 */

/* Writes the instance's whole state through `write` (none for an empty state) */
typedef int (*n2_instance_save_function)(void *instance, void *user, n2_state_write_function write, void *writer,
                                         char *error, uint32_t error_capacity);

/* Replaces the instance's whole state with what a save wrote, here or on another peer. `data` may be null when `size` is
 * 0. After a failure the session ends. */
typedef int (*n2_instance_load_function)(void *instance, void *user, const void *data, uint64_t size, char *error,
                                         uint32_t error_capacity);

/* A hash of what of the instance's state the simulation depends on, equal on every platform for equal states. Optional:
 * without it the engine hashes the bytes save writes, so those must then be equal for equal states (no uninitialised
 * padding of a struct written whole: zero the struct when it is made). */
typedef int (*n2_instance_hash_function)(void *instance, void *user, uint64_t *hash, char *error,
                                         uint32_t error_capacity);

/* A component type. Zero the struct and set what it uses; every function may be null. */
typedef struct n2_component
{
    uint32_t struct_size; /* sizeof(n2_component) */
    uint32_t field_size;  /* sizeof(n2_field) */
    const char *name;     /* letters, digits and '_', not first a digit, at most 64, once in the plugin */
    const n2_field *fields;
    uint32_t field_count;
    uint32_t flags; /* N2_COMPONENT_* */
    void *user;     /* passed to create_instance, free_instance and in every call */
    /* Makes one component's instance, before its first callback. Null means the instance could not be made: the
     * component then gets no callback. Without create_instance, `instance` is null. The instance's memory is in rollback
     * snapshots and the state hash only through save_instance, load_instance and hash_instance below
     * (docs/netcode.html#component-state); without them only the replicated fields are. */
    void *(*create_instance)(void *user);
    /* Frees it, after on_destroy. A component the engine drops without destroying it, such as one still alive when the
     * process ends, is not freed. */
    void (*free_instance)(void *instance, void *user);
    n2_component_function on_attach; /* the first callback, when the component joins a running scene */
    n2_component_function on_enable;
    n2_component_function on_update;
    n2_component_function on_fixed_update;
    n2_component_function on_late_update;
    n2_component_function on_disable;
    n2_component_function on_destroy;

    /* ----- Events, appended after ABI 1's first members (docs/scripting-lua.html#native-events). An engine reads only
     * the description its own header knows, so an older one never calls these and says nothing: a plugin that needs
     * them checks n2_host.engine_features for N2_FEATURE_EVENTS before it registers the component. Each is called
     * where the engine calls a component's own OnCollisionEnter, OnMouseDown, ... ----- */

    /* 3D physics: collisions, and triggers (point_count 0) */
    n2_contact_function on_collision_enter;
    n2_contact_function on_collision_stay;
    n2_contact_function on_collision_exit;
    n2_contact_function on_trigger_enter;
    n2_contact_function on_trigger_stay;
    n2_contact_function on_trigger_exit;
    /* 2D physics */
    n2_contact_function on_collision_enter_2d;
    n2_contact_function on_collision_stay_2d;
    n2_contact_function on_collision_exit_2d;
    n2_contact_function on_trigger_enter_2d;
    n2_contact_function on_trigger_stay_2d;
    n2_contact_function on_trigger_exit_2d;
    /* The pointer and this object (left button): it moved onto it, moved off it, pressed over it, released after a press
     * on it (wherever the pointer is), released over it after a press on it (a click; before on_mouse_up) */
    n2_component_function on_mouse_enter;
    n2_component_function on_mouse_exit;
    n2_component_function on_mouse_down;
    n2_component_function on_mouse_up;
    n2_component_function on_mouse_up_as_button;

    /* ----- The instance's own simulation state (docs/netcode.html#component-state), appended after the events. An
     * engine whose header ends above ignores them without a word: a plugin that needs them checks
     * n2_host.engine_features for N2_FEATURE_COMPONENT_STATE before it registers the component. save_instance and
     * load_instance come together, and only with create_instance; hash_instance is optional and only with both. A
     * struct_size that covers one of them only in part is refused. ----- */
    n2_instance_save_function save_instance;
    n2_instance_load_function load_instance;
    n2_instance_hash_function hash_instance;
} n2_component;

/*
 * Simulation state, for deterministic and rollback netcode (docs/netcode.html#plugin-state). Optional: a plugin whose
 * results depend on something it keeps between calls registers these with n2_host.register_state, and the engine then
 * puts that state in its rollback snapshots and its state hash. Such state must change only inside the simulation's ticks.
 * The callbacks follow the rules above: the main thread, nothing thrown, pointers valid during the call only. Each
 * returns 0, or any other value with a message in `error` (zero-terminated, at most `error_capacity` bytes). A failed
 * load ends the session that asked for it, and so does a failed save of a rollback session's own snapshot. The limit
 * (N2_PLUGIN_MAX_STATE_BYTES) and the writer (n2_state_write_function) are above, before n2_component.
 */

/* Writes the whole state through `write`, in as many pieces as suits it (none for an empty state). The bytes may travel to
 * a player who joins late, so they hold no pointers. It must not change the state. */
typedef int (*n2_state_save_function)(void *user, n2_state_write_function write, void *writer, char *error,
                                      uint32_t error_capacity);

/* Replaces the whole state with what a save wrote, in this process or in another one running the same plugin. The bytes
 * may come over the network: check them. `data` may be null when `size` is 0. After a failure the session ends, so the
 * state need not be put back. */
typedef int (*n2_state_load_function)(void *user, const void *data, uint64_t size, char *error, uint32_t error_capacity);

/* A hash of everything of the state the simulation depends on, equal on peers whose state is equal, on every platform
 * they run on. Peers compare it to find a desync. It must not change the state. */
typedef int (*n2_state_hash_function)(void *user, uint64_t *hash, char *error, uint32_t error_capacity);

typedef struct n2_state_hooks
{
    uint32_t struct_size; /* sizeof(n2_state_hooks) */
    uint32_t reserved;
    void *user; /* passed back to the three callbacks */
    n2_state_save_function save;
    n2_state_load_function load;
    n2_state_hash_function hash;
} n2_state_hooks;

/* n2_platform.kind */
#define N2_PLATFORM_ANDROID 1u
#define N2_PLATFORM_IOS 2u

/* The app's own objects, for an SDK that needs them (docs/scripting-lua.html#native-plugins-platform). What the platform does
 * not have is null. */
typedef struct n2_platform
{
    uint32_t struct_size;  /* set it to sizeof(n2_platform) before the call; no more than that is written */
    uint32_t kind;         /* N2_PLATFORM_* */
    void *java_vm;         /* Android: the JavaVM *. The game's thread is attached to it */
    void *activity;        /* Android: the activity, a global reference (jobject) of the host's */
    void *window;          /* iOS: the UIWindow *, not retained */
    void *view_controller; /* iOS: the window's root UIViewController *, not retained */
} n2_platform;

/*
 * What the host offers. The pointer stays valid until the process ends. Fields are only ever appended: use one that is
 * not in ABI 1 only when its feature bit is set.
 */
typedef struct n2_host
{
    uint32_t struct_size;
    uint32_t abi; /* the host's N2_PLUGIN_ABI */
    void *context; /* pass it back to the functions below */
    /* Any thread */
    void (*log)(void *context, int32_t level, const char *text);
    /* Only while the entry function runs. Names are letters, digits and '_', not starting with a digit, at most 64
     * characters, each once. Returns 0, or non-zero when refused (the plugin then fails to load). */
    int (*register_function)(void *context, const char *name, n2_function function, void *user);
    /* Components: not part of the first ABI 1 table, so call it only when struct_size covers it. Only while the entry
     * function runs. Everything the description points at is copied before it returns; the function pointers and `user`
     * are kept. Returns 0, or non-zero when refused (the plugin then fails to load). */
    int (*register_component)(void *context, const n2_component *component);

    /* ----- Simulation state. Appended after ABI 1's first fields: read it only when struct_size covers it, that is when
     * struct_size >= offsetof(n2_host, register_state) + sizeof(host->register_state). ----- */

    /* Only while the entry function runs, at most once. The hooks are copied; all three callbacks are required. A plugin
     * that registers them has its version in every snapshot; at most 64 loaded plugins may have them.
     * Returns 0, or non-zero when refused (the plugin then fails to load). */
    int (*register_state)(void *context, const n2_state_hooks *hooks);

    /* ----- What the engine offers beyond the first ABI 1 tables. Read it only when struct_size covers it, that is when
     * struct_size >= offsetof(n2_host, engine_features) + sizeof(host->engine_features); an engine whose table ends
     * before it offers none of the features below. ----- */

    uint64_t engine_features; /* N2_FEATURE_* bits */

    /* ----- Entities (docs/entities.html#plugins). Call them only with N2_FEATURE_ENTITIES in engine_features. ----- */

    /* Only while the entry function runs. What the descriptions point at is copied, but for n2_entity_component.type and
     * n2_system.user, which are kept. Return 0, or non-zero when refused (the plugin then fails to load). */
    int (*register_entity_component)(void *context, const n2_entity_component *component);
    int (*register_system)(void *context, const n2_system *system);
    /* The type of that name, or N2_NO_ENTITY_TYPE. The engine's are there from the start, a plugin's once it has loaded. On
     * the main thread. */
    n2_entity_type (*find_entity_type)(void *context, const char *name);

    /* ----- The game's settings, events and the platform (docs/scripting-lua.html#native-plugins-settings). Each has a feature
     * bit, which is what says that it is there: do not go by struct_size, which on a 32-bit system counts padding of the
     * older table that get_setting is now in. ----- */

    /* N2_FEATURE_SETTINGS. What the game set for this plugin and the platform it runs on (build.pluginSettings in
     * project.n2proj): UTF-8, zero-terminated, the host's and valid until the process ends. Null when it is not set, which is
     * not the same as empty. From the entry function on; main thread. A value can differ between platforms, so nothing that
     * a simulation's peers must agree on may depend on it. */
    const char *(*get_setting)(void *context, const char *key);
    /* N2_FEATURE_POST_EVENT. Any thread, also one that outlives the call it was started in. Scripts get it with
     * Plugins.Get(plugin):On(name, function(data) ... end), on the main thread when a frame starts, in the order of the posts.
     * `name` follows the rules of a function's name; `data` (null with a size of 0) is copied. Returns 0, or non-zero when
     * refused, at once: over 64 KiB, 1024 events or 4 MiB of this plugin waiting already, the game ending, or an editor
     * that is not playing. An event nobody listens to is dropped, and the game may end before one arrives: never make an
     * event the only record of something that must not be lost, such as a purchase. */
    int (*post_event)(void *context, const char *name, const void *data, uint32_t size);
    /* N2_FEATURE_PLATFORM. Returns 0, or non-zero with `platform` as it was where there is nothing to tell: every platform
     * but Android and iOS. Main thread. Ask each time and keep nothing: an Android activity can be destroyed and made again
     * while the plugin stays loaded. */
    int (*get_platform)(void *context, n2_platform *platform);

    /* ----- The profiler (docs/profiler.html#plugins). N2_FEATURE_PROFILER; an engine without its recorder, as release
     * packages are, does not offer it. Any thread. None of them tells a time or whether anything is recorded. ----- */

    /* The number of a scope's or counter's name, for the calls below: ask once and keep it. 0 when it cannot be had, which
     * the calls below take and ignore. */
    uint32_t (*profile_name)(void *context, const char *name);
    /* Times what lies between the two, on the thread that calls them: every begin needs its end on the same thread before
     * the plugin's function returns. At most 64 open at once on a thread; more are not recorded. */
    void (*profile_begin)(void *context, uint32_t name);
    void (*profile_end)(void *context);
    /* A number for this frame, on the main thread: the last one of a frame counts */
    void (*profile_counter)(void *context, uint32_t name, double value);
} n2_host;

/* n2_host.engine_features. A plugin that needs a feature refuses to load without its bit (an error from the entry
 * function) rather than run without it: an older engine ignores what it does not know, without saying so. */
#define N2_FEATURE_WORLD 1u  /* n2_component_call has self and world (docs/scripting-lua.html#native-world) */
#define N2_FEATURE_EVENTS 2u /* n2_component's physics and pointer callbacks are called */
#define N2_FEATURE_FIELDS 4u /* n2_world has find_component, get_field and set_field */
#define N2_FEATURE_COMPONENT_STATE 8u /* n2_component's save_instance, load_instance and hash_instance are used */
#define N2_FEATURE_ENGINE_COMPONENTS 16u /* n2_world reaches the engine's components, and has get_component_at to add_component */
#define N2_FEATURE_SPAWN 32u   /* n2_world has create_object to set_layer */
#define N2_FEATURE_PHYSICS 64u /* n2_world has push_body to get_layer_mask */
#define N2_FEATURE_INPUT 128u  /* n2_world has get_action */
#define N2_FEATURE_ENTITIES 256u /* n2_host has register_entity_component to find_entity_type, and n2_world the entities */
#define N2_FEATURE_SETTINGS 512u    /* n2_host has get_setting */
#define N2_FEATURE_POST_EVENT 1024u /* n2_host has post_event, and log may be called on any thread */
#define N2_FEATURE_PLATFORM 2048u   /* n2_host has get_platform */
#define N2_FEATURE_PROFILER 4096u   /* n2_host has profile_name to profile_counter */

/* What the plugin says about itself. The host sets struct_size; the entry function fills in the rest. */
typedef struct n2_plugin_info
{
    uint32_t struct_size;
    uint32_t abi;        /* set it to N2_PLUGIN_ABI */
    const char *name;    /* letters, digits, '-' and '_', at most 64, not a reserved name: what Plugins.Get takes */
    const char *version; /* printable ASCII, at most 64 characters, or null; logged and part of the join fingerprint */
} n2_plugin_info;

/* The entry function: returns 0, or non-zero with a message in `error` to refuse to load */
typedef int (*n2_plugin_init_function)(const n2_host *host, n2_plugin_info *info, char *error, uint32_t error_capacity);

#ifdef __cplusplus
}
#endif

#if defined(_WIN32)
#define N2_PLUGIN_EXPORT __declspec(dllexport)
#else
#define N2_PLUGIN_EXPORT __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
#define N2_PLUGIN_LINKAGE extern "C"
#else
#define N2_PLUGIN_LINKAGE
#endif

#define N2_PLUGIN_ENTRY_PARAMETERS const n2_host *host, n2_plugin_info *info, char *error, uint32_t error_capacity

/*
 * N2_PLUGIN_ENTRY(myplugin) { ... } writes the entry function. In a shared library it exports n2_plugin_init; with
 * N2_PLUGIN_STATIC defined (a plugin linked into the program) it is n2_plugin_init_myplugin, so several can be linked
 * together.
 */
#ifdef N2_PLUGIN_STATIC
#define N2_PLUGIN_ENTRY(name) N2_PLUGIN_LINKAGE int n2_plugin_init_##name(N2_PLUGIN_ENTRY_PARAMETERS)
#else
#define N2_PLUGIN_ENTRY(name) N2_PLUGIN_LINKAGE N2_PLUGIN_EXPORT int n2_plugin_init(N2_PLUGIN_ENTRY_PARAMETERS)
#endif

#endif /* N2PLUGIN_H */
