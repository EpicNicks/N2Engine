// A sample native plugin in C# (docs/scripting-lua.html#native-csharp): two component types written as classes, and a function
// for Lua. samples/native-plugin-cpp has the same two components in C++.
using N2Sample;

namespace N2;

static partial class PluginMain
{
    private static partial string Name => "n2samplecs";
    private static partial string Version => "1.0";

    private static partial void Register(Plugin plugin)
    {
        plugin.Add<Follower>();
        plugin.Add<Dice>();
        // Plugins.Get("n2samplecs").sum(Buffer.New("f32", 100))
        plugin.AddFunction("sum", static arguments =>
        {
            var sum = 0.0;
            foreach (var value in arguments.Buffer<float>(0)) sum += value;
            return sum;
        });
    }
}
