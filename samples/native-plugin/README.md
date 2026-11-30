# native-plugin

A sample native plugin (issue #480): `sum`, `sum_squares` and `saxpy` over the `f32` buffers a script makes with
`Buffer.New`. Reference: [`docs/scripting-lua.html#native-plugins`](../../docs/scripting-lua.html#native-plugins).

## Building it

It needs a C compiler and `plugins/include/n2plugin.h`, nothing else of the engine:

```sh
cmake -S samples/native-plugin -B build-sample-plugin -DCMAKE_BUILD_TYPE=Release
cmake --build build-sample-plugin --config Release
```

## Using it

In the editor, put the library in the project's `plugins/n2sample/bin/<system>-<arch>/` folder, list it in
`project.n2proj` (`"build": {"plugins": ["n2sample"]}`) and start the play host with `--allow-plugins`
([`docs/logging-and-editor.html#host-plugins`](../../docs/logging-and-editor.html#host-plugins)). No player loads plugins
yet. A program can also load one itself, with `Plugins::PluginRegistry::Instance().Load(absolutePath)`. Then a script
can call it:

```lua
local sample = Plugins.Get("n2sample")
if sample then
    local values = Buffer.New("f32", 1000)
    values:Fill(2)
    print(sample.sum(values)) --> 2000.0
end
```

`engine_tests` builds this source both as a library it loads and linked into itself (`NativePlugin*Test.*`).
