# #480: C++ native plugins, design

Status (2026-11-28): the owner accepted the recommendations of `open-issues-plan-2026-11-28.md`. Read against master
`fdc953a7`. Nothing here is built yet; each stage is a pull request of its own, with its docs.

The issue, whole: "For games which can benefit from the performance of native plugins without recompiling the whole
engine with engine specific changes."

## 1. Decisions

| Question | Decision |
|---|---|
| Must a plugin build without the engine source? | Yes: plugins behind a C ABI |
| First use | Functions callable from Lua over numbers and flat numeric buffers; components come later |
| Web and iOS | Designed for (static linking), shipped after desktop |

Not chosen: project C++ modules linked into the player and host (cheap, but needs an engine build), and C++ ABI DLLs
against a shared engine (a fragile ABI, the reason `docs/design-decisions.html#editor-host-library` gave). That entry
said a game with C++ components builds its own host "instead of loading plugin DLLs". It stays true for C++ components;
the stage that adds the loader adds an entry that supersedes it for C ABI plugins.

## 2. The boundary

One C header, `plugins/include/n2plugin.h`, which includes only `<stddef.h>` and `<stdint.h>`. A plugin links nothing of
the engine.

- **Entry point.** One exported function. The host passes a table of its functions; the plugin fills in its description
  and registers what it offers through that table. A shared library exports `n2_plugin_init`; a static build (web, iOS)
  names it `n2_plugin_init_<name>`, so several link into one program. The `N2_PLUGIN_ENTRY(name)` macro writes the
  right one.
