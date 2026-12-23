# native-plugin-cpp

A sample native plugin written in C++ (issue #563): component types as classes, with the header-only
[`plugins/include/n2plugin.hpp`](../../plugins/include/n2plugin.hpp) over the C interface. Reference:
[`docs/scripting-lua.html#native-cpp`](../../docs/scripting-lua.html#native-cpp).

- `n2samplecpp.Follower` moves its object towards the object named `target` until it is `stopDistance` away. It keeps the
  target's handle across frames and looks for the name again once that object is destroyed.
- `n2samplecpp.Dice` rolls a die of `sides` faces every fixed step. Its random stream is a plain member that `SaveState`
  and `LoadState` put in rollback snapshots.
- `n2samplecpp.Launcher` fires a ball, or a copy of `prefab`, along `direction` when the input action `action` begins and
  nothing is nearer than `clearance`. It shows input, a raycast, making objects and the engine's own components.
- `n2samplecpp.Circling` is an entity component, and `n2samplecpp.Circle` the system that turns what has it. Add a `Crowd`
  to an object, give it a velocity, and name `n2samplecpp.Circling` in its `components`
  ([`docs/entities.html#plugins`](../../docs/entities.html#plugins)).

## Building it

It needs a C++20 compiler and the two headers in `plugins/include`, nothing else of the engine:

```sh
cmake -S samples/native-plugin-cpp -B build-sample-plugin-cpp -DCMAKE_BUILD_TYPE=Release
cmake --build build-sample-plugin-cpp --config Release
```

## Using it

In a game, copy this folder's `CMakeLists.txt` and `src/` to the project's `plugins/n2samplecpp/`, and list it in
`project.n2proj`: `"build": { "plugins": ["n2samplecpp"] }`. The rest is as for the C sample
([`samples/native-plugin`](../native-plugin/README.md)), which also shows functions that Lua calls.

`engine_tests` builds this source both as a library it loads and linked into itself (`CppPluginTest.*`).
