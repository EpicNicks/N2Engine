# Jobs, an entity store, native component reach and game AI (issue #563)

Status (2026-12-23): the direction is decided by the owner (section 1). Every stage is built and merged (#569 to #573, #575 to
#577, #579 to #583, #585 to #587, #589, #590). The pages that describe what came out win where they differ from this note:
`docs/entities.html`, `docs/navigation.html` and `docs/decisions.html`. Points marked **open** were settled by the stage that met
them.

## 1. What was decided

| Question | Answer |
|---|---|
| What the ECS is for | Crowds of simple things beside GameObjects, and a fast path under engine components, both on an explicit job system. A full second object model as well, as a separate approach for games that benefit from it |
| Who writes systems | C++ plugins and Lua (Lua for prototyping, before a system is tightened in C++) |
| Lua on several threads | Yes, as *parallel systems*, opt-in per system by a clear mark, with documentation that says plainly what it implies. No background tasks |
| Rollback | Designed in from the start, built in a second step |
| Order | Jobs with crowds, then the fast path, then the full object model |
| What native components reach next | Spawning objects and prefabs, physics, input, and the engine's own components |
| Game AI | Navigation meshes, steering and avoidance, behaviour trees or state machines |

## 2. The job system

One pool per process, `Jobs`, with one operation at first: `ParallelFor(count, chunkSize, function)`. It splits the range
into chunks, runs them on the workers and the calling thread, and returns when all are done.

- **The split never depends on the worker count.** Chunk `i` is always the same range, and each chunk writes only to its own
  range or its own output list. Lists are joined in chunk order. So 0, 1 and 8 workers give the same bytes. A test runs every
  system at several worker counts and compares.
- **The web runs it with 0 workers**: the calling thread runs the chunks in order (`N2ENGINE_SINGLE_THREADED`).
- **Workers**: the hardware's threads less two (the main thread and the software renderer's), at least 0, at most 8.
  Project setting `jobs.workers` overrides it. Workers sleep between uses and are not started until the first one.
- **What a job may touch**: the arrays it was given. Not GameObjects, Lua's main state, the logger's callbacks, the physics
  worlds or the renderer. Debug builds check the calls that can be checked (an assert in `Scene` and `LuaRuntime`).
- Jolt and PhysX keep their own pools. Sharing one pool would change their determinism settings for no measured gain.

## 3. The store: entities beside objects

`Entities`, one per `Scene`, created on first use and destroyed with it.

- An **entity** is a 64-bit handle: slot and generation, as an `n2_object` is. A handle of a destroyed entity is refused.
- A **component** is a plain struct registered with a name and fields (the kinds of `n2_field` without strings: numbers,
  booleans, vectors, quaternion, colour, enum, and an entity handle). No constructor, destructor or pointer, so storage can
  be copied with `memcpy`.
- **Storage** is archetypes in fixed 16 KiB chunks: entities with the same set of components lie together, one array per
  component. A system walks chunks, which are also the units of `ParallelFor`.
- **Structural changes** (create, destroy, add, remove) made by a system go to its chunk's command list and are applied after
  the system, in chunk order. So a system never sees the store change under it, and the order is fixed.
- **Systems** run in the order they are declared, in one of two places: `fixed` (after components' `FixedUpdate`, before the
  physics step) or `frame` (after `LateUpdate`). Two systems never overlap at first. Overlapping those that touch different
  components can come later without changing results, since each system declares what it reads and writes.
- **Built in**: `Position`, `Rotation`, `Scale`, `Velocity`, `Lifetime`, and systems that move and expire.

### How a game uses it from its objects

A `Crowd` component on a GameObject names an entity template (component values) and offers `Spawn(count, ...)`, `Count` and
`Clear` to scripts and native components. Its entities die with it. This is the only bridge in the first version: the
entities are not in the hierarchy, not saved, not replicated and not pickable, and the page that documents them says so first.

### Drawing

The renderer has no instanced drawing. Particles are drawn by filling one mesh of camera-facing quads a frame. Crowds start
the same way for sprites, reusing that code. For meshes, instanced draws are needed in each backend (OpenGL, Vulkan, WebGPU,
software): a stage of its own, which GameObjects with the same mesh and material could use too.

## 4. Writing systems

**C++** (`n2plugin.hpp` over new C tables): `plugin.AddSystem(name, stage, reads, writes, function)`. The function gets one
chunk: a count, one array per component, the delta time and a command list. It may run on any thread, which the header says
where the function is declared. A system can ask for `serial`.

**Lua**: a system is a file in `assets/systems/` that returns a table.

```lua
return {
    stage = "fixed",
    reads = { "Velocity" },
    writes = { "Position" },
    parallel = true, -- see below; leave it out for an ordinary system
    update = function(chunk, dt)
        local p, v = chunk.Position, chunk.Velocity
        for i = 1, chunk.count do
            p.x[i] = p.x[i] + v.x[i] * dt
        end
    end,
}
```

Without `parallel`, it runs in the game's one Lua state with the whole script API. With `parallel = true`:

- It runs in a **separate Lua state on each worker**, made by the existing `LuaSandbox` (which already runs independent
  states on several threads for script declarations and editor extensions). The file is loaded once in each.
