using N2Sample;

namespace N2;

static partial class PluginMain
{
    private static partial string Name => "n2cstest";
    private static partial string Version => "2.5";

    private static partial void Register(Plugin plugin)
    {
        plugin.Add<Follower>();
        plugin.Add<Dice>();
        plugin.Add<Everything>();
        plugin.Add<Broken>();
        plugin.AddFunction("layout", Layout.Copy);
        plugin.AddFunction("half", static arguments => arguments.IsNil(0) ? default(Result) : arguments.Number(0) / 2);
        plugin.AddFunction("not", static arguments => !arguments.Bool(0));
    }
}