- **Versions.** `N2_PLUGIN_ABI` is one number, raised on an incompatible change. Every struct that may grow (the host's
  table, the plugin's description) starts with `struct_size`; fields are only appended, and a side reads a field only when
  `struct_size` covers it. The value and buffer structs are passed in arrays, so their layout is fixed for an ABI number
  and has no `struct_size`. The host refuses a plugin built against a newer ABI and says both numbers. A plugin refuses a
  host that is too old by returning an error.
- **Values.** `n2_value`: nil, boolean, 64-bit integer, double, or a buffer view (pointer, element count, element type:
  `f32`, `f64`, `i32`, `u8`).
- **Ownership.** Each side frees only what it allocated. Argument and buffer pointers are valid during the call only.
  Strings passed to the host are copied before the call returns.
- **Errors.** A function returns 0 or an error code and writes a message into a host-provided character array; the host
  raises it as a Lua error. No C++ exception, `longjmp`, STL type or `FILE *` crosses the boundary: a plugin written in
  C++ catches its own exceptions.
- **No calls back into Lua** in version 1.
- **Threads.** The host calls a plugin on the main thread only. A plugin may use threads of its own inside one call and
  must have joined them before it returns; the host functions are main-thread only.
- **Lifetime.** A library is loaded once and never unloaded while the process runs: Lua holds its function pointers. A
  changed library needs a host restart. No hot reload.

## 3. Lua

- `Buffer.New(type, count)` makes a zero-filled buffer in the Lua state's own memory, so it counts against the state's
  memory cap. `b:Get(i)`, `b:Set(i, v)` (1-based, range-checked), `#b`, `b:Fill(v)`, `b:Type()`, `b:FromTable(t)`,
  `b:ToTable()`. Passing a buffer to a plugin passes its pointer: no copy.
- `Plugins.Get(name)` gives a table of the plugin's functions, or nil when it is not loaded; `Plugins.IsLoaded(name)`.
  A script that can run without its plugin checks for nil.
- A native call costs one instruction of the script's budget whatever it does: a plugin can hang a frame, and the budget
  does not stop it. This is part of the trust a loaded plugin gets.
- The declarations-only evaluator has no `Plugins`. A host that does not run scripts (the editor's edit host) may load
  plugins (section 4), so that what they register exists in the editor, but calls none of their functions: loading only
  registers. (Owner decision 2026-11-30; this line first said such a host loads none.)

## 4. Where libraries come from, and trust

A plugin is arbitrary native code in a process that otherwise sandboxes project Lua.

- A library is loaded only by an absolute path under the project's `plugins/<name>/` folder, or, in a packaged game, from
  beside the executable. Never from a pack, an `res://` or `user://` path, or the system search path. `<name>` is
  letters, digits, `-` and `_`.
- **Player:** loads the plugins the project lists (`build.plugins`): they are part of the game, as its executable is.
- **Editor host:** loads none unless started with `--allow-plugins`. A `--read-only` host never loads them, with or
  without the flag. With the flag, a host that edits loads them as a play host does (owner decision 2026-11-30), so
  plugin component types (P4) exist in the editor; edit mode calls no plugin Lua function and runs no component
  callback. Without the flag the host says which plugins it left out and why.
- **Editor frontend:** asks per project (project id and folder) before it starts a host with the flag, and again when
  the project's plugin list changes (the answer keeps the list it was given for). Changing the answer restarts the edit
  host with or without the flag. It asks the same question before it builds, or builds and runs, a project that lists
  plugins, and does not build when the answer is no.
- Remote engines: the flag is the operator's, on the host's command line; no client command turns it on.

## 5. What a plugin does not get

- **Rollback and determinism.** Plugin state is outside the snapshot and the state hash. Version 1: a warning when a
  deterministic or rollback session has a plugin loaded, naming it. Stage P6 adds optional save, load and hash
  callbacks; the snapshot would carry them in format 4 or the next free one.
- **The network fingerprint.** Functions alone add nothing to it. Plugin components do (stage P4): the plugin's name,
  version and component fields go into the registry hash, so peers with different ones refuse each other.

## 6. Components (stage P4)

A plugin describes a component: a name, fields (kind, default, range) and lifecycle callbacks over an opaque instance
pointer. The engine wraps it in one proxy component type, so saving, loading, the inspector and replication use the
existing paths. A scene whose plugin is missing loads, shows the fields read-only, and saves its data unchanged, as an
inert `LuaComponent` does without scripting. The field description is designed in P4 and is not part of ABI version 1;
it arrives as appended host functions.

### 6.1 The field description (designed and built in P4)

Reference: `docs/scripting-lua.html#native-components`; the structs are in `plugins/include/n2plugin.h`.

- **One appended host function,** `register_component(context, const n2_component *)`, after `register_function`. The
  ABI number stays 1: a plugin calls it only when `n2_host.struct_size` covers it. Only during the entry function; a
  refused description fails the load. The host copies the description before returning and keeps `user` and the function
  pointers.
- **`n2_component`** starts with `struct_size`; `field_size` is the stride of its `n2_field` array, so both can grow at
  their end. `n2_field_value` and `n2_text` are passed in arrays and have a fixed layout for an ABI number.
- **Type name:** `<plugin>.<component>`. Engine and C++ type names have no `.`, which is also how data of a missing
  plugin is recognised.
- **Kinds:** bool, int (64-bit), float (double), string, vector2, vector3, vector4, quaternion, colour, enum. No
  references to objects, components or assets and no lists: a plugin has no call that could use them.
- **Field data:** name (the saved key), kind, flags (range, replicated, read-only, hidden), default, range (int and
  float), replication step, enum options, tooltip. Limits: 256 components, 64 fields, 256 options of 64 bytes, strings
  of 4096 bytes (256 by default), tooltips of 1024.
- **Values are the engine's.** They are saved as flat keys beside `uuid` and `isActive`, so prefab links override them
  one by one. A callback gets them as an array in declared order, reads and writes it, and the host checks each value. A
  failed callback changes nothing; an invalid value is dropped; the first failure of a component is logged.
- **Callbacks:** `create_instance` and `free_instance`; `on_attach` (first), `on_enable`, `on_update`,
  `on_fixed_update`, `on_late_update`, `on_disable`, `on_destroy`, with the delta time in the update ones. Nothing runs
  before a component attaches, so the editor's scenes run no plugin code. No instance is freed from a destructor.
- **Range** works as an engine field's: the editor's and the network's values are clamped, loading and the plugin's own
  writes are not.
- **Missing plugin** (or component): the proxy keeps every saved key, describes the values read-only with kinds read from
  the JSON, and is not a registered type. With the plugin loaded, unknown keys and values a field cannot take are kept
  the same way.
- **Registry hash:** per plugin with components, name, version and each component's fields (name, kind, replication and
  step, range, options, capacity, default). Tooltips, hidden, read-only, singleton and callbacks are not in it.
- **Editor protocol: unchanged.** A loaded plugin's component uses the existing commands. For a missing one the
  protocol sends no schema, and today's frontend shows no fields: it can list `GetEntity`'s values read-only itself
  (a frontend change, no protocol change).

Not in this version: transform or object access, events, RPCs, Lua access to a plugin component's fields, and rollback
of anything but replicated fields (P6 adds the plugin's own hooks).

## 7. Building and packaging (stage P2)

- Layout: `plugins/<name>/CMakeLists.txt` and sources, built libraries in
  `plugins/<name>/bin/<system>-<arch>/` (`windows-x86_64`, `linux-x86_64`, `linux-arm64`, ...).
- `project.n2proj`: `"build": { "plugins": ["name", ...] }`. Older engines keep the key (unknown keys are preserved) and
  load nothing.
- n2build builds each listed plugin with its own CMake build for the target (or takes a prebuilt library from `bin/`),
  and adds the libraries to the package and `n2player-files.txt`. A listed plugin that can't be built fails the build.
- Web and iOS (P5): the plugin's sources are added to the player's link with a generated registration list.
- A plugin built with the MSVC debug runtime loads in a release player (nothing allocated crosses), but is not packaged.

## 8. Stages

| Stage | Contents | Accepted when |
|---|---|---|
| P1 | the header, the loader, Lua function registration, `Buffer`, a sample plugin, a Lua-against-plugin benchmark | the sample loads and is called from Lua on Windows and Linux; a wrong version and a missing entry point give clear errors |
| P2 | `build.plugins`, players load them, n2build builds and packages | a packaged Windows and Linux game runs its plugin; a project without plugins is unchanged |
| P3 | editor host `--allow-plugins` and the gate; protocol 1.37.0 (1.36.0 went to build.icon); the frontend prompt | without the flag nothing loads and the editor says why |
| P4 | native components | save, load, inspect and replicate; a missing plugin loses no data |
| P5 | Android `.so`, static linking for web and iOS | the sample runs under the web and Android CI jobs |
| P6 | rollback hooks | a rollback test with a stateful plugin |
| P7 | plugin components reach objects, transforms and events; Lua reads and writes their fields (approved 2026-11-30: `native-plugins-p7.md`) | see its stages |

P1 ships no way for a game or the editor to load a plugin by itself: the loader is an engine call, used by its tests.
That keeps the trust rules of section 4 true until P2 and P3 add the callers.
