/*
 * The N2Engine native plugin interface (docs/scripting-lua.html#native-plugins, issue #480). C, and the only file a
 * plugin needs from the engine: a plugin links nothing of it.
 *
 * A plugin exports one function, written with N2_PLUGIN_ENTRY, and registers functions that Lua calls through
 * Plugins.Get(name). Rules of the boundary:
 *   - Each side frees only what it allocated. Pointers given to a function are valid during that call only; a string
 *     handed to the host is copied before the host function returns.
 *   - No C++ exception and no longjmp may leave a plugin function.
 *   - The host calls a plugin on its main thread, and the host functions are for that thread only. A plugin may use
 *     threads of its own inside a call and must have joined them before it returns.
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
 * Simulation state, for deterministic and rollback netcode (docs/netcode.html#plugin-state). Optional: a plugin whose
 * results depend on something it keeps between calls registers these with n2_host.register_state, and the engine then
 * puts that state in its rollback snapshots and its state hash. Such state must change only inside the simulation's ticks.
 * The callbacks follow the rules above: the main thread, nothing thrown, pointers valid during the call only. Each
 * returns 0, or any other value with a message in `error` (zero-terminated, at most `error_capacity` bytes). A failed
 * load ends the session that asked for it, and so does a failed save of a rollback session's own snapshot.
 */

/* The most bytes one save may write. The saves of all plugins in one snapshot are limited to twice this together. */
#define N2_PLUGIN_MAX_STATE_BYTES (4u * 1024u * 1024u)

/* Given to a save callback: appends `size` bytes to what is saved. `writer` is the pointer the callback received, valid
 * during that call only. Returns 0, or non-zero when refused (a null `data`, or more than the limit in all); the save has
 * then failed whatever the callback returns. */
typedef int (*n2_state_write_function)(void *writer, const void *data, uint64_t size);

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

/*
 * What the host offers. The pointer stays valid until the process ends. Fields are only ever appended: read one that is
 * not in ABI 1 only when struct_size covers it.
 */
typedef struct n2_host
{
    uint32_t struct_size;
    uint32_t abi; /* the host's N2_PLUGIN_ABI */
    void *context; /* pass it back to the functions below */
    void (*log)(void *context, int32_t level, const char *text);
    /* Only while the entry function runs. Names are letters, digits and '_', not starting with a digit, at most 64
     * characters, each once. Returns 0, or non-zero when refused (the plugin then fails to load). */
    int (*register_function)(void *context, const char *name, n2_function function, void *user);

    /* ----- Simulation state. Appended after ABI 1's first fields: read it only when struct_size covers it, that is when
     * struct_size >= offsetof(n2_host, register_state) + sizeof(host->register_state). ----- */

    /* Only while the entry function runs, at most once. The hooks are copied; all three callbacks are required. A plugin
     * that registers them must give a version of at most 128 bytes, and at most 64 loaded plugins may have them.
     * Returns 0, or non-zero when refused (the plugin then fails to load). */
    int (*register_state)(void *context, const n2_state_hooks *hooks);
} n2_host;

/* What the plugin says about itself. The host sets struct_size; the entry function fills in the rest. */
typedef struct n2_plugin_info
{
    uint32_t struct_size;
    uint32_t abi;        /* set it to N2_PLUGIN_ABI */
    const char *name;    /* letters, digits, '-' and '_', at most 64: what Plugins.Get takes */
    const char *version; /* free text, may be null */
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
