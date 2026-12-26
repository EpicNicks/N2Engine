# csharp-plugin

A sample native plugin written in C#: component types as classes, compiled to a native library by .NET's NativeAOT, with the
binding in [`plugins/csharp`](../../plugins/csharp). Reference:
[`docs/scripting-lua.html#native-csharp`](../../docs/scripting-lua.html#native-csharp).

- `n2samplecs.Follower` moves its object towards the object named `target` until it is `stopDistance` away.
- `n2samplecs.Dice` rolls a die of `sides` faces every fixed step. `SaveState` and `LoadState` put its random stream in
  rollback snapshots.
- `n2samplecs.Circling` is an entity component, and `Circle` the system that makes what has it fly in circles, on several
  threads ([`docs/entities.html#plugins-csharp`](../../docs/entities.html#plugins-csharp)). Put `n2samplecs.Circling` in a
  Crowd's `components` for a flock.
- `Plugins.Get("n2samplecs").sum(buffer)` adds up an `f32` buffer.

[`samples/native-plugin-cpp`](../native-plugin-cpp/README.md) has the same in C++.

## Building it

It needs the .NET SDK (`plugins/csharp/global.json` says which) and a C compiler with its linker:

```sh
cmake -S samples/csharp-plugin -B build-sample-plugin-cs -DCMAKE_BUILD_TYPE=Release
cmake --build build-sample-plugin-cs --config Release
```

## Using it

In a game, copy this folder to the project's `plugins/n2samplecs/`, and list it in `project.n2proj`:
`"build": { "plugins": ["n2samplecs"] }`. The rest is as for the C sample ([`samples/native-plugin`](../native-plugin/README.md)).
A web or iOS game can hold one plugin written in C#. For Android and iOS see
[`docs/android.html#plugins-csharp`](../../docs/android.html#plugins-csharp) and
[`docs/apple.html#plugins-csharp`](../../docs/apple.html#plugins-csharp).
