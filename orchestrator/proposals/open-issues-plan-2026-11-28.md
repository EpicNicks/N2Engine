# Plan for the open GitHub issues (2026-11-28)

Six issues are open on EpicNicks/N2Engine: #480, #478, #445, #424, #422 and #149. No PR is open in either repository.
Read against master `fdc953a7` and its `Tests` run 46167752863. Nothing was built or run locally for this plan.

## Triage

| Issue | What it is | Action | Size |
| --- | --- | --- | --- |
| #445 | Engine gaps from the five 2D designs | Close: the work is merged, the leftovers are in #478 | none |
| #478 | Leftovers of #445 | Split into the CI, fix, measure and backlog groups below | S to M |
| #480 | C++ native plugins | Design first, then staged work | L |
| #422 | Web: browser verification | Maintainer run; automate part of it first | S agent + maintainer |
| #149 | Editor: live-host verification | Maintainer run, same sitting as #422 | maintainer |
| #424 | Web: threaded artifact | Keep open, measure only, lowest priority | S |

## Order

1. Wave 1, CI health. The first item is urgent.
2. Wave 2, small fixes and measurements from #478. Independent of each other.
3. Wave 3, #480 design and decisions. Can be written while waves 1 and 2 run.
4. Wave 4, #480 implementation.
5. Maintainer verification (#422, #149) whenever hardware time exists; the preparation fits beside wave 2.
6. #424 measurements.

## Wave 1: CI health

### 1.1 Windows Debug `engine_tests` is about to time out (urgent)

`ctest --timeout 600`; `engine_tests` in `windows (Debug, PhysX ON)` took **587 s** on master `fdc953a7`, 597 s on
`1762131e` and 580 s on `48a1002d`. Any added test or a slow runner turns master red. #478 recorded 583 s on #477.

- Change: in `tests/engine/CMakeLists.txt` (one `add_test`, line 219), register N shards with `GTEST_TOTAL_SHARDS` and
  `GTEST_SHARD_INDEX`, run serially, so each has its own 600 s limit. Four shards for MSVC Debug; one elsewhere.
- Check: the shard test counts add up to the unsharded count; no test depends on an earlier one (sharding would expose
  it); CI steps that select `engine_tests` by name still select every shard; web runs are unchanged.
- Stopgap if sharding exposes order dependencies: raise the Windows timeout to 900.

### 1.2 Size-profile web budget is exceeded (owner decision)

Current master: `wasm.raw` 11,445,015 against 10,260,000 (11.5% over, was 11,035,439 in #478) and, new since #478,
`initial.gzip` 3,503,785 against 3,500,000. `wasm.brotli` and `initial.brotli` have 2.2 to 2.3% left. The check does not
block (#463), so nothing goes red.

- Recommendation: raise the size limits to the measurement plus about 5%, as the last dev raises did, with the per-PR
  growth listed in the budget comment. Trim instead only if download size is a goal.
- `web/budgets.json` is a size guard: it changes only with the owner's go.

### 1.3 Split `LuaComponentBindings.cpp`

1,513 lines needing about 3.6 GB under GCC 14. Split by component family into several translation units, with no
behaviour change. Check: the Lua binding tests pass on every leg; record peak compiler memory and web `wasm.raw` before
and after (feeds 2.3).

### 1.4 Repository `CLAUDE.md`

Short file: build and test commands, "CI is the compiler" preference, docs ship in the same PR, rebuild the docs search
index after the last page edit, protocol and snapshot-format numbering, where the orchestrator handoff lives.

### Not planned

The two runner network faults in #478 (apt sources missing, mirror mid-sync) each passed on re-run. Add a source check
to the setup step only if one recurs.

## Wave 2: from #478

### 2.1 Shader fallback logs at error level

`GpuCache.cpp` `LogShaderProblemOnce` always uses `Logger::Error`. For "this renderer cannot draw user shaders", log a
**warning** when the shader declares a `fallback`; keep the error when it does not, and for compile or cook failures.
Update `UserShaderMaterialTests` and the allowance in `Features445SampleTests`.

### 2.2 `GetPositionable()` is nil after adding a 2D collider

`Collider2D` and `Rigidbody2D` create the positionable in attach; `Sprite2D` and `MeshRenderer` do it in the
constructor. Move it to the constructor, and check the 3D `ICollider` and `Rigidbody` paths for the same trap.
Tests: from Lua, `GetPositionable()` right after `AddComponent`; scene load keeps a saved pose; golden replay unchanged.
`GameObject.Create` itself stays without a positionable.

### 2.3 Measurements (numbers only, no behaviour change)

- Particle collision at 1k, 5k and 10k particles: a bench test printing to the job summary, like the physics bench.
- Web size cost of the Lua bindings (dev `wasm.raw` grew 4.1 MB for `CanvasScaler`, 11.3 MB for `SoftBody2D`).

### 2.4 Backlog: do when a game needs it

Canvas DPI mode; layout groups, canvas rotation and scroll bounds ignoring rotation; rich text in `TextRenderer`, real
bold and italic faces, sprite and link tags; warped pointer input and a displacement texture; soft-body nodes in queries
and collision messages; GPU and radius-correct particle collision.

One to consider sooner: **UI navigation does not consume input** (#476), so a game's own actions fire while an element is
selected. This will show up in the first menu over live gameplay. An opt-in "consume while selected" flag is enough.

Ruled out already: arbitrary user shaders on the software renderer (#469).

## Wave 3: #480 C++ native plugins, design

The issue is one sentence, so the requirement has to be fixed first.

### Where the code stands

- No plugin loading exists. `engine` is a static library with process singletons; MSVC links the static runtime.
- A game's C++ components go in with `REGISTER_COMPONENT`, linked into the game's own player and, for the editor, its
  own host (`Editor::RunHost`).
- A recorded decision (PR #89, `docs/design-decisions.html#editor-host-library`) rejected plugin DLLs because a C++ ABI
  across builds is fragile.
- n2build already builds the player from source in a kept tree per target, configuration and module list. Private targets
  show how an outside CMake folder joins that build (`N2ENGINE_EXTRA_TARGET_DIR`).

### Options

| | A. Project source modules (static) | B. Plugins behind a C ABI | C. C++ ABI DLLs, shared engine |
| --- | --- | --- | --- |
| Plugin built without the engine | No (incremental after first build) | Yes | No |
| API available to the plugin | All C++ | Only what the C API exposes | All C++ |
| Web and iOS | Yes | Yes, linked statically | No |
| Prebuilt editor host can load it | No | Yes | Fragile |
| Work | Small | Medium to large | Large, reopens PR #89's objection |

### Recommendation: B

It is the option that meets "without recompiling the whole engine", and a C boundary avoids the ABI problem behind the
PR #89 decision, which then needs a superseding entry. Choose A instead if the real need is only "add my C++ without
editing the engine"; it is much cheaper.

Shape of B:

- One C header, no engine link. The plugin exports one init function; host and plugin exchange versioned, size-prefixed
  function tables.
- One source tree, two links: shared library on desktop and Android, static registration on web and iOS.
- First version covers where native code pays off: functions callable from Lua over numbers and flat numeric buffers (a
  buffer type, so large arrays are not copied through Lua tables), plus logging.
- Components come second: a plugin describes fields and lifecycle callbacks, and the engine wraps them in a proxy type,
  so serialization, inspector and replication use the existing paths. A scene whose plugin is missing loads and saves
  its data unchanged, as `LuaComponent` does without scripting.
- No exceptions, STL types or ownership of the other side's memory cross the boundary.

### Constraints the design has to settle

- **Trust.** A plugin is arbitrary native code, while the editor sandboxes project Lua. The host loads none unless
  started with an explicit flag; a read-only host never loads them; the frontend asks once per project. Libraries load
  only from the project's plugin folder or the package, never from a pack or an asset path.
- **Determinism and rollback.** Plugin state is outside the snapshot. v1: warn when a deterministic or rollback session
  loads a plugin. Later: save, load and hash callbacks (would use snapshot format 4 or the next free one).
- **Network fingerprint.** Plugin components and their versions must be part of it.
- **Threads.** All calls on the main thread in v1.
- **Reload.** Restart the host; no hot reload in v1.

### Decisions needed

1. Is it required that a plugin builds without the engine source? (yes: B; no: A)
2. First use case: Lua-callable kernels (recommended) or native components?
3. Is web and iOS support required in the first release? (recommended: design for it, ship desktop first)

## Wave 4: #480 implementation (assuming B)

| Stage | Contents | Accepted when | Size |
| --- | --- | --- | --- |
| P1 | C header, loader, Lua function registration, buffer type, sample plugin | Sample loads and is called from Lua on Windows and Linux; wrong version and missing symbol give clear errors | M |
| P2 | `build.plugins` in `project.n2proj`; n2build builds and packages (`n2player-files.txt`) | A packaged Windows and Linux game runs its plugin; a project without plugins is unchanged | M |
| P3 | Editor host opt-in and trust gate; protocol minor 1.37.0 (1.36.0 went to build.icon); frontend prompt | Without the flag nothing loads and the editor says why | M |
| P4 | Native components | Save, load, inspect and replicate; a missing plugin loses no data | L |
| P5 | Android `.so`, static linking for web and iOS | The sample runs under the web and Android CI jobs | M |
| P6 | Rollback hooks | Rollback test with a stateful plugin | M |

A benchmark of one kernel in Lua against the plugin belongs in P1, so the gain is measured early. Each stage ships docs.

## Maintainer verification: #422 and #149

Both need a person and hardware. Preparation an agent can do first:

- Add Firefox and WebKit to the Playwright web smoke (`scripts/web-browser-smoke.mjs` runs Chromium only). This covers
  load and drawing errors; it does not cover audible audio, touch, gamepads or real Safari.
- Add the #478 "not verified" list to `docs/web-checklist.html` and the live-host checklist: turned and masked UI,
  synthetic bold and italic, blur, warp, soft bodies, UI navigation with real devices, the new inspector fields and the
  hidden shader parameters. Use `samples/features-445` as the test project.
- Refresh `proposals/live-host-verification-149.md`, written at `308f4f8b`, for protocol 1.35.0.

One sitting, in this order: GPU PC with the Electron editor (#149 steps 1 and 4), browsers on the same PC and a phone
(#422), then ssh and TLS from a second machine (#149 steps 2 and 3). File one issue per failure. macOS, iOS and a real
Android device stay open until the hardware exists.

#149 item 4 (`DeleteAsset`, not in the protocol): recommend "do nothing" until orphaned `.meta` files are a real
nuisance; record that on the issue so only verification remains.

## #424: threaded web artifact

The write-up it asks for exists (`proposals/web-threads-424.md`), and it recommends not building yet. Remaining and cheap:
run the physics bench natively at 1, 2 and 4 workers (upper bound of the gain) and read per-step frame timings from the
Chromium job. Revisit only if physics or software rendering is most of a frame in a non-deterministic game. The
single-threaded, header-free artifact stays the default.

## Outside this repository

EpicNicks/N2Engine-Electron-Frontend#88 (built game fails to start without `PhysXGpu_64.dll`) is still open, and engine
#481 fixes it. Rebuild the game with an engine at `fdc953a7` or later, then close it. The new workflow steps ran in the
master run above only as part of a green run; their individual output was not read for this plan.
