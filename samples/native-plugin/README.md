# native-plugin

A sample native plugin (issue #480): `sum`, `sum_squares` and `saxpy` over the `f32` buffers a script makes with
`Buffer.New`. Reference: [`docs/scripting-lua.html#native-plugins`](../../docs/scripting-lua.html#native-plugins).

It also registers a component, `n2sample.Spinner`, which turns an `angle` by `speed` degrees a second and counts the
whole `turns`; the other fields show the remaining kinds. Add it to an object by that type name once the plugin is
loaded. Reference: [`docs/scripting-lua.html#native-components`](../../docs/scripting-lua.html#native-components).

## Building it

It needs a C compiler and `plugins/include/n2plugin.h`, nothing else of the engine:

```sh
cmake -S samples/native-plugin -B build-sample-plugin -DCMAKE_BUILD_TYPE=Release
cmake --build build-sample-plugin --config Release
```

## Using it

No player and no editor host loads plugins yet: a program loads one itself, with
`Plugins::PluginRegistry::Instance().Load(absolutePath)`. Then a script can call it:

```lua
local sample = Plugins.Get("n2sample")
if sample then
    local values = Buffer.New("f32", 1000)
    values:Fill(2)
    print(sample.sum(values)) --> 2000.0
end
```

`engine_tests` builds this source both as a library it loads and linked into itself (`NativePlugin*Test.*`).
