# N2Engine

A C++23 game engine: Windows (MSVC), Linux (x86_64, arm64), web (Emscripten), Android and Apple players, with CMake. The
editor frontend is a separate repository, EpicNicks/N2Engine-Electron-Frontend.

## Build and test

CI is the compiler: on the maintainer's machine, do not build the engine unless asked. Push a branch, open a pull request
and read `.github/workflows/tests.yml`'s checks. The same commands locally (full list of options: `docs/testing.html`):

```sh
cmake -S . -B build -DN2ENGINE_BUILD_TESTS=ON
cmake --build build --config Debug --parallel
ctest --test-dir build --build-config Debug --output-on-failure
```

- MSVC Debug registers `engine_tests` as four shards (`ctest -R engine_tests` runs them all).
- One test: `build/bin/Debug/engine_tests.exe --gtest_filter=SceneStorageTest.*` (Linux: `build/bin/engine_tests`).
- ctest hides a passing test's output; run the executable to read what it prints.
- A pull request that changes only `docs/`, root `*.md` or `orchestrator/*.md` skips the build jobs.
- A pull request with merge conflicts runs no checks at all.
- Web size limits are in `web/budgets.json`. CI warns when one is exceeded; that does not block a merge, but report it.
  Raising one needs the owner's approval.

## Docs

- `docs/*.html` describe how the engine behaves. A change to behaviour, a version, a setting, a limit or a test updates
  the matching page in the same pull request. Check statements against the code, not against other pages.
- After the last page edit, rebuild the search index: `node docs/tools/build-search-index.mjs` (the docs deployment fails
  on a stale one). Conventions: `docs/README.md`.

## Version numbers

These are taken strictly one after another. Check the code and the handoff before taking the next one.

- Editor protocol: `editor-server/protocol/protocol.json` (`version`). A change needs the generators in
  `editor-server/protocol/generators` run and their output committed; CI fails otherwise.
- Rollback snapshot format: `kSnapshotFormat` in `engine/src/network/RollbackWorld.cpp`.
- Network wire versions: `docs/netcode.html`.

## Working notes

- `orchestrator/CONTINUE.md` is the live handoff (newest "Current state" section first) and ends with the standing rules.
  `orchestrator/project-memory/pending-minor-defects.md` is the progress log, newest entries last.
- Commits and pull requests carry no attribution lines (no `Co-Authored-By`, no "Generated with" footer).
- Line endings follow `.gitattributes`; `external/` is vendored and kept as upstream ships it.
