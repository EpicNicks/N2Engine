# native-plugin

A sample native plugin (issue #480): `sum`, `sum_squares` and `saxpy` over the `f32` buffers a script makes with
`Buffer.New`. Reference: [`docs/scripting-lua.html#native-plugins`](../../docs/scripting-lua.html#native-plugins).

It also registers a component, `n2sample.Spinner`, which turns an `angle` by `speed` degrees a second and counts the
whole `turns`; the other fields show the remaining kinds. Add it to an object by that type name once the plugin is
loaded. Reference: [`docs/scripting-lua.html#native-components`](../../docs/scripting-lua.html#native-components).

A second component, `n2sample.Mover`, uses the world table its callbacks get: it moves its object by `velocity` units a
second and finds the child named `target`, keeps its handle across frames, and lifts it to `lift` (a new child of that
name is found again once the first is destroyed). Reference:
[`docs/scripting-lua.html#native-world`](../../docs/scripting-lua.html#native-world).

A third, `n2sample.Counter`, counts the physics and pointer events its object gets (collisions and triggers in 3D and
2D, clicks, hovering). It is registered only by an engine whose `engine_features` say it calls those events. Reference:
[`docs/scripting-lua.html#native-events`](../../docs/scripting-lua.html#native-events).

A fourth, `n2sample.Dice`, rolls a die of `sides` faces every fixed step into `last`. Its random stream lives in its
instance, not in a field, and its `save_instance` and `load_instance` callbacks (12 little-endian bytes, one write; no
`hash_instance`, so the engine hashes those bytes) put it in rollback snapshots and the state hash, so a rollback rolls
the same numbers again. It sets them only when `engine_features` has `N2_FEATURE_COMPONENT_STATE`. Reference:
[`docs/netcode.html#component-state`](../../docs/netcode.html#component-state).

Another plugin reaches these components' fields through its world table, and a script through
`gameObject:GetComponent("n2sample.Spinner")` (`spinner.speed = 90`). Reference:
[`docs/scripting-lua.html#native-fields`](../../docs/scripting-lua.html#native-fields).

## Building it

It needs a C compiler and `plugins/include/n2plugin.h`, nothing else of the engine:

```sh
cmake -S samples/native-plugin -B build-sample-plugin -DCMAKE_BUILD_TYPE=Release
cmake --build build-sample-plugin --config Release
```

## Using it

In a game, copy this folder's `CMakeLists.txt` and `src/` to the project's `plugins/n2sample/`, and list it in
`project.n2proj`: `"build": { "plugins": ["n2sample"] }`. `n2build`, given `--allow-plugins`, then builds and packages it (a library beside a
desktop player or in an Android app, linked into the web and iOS players), and the player loads it (to run the project
without packaging, or to use it in the editor, `n2build plugins --allow-plugins` builds the library into
`plugins/n2sample/bin/<system>-<arch>/`; see the reference). The editor
host loads them from that folder only when it is started with `--allow-plugins`
([`docs/logging-and-editor.html#host-plugins`](../../docs/logging-and-editor.html#host-plugins)). A program can also
load one itself, with `Plugins::PluginRegistry::Instance().Load(absolutePath)`. A script calls it:

```lua
local sample = Plugins.Get("n2sample")
if sample then
    local values = Buffer.New("f32", 1000)
    values:Fill(2)
    print(sample.sum(values)) --> 2000.0
end
```

`engine_tests` builds this source both as a library it loads and linked into itself (`NativePlugin*Test.*`).
