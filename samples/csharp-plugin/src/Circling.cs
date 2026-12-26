using N2;

namespace N2Sample;

/// <summary>An entity component (docs/entities.html#plugins): what has it flies in circles. A Crowd whose components name
/// "n2samplecs.Circling" makes a flock.</summary>
struct Circling() : IEntityComponent<Circling>
{
    public float Turn = 1; // radians a second

    public static string TypeName => "Circling";

    public static void Describe(EntityFields<Circling> fields) => fields.Add("turn", (ref c) => ref c.Turn);

    /// <summary>The system: turns each velocity about the up axis. The engine's own then moves the entity by it. Called for many
    /// entities at a time, on several threads at once: it touches its arrays and nothing else.</summary>
    public static readonly EntitySystem Circle = new EntitySystem("Circle", static chunk =>
    {
        var velocity = chunk.Write<Velocity>();
        var circling = chunk.Read<Circling>();
        for (var i = 0; i < velocity.Length; ++i)
        {
            var (sine, cosine) = MathF.SinCos(circling[i].Turn * chunk.DeltaTime);
            var before = velocity[i];
            velocity[i].X = before.X * cosine + before.Z * sine;
            velocity[i].Z = before.Z * cosine - before.X * sine;
        }
    }).Writes<Velocity>().Reads<Circling>();
}
