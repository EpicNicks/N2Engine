# The player cache: one compiled desktop player shared by every project that compiles the same

Status (2026-12-10): asked for by the owner, who also asked for it to be built. Read against master `8c0334e2`. It amends
decision D3 of `build-targets-design.md` (below, section 6). Stage 1 is the pull request this file arrives in.

## 1. The problem

A desktop game package is a player executable, its runtime libraries and the game's pack. The game's data is never
compiled: scripts are Lua, assets are files, the pack is a zip. Yet every project compiles the whole engine once, because
`buildKey()` (`tools/n2build/lib/build.mjs`) puts the project's absolute path into the name of its build tree, and every
build, however small its change, needs the compiler installed, because `n2build build` checks the toolchains first and
runs `cmake --build` every time.

Measured on the owner's machine (2026-12-10): six games in `E:\Code\N2Engine Projects`, none with `build.modules`, none
with `build.plugins`, all with the same Windows settings. Their six players would be the same program.

## 2. What decides the player's bytes

The desktop player (`players/desktop`) reads its game at run time. What changes the compiled program, for a desktop
target, is only:

| Input | Where it comes from | Why |
|---|---|---|
| The target and configuration | `--target`, `--config` or `build.targets.<t>.config` | different build |
| The CMake options | the descriptor's `cmake.options` and `configs`, plus `toolchainOptions` (the Vulkan SDK present or absent) | different build |
| The module list | `build.modules` with `build.targets.<t>.modules` over it (`readModuleList`) | which engine code is built (stripping) |
| Strict floating point | `N2ENGINE_STRICT_FP` from `resolveStrictFp`, and `build.strictFp`, which CMake also reads | a compiler flag |
| The Windows icon | `build.icon` / `build.targets.windows.icon`, compiled in through `app.rc` | a resource in the executable |
| The engine's source | the engine checkout's commit and its local changes | different code |
| The descriptor's CMake section | `cmake` of `target.json` (a private target's toolchain file and source folder included) | different build |

What does not: the project's path, its name (the executable is renamed when it is packaged), its scripts, scenes, assets
and shaders (all in the pack), the pack format, the renderer the game picks (read at start-up), `physics.gpu` (which only
decides whether PhysX's GPU library is copied into the package), and native plugins on the desktop, which are separate
libraries the player loads at start-up (`pluginMode` is `libraries`). On Linux and macOS the icon is read from the pack at
run time (`lib/icon.mjs`), so it is not an input there.

`N2ENGINE_PROJECT` is a configure argument, but on the desktop it is read only for the module list, `build.strictFp` and
the module check at link time (`cmake/N2EngineModules.cmake`, `players/desktop/CMakeLists.txt`); the first two are in the
table, and the check is the same one the cook runs (section 3.3).

## 3. Design

### 3.1 The key

`playerKey` hashes (SHA-256, 16 hex digits) one JSON object: a format number, the target, the configuration, the resolved
CMake options, the module list, `build.strictFp`, the descriptor's `cmake` section, the engine state, and for Windows the
icon's pixels. The key is named `<target>-<config>-<hash>`.

The engine state is the checkout's commit plus, when the tree has local changes, a hash of `git diff HEAD --binary` and of
the names, sizes and modification times of the untracked (not ignored) files a build could read: sources, headers, CMake
files, shaders, resources (`buildReads`). So a checkout with uncommitted engine edits still caches, under a key of its own,
and a change to it makes a new key, while a log or note left in the checkout (CI writes `ldd.txt` there) does not. An
engine that is not a git checkout has no state, and then the cache is off: n2build cannot tell one engine version from
another.

A private target whose descriptor names `cmake.sourceDir` or `cmake.toolchainFile` compiles files from its own folder,
outside the engine checkout, which the engine state cannot see; such a target is not cached.

### 3.2 The cache

One folder per machine, outside every project:

- `N2BUILD_PLAYER_CACHE` when it is set to an absolute path;
- Windows: `%LOCALAPPDATA%\N2Engine\players` (local, not roaming: a Windows entry with PhysX's GPU library is about
  450 MB), else `%APPDATA%\N2Engine\players`;
- elsewhere: `$XDG_CACHE_HOME/n2engine/players`, else `~/.cache/n2engine/players`.

An entry is `<key>/`: the files `n2player-files.txt` lists (the player first), the list itself, and `player.json` (the
key's inputs, without local paths; each file's name and size; when it was built and last used). An entry is written into
a temporary folder beside it and renamed into place, so a half-written entry is never read; a lookup also checks that
every listed file is there with its size. After a store, the least recently used entries beyond 4 are removed.

### 3.3 The build

For a desktop target built on this machine (not in GitHub Actions), `n2build build`:

1. reads the project, checks plugins and physics as now, and probes the toolchains (the probe decides the Vulkan option);
2. works out the key and looks the entry up, unless `--rebuild-engine` is given;
3. **hit**: no configure, no compile. A missing compiler is a warning, not an error, unless a native plugin of the project
   must be compiled. The module check that the player's link step would have run is run by n2build (the cook runs it for a
   pack; for `--pack folder` n2build runs it itself). The package is made from the entry;
4. **miss** (or `--rebuild-engine`): the build as today, in the project's own tree; then the player is stored under the
   key. A store that fails is a warning: the package is already made.

`--dry-run` says which of the two it would do. The JSON result gains `player` (`cached` or `compiled`) and `playerKey`; the
package marker gains `playerKey`.

### 3.4 Not changed

- Web, Android, iOS and GitHub Actions builds: the web and iOS builds put the pack inside what they compile, and Android's
  Gradle build owns its tree. They build as today.
- The project's build tree, used on a miss, is still per project, so a miss after an engine update still recompiles only
  what changed in that project's tree.
- `n2build run --no-build`, `cook`, `plugins`, `doctor`.

## 4. Stages

1. **This pull request.** `lib/player-cache.mjs`; the build flow above; `--rebuild-engine`; unit tests (key inputs,
   store and lookup, pruning, a hit with no compiler, a miss that stores, a folder pack's module check); a CI step that
   builds a copy of lua_project from another folder and checks that the result says `cached`; docs
   (`build-targets.html`, `design-decisions.html`).
2. **The editor** (frontend repository): a "Rebuild engine" choice beside Build in the Build Settings panel that passes
   `--rebuild-engine`, and the log line saying whether the player came from the cache. No protocol change: the editor runs
   n2build itself.
3. **Later, if wanted**: the Windows icon written into a copied executable (`UpdateResource`) instead of compiled in, so
   projects with different icons share an entry; a cached engine library for the web and Android trees; prebuilt players
   downloaded per engine release (D3's "later option").

## 5. Risks

- A key that misses an input would ship a stale player. Mitigations: the inputs are listed in section 2 with the files they
  come from; anything the descriptor passes to CMake is in the key wholesale; `--rebuild-engine` is the way out; a test fails
  if a new `planBuild` configure argument appears that the key does not cover.
- A compiler upgrade does not change the key. The old player is still a valid program; `--rebuild-engine` replaces it.
- Disk: up to 4 entries. The limit is a constant for now.

## 6. Decision D3, amended

D3 (2026-11-10) said the final game is always a full build from source. With this design the final game is still compiled
from source, with its own module list, on the building machine; what changes is that a compiled player is reused for
another project or a later build whose inputs are the same, instead of being compiled again. Asked for by the owner on
2026-12-10: "caching a build that is stripped a certain way so that each consecutive rebuild for that project only has to
recompile if certain flags are turned on or the user selects to force recompile engine".
