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
        Things.Add(plugin); // before Broken, whose class can be registered once: harness.c starts the plugin without entities first
        plugin.Add<Dice>();
        plugin.Add<Everything>();
        plugin.Add<Broken>();
        plugin.Add<Reach>();
        plugin.Add<Hashed>();
        plugin.AddFunction("entity_layout", Things.Layout);
        plugin.AddFunction("score", static arguments => Score.Points = arguments.Integer(0));
        plugin.AddFunction("layout", Layout.Copy);
        plugin.AddFunction("half", static arguments => arguments.IsNil(0) ? default(Result) : arguments.Number(0) / 2);
        plugin.AddFunction("not", static arguments => !arguments.Bool(0));
        plugin.AddFunction("setting", static _ =>
        {
            Engine.Log(string.Join(", ", new[] { "appId", "empty", "absent" }.Select(static key => Engine.Setting(key) switch { null => "not set", "" => "empty", var text => text })));
            return default;
        });
        plugin.AddFunction("post", static _ => Engine.PostEvent("closed", "gr\u00fcn"));
        plugin.AddFunction("profile", static _ =>
        {
            uint name = Engine.ProfileName("four");
            Engine.ProfileCounter(name, 100.0);
            Engine.ProfileBegin(name);
            Engine.ProfileEnd();
            return true;
        });
        plugin.AddFunction("post_full", static _ => Engine.PostEvent("full"));
        plugin.AddFunction("platform", static _ => Engine.Platform() is { } platform ? (long)platform.kind : default(Result));
        plugin.AddFunction("later", static _ => { Later(); return default; });
    }
}
