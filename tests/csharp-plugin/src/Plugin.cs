using N2Sample;

namespace N2;

static partial class PluginMain
{
    private static partial string Name => "n2cstest";
    private static partial string Version => "2.5";

    // After the call has returned: with no thread in a web page, its event loop goes on with it
    private static async void Later()
    {
        await Task.Delay(20);
        Engine.Log(await Task.Run(() => "later"));
    }

    private static partial void Register(Plugin plugin)
    {
        plugin.Add<Follower>();
        plugin.Add<Dice>();
        plugin.Add<Everything>();
        plugin.Add<Broken>();
        plugin.AddFunction("layout", Layout.Copy);
        plugin.AddFunction("half", static arguments => arguments.IsNil(0) ? default(Result) : arguments.Number(0) / 2);
        plugin.AddFunction("not", static arguments => !arguments.Bool(0));
        plugin.AddFunction("later", static _ => { Later(); return default; });
    }
}