- **It has no engine API**: no GameObjects, input, audio, `require` of a script with engine calls, or logging beyond a
  per-system line count. It gets `math`, `string`, `table`, the vector helpers, its chunk and `dt`. Calling anything else is an
  error that names the function and says "not available in a parallel system".
- **It must not remember anything between chunks**, because which state runs which chunk changes from run to run. Globals are
  read-only. File-level `local`s can still be assigned from inside `update`, which read-only globals do not catch, so after
  each chunk the engine compares the function's upvalues with what they were, puts them back and reports the system by name.
  Tables held in them are given as read-only views. **Open:** what that check costs per chunk.
- It costs memory for each worker's state, and the first call loads the file in each.
- It is slower than C++ by the usual factor. It is for prototyping and for moderate counts.

The documentation page for it opens with that list, before the example, and shows the same system in the three forms
(ordinary Lua, parallel Lua, C++). The editor marks a parallel system in the script editor.

**Not measured yet:** what a Lua chunk loop costs with array views. Stage E3 measures it before E4 is started. If the views
make it slower than a loop over a `Buffer`, their form changes.

## 5. Rollback and determinism

- Plain structs, fixed chunk order and fixed system order make a snapshot a copy of chunks and a hash of them.
- `fixed` systems obey the rules of a tick callback. `frame` systems are presentation and are never in a snapshot.
- The snapshot support takes **snapshot format 6** (the next free one when this was written). Until it exists, a rollback
  session with entities in the scene logs one warning.
- C++ systems compiled by different compilers are as deterministic as their floating point: `build.strictFp` applies to the
  engine, and the plugin's own flags are its author's. The documentation says so.

## 6. The fast path under engine components

After the store has proved itself: engine components whose per-frame work is a plain transform of data keep that data in packed
arrays and are updated by jobs. Nothing changes for a script or a scene file. Candidates are chosen by measurement, using
the scene bench (`SceneBenchTest`) and a profile of a real game: world transforms first, since rendering, physics sync and
attached objects all read them. Each conversion is its own pull request, with numbers.

**Outcome (2026-12-23):** #577 made 10,000 moving objects cost about 0.2 ms, from 1.1 to 1.8 ms, by skipping work for objects
without physics. Packed data and jobs would save little on top of that, so they are not built. Larger numbers belong in the store.

## 7. The full object model

Entities saved in scenes, shown in the editor, in prefabs, replicated. The largest part: serialization, the editor protocol,
the hierarchy and inspector, prefab links and overrides, replication and the MCP tools each need work. It gets its own design
note after stage E6, on the same store. The first version's limits (section 3) are what it lifts.

## 8. What native components reach next

New functions appended to the C tables under new `engine_features` bits, each wrapped in `n2plugin.hpp`:

1. **Spawning**: create an object, instantiate a prefab by its `res://` path, set parent, add a component by type name. They
   take effect when the callback returns, as `set_active` does.
2. **Physics**: velocity, forces, impulses, mass; ray casts, shape casts and overlaps; 3D and 2D.
3. **Input**: the named actions, read-only.
4. **Engine components**: find one by type name, read and write its fields through the same description the inspector uses.
   **Open:** field access by name converts through JSON today; whether the common ones need a direct path is measured.

## 9. Game AI

1. **Navigation meshes**: Recast and Detour (zlib licence), vendored as the other libraries are, behind a module
   `navigation`. A `NavMeshSurface` bakes static colliders and meshes into an asset in the editor; `NavAgent` follows paths;
   scripts ask `Navigation.FindPath`. Baking is an editor command, so it needs a protocol version.
2. **Steering and avoidance**: seek, flee, arrive, separate and avoid as engine systems over the store, usable by a `NavAgent`
   too. The first real user of crowds.
3. **Decisions**: state machines and behaviour trees as a Lua library first (plain tables, saved as Lua), with the running
   state visible in the inspector. A graphical editor for them is a separate question for later.

## 10. Stages

Each is one or more pull requests with its tests, documentation and bench numbers. "Stop" says what ends the line.

| Stage | Contents | Depends on |
|---|---|---|
| E1 | `Jobs`, the store, built-in movement and lifetime, the determinism test, a bench at 10,000 and 100,000 entities with 0, 1 and N workers. **Stop** and rethink the jobs if N workers do not beat 0 at 100,000 | #565 |
| E2 | C++ systems in the C tables and `n2plugin.hpp`; the `Crowd` component; sprites drawn | E1, #566 |
| E3 | Ordinary Lua systems, chunk views, their cost measured | E1 |
| E4 | Parallel Lua systems and their documentation page | E3 |
| E5 | Instanced mesh drawing | E2 |
| E6 | Rollback: snapshot format 6 | E1 |
| F1.. | The fast path, one component at a time | E1 |
| O | The full object model: its own design note first | E6 |
| N1 to N4 | Native component reach, in the order of section 8 | #566 |
| A1 to A3 | Game AI, in the order of section 9 (A2 needs E2) | |

N and A do not wait for the whole E line. N1 (spawning) is small and useful at once, so it comes right after E1.
