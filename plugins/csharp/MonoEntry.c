/* Starts Mono inside the web player (docs/web-build.html#plugins-csharp), before StaticEntry.c enters the C# plugin. The
 * assemblies are in the program: N2CSharpMono.targets writes n2-assemblies.h, which embeds each one. Mono's own driver.c is not
 * used: it brings C#'s access to JavaScript, which a plugin does not have. */
#include <emscripten.h>
#include <stdio.h>
#include <stdlib.h>

#include <mono/jit/jit.h>
#include <mono/jit/mono-private-unstable.h>
#include <mono/metadata/mono-private-unstable.h>
#include <mono/utils/mono-logger.h>

#include <n2plugin.h>

#include "runtime.h"

/* In the runtime, but in none of its headers */
void mono_bundled_resources_add_assembly_resource(const char *id, const char *name, const uint8_t *data, uint32_t size,
                                                  void (*free_func)(void *, void *), void *free_data);
void mono_background_exec(void);
void mono_wasm_execute_timer(void);

typedef struct n2_assembly
{
    const char *name;
    const unsigned char *data;
    unsigned int size;
} n2_assembly;

/* static const n2_assembly n2_assemblies[], and N2_MONO_PLUGIN: the name of the plugin's assembly */
#include "n2-assemblies.h"

static void log_message(const char *domain, const char *level, const char *message, mono_bool fatal, void *user)
{
    (void)user;
    fprintf(stderr, "[mono %s] %s: %s\n", level != NULL ? level : "", domain != NULL ? domain : "", message);
    if (fatal)
    {
        abort();
    }
}

/* Called by mono.lib.js from the page's event loop: finalizers, the thread pool and timers */
EMSCRIPTEN_KEEPALIVE void n2_mono_background(void) { mono_background_exec(); }
EMSCRIPTEN_KEEPALIVE void n2_mono_timer(void) { mono_wasm_execute_timer(); }

/* What the generated entry functions call when none has run before. start() has. */
int initialize_runtime(void) { return 0; }

static void start(void)
{
    for (size_t i = 0; i < sizeof(n2_assemblies) / sizeof(n2_assemblies[0]); ++i)
    {
        const n2_assembly *assembly = &n2_assemblies[i];
        mono_bundled_resources_add_assembly_resource(assembly->name, assembly->name, assembly->data, assembly->size, NULL, NULL);
    }

    /* The interpreter's own compiler writes WebAssembly with JavaScript that is not here */
    char *options[] = {"--no-jiterpreter-traces-enabled", "--no-jiterpreter-interp-entry-enabled", "--no-jiterpreter-jit-call-enabled"};
    mono_jit_parse_options(sizeof(options) / sizeof(options[0]), options);

    const char *keys[] = {"APP_CONTEXT_BASE_DIRECTORY", "RUNTIME_IDENTIFIER", "System.Globalization.Invariant", "System.TimeZoneInfo.Invariant",
                          "System.Resources.UseSystemResourceKeys"};
    const char *values[] = {"/", "browser-wasm", "true", "true", "true"};
    monovm_initialize(sizeof(keys) / sizeof(keys[0]), keys, values);
    mono_wasm_load_runtime_common(0, &log_message, "");
}

typedef int (*entry_function)(N2_PLUGIN_ENTRY_PARAMETERS);

static entry_function find_entry(void)
{
    MonoImageOpenStatus status = MONO_IMAGE_OK;
    MonoAssemblyName *name = mono_assembly_name_new(N2_MONO_PLUGIN);
    MonoAssembly *assembly = mono_assembly_load(name, NULL, &status);
    mono_assembly_name_free(name);
    MonoClass *type = assembly != NULL ? mono_class_from_name(mono_assembly_get_image(assembly), "N2", "PluginMain") : NULL;
    MonoMethod *method = type != NULL ? mono_class_get_method_from_name(type, "MonoEntry", 0) : NULL;
    if (method == NULL)
    {
        return NULL;
    }
    /* C# gives the address, because the C function n2_plugin_init that the build writes enters an interpreted Init only */
    MonoObject *exception = NULL;
    MonoObject *address = mono_runtime_invoke(method, NULL, NULL, &exception);
    return exception == NULL ? *(entry_function *)mono_object_unbox(address) : NULL;
}

/* StaticEntry.c calls it in place of n2_plugin_init */
int n2_mono_plugin_init(N2_PLUGIN_ENTRY_PARAMETERS)
{
    static int started = 0;
    static entry_function entry = NULL;
    if (!started)
    {
        started = 1;
        start();
        entry = find_entry();
    }
    if (entry == NULL)
    {
        snprintf(error, error_capacity, "the C# plugin " N2_MONO_PLUGIN " has no N2.PluginMain.MonoEntry");
        return 1;
    }
    return entry(host, info, error, error_capacity);
}
