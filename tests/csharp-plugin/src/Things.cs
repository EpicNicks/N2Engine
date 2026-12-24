using System.Runtime.CompilerServices;
using N2;
using N2.Native;

/// <summary>A member of every kind. harness.c has the same struct.</summary>
struct Heat() : IEntityComponent<Heat>
{
    public enum Mode { Cold, Warm, Hot }

    public float Degrees = 20;
    public bool On = true;
    public int Count = 5;
    public Mode Now = Mode.Warm;
    public Float2 Two = new(1, 2);
    public Float3 Three = new(1, 2, 3);
    public Float4 Four = new(1, 2, 3, 4);
    public Float4 Glow = new(1, 0.5f, 0, 1);
    public Float4 Turn = new(0, 0, 0, 1);
    public Entity Source;
    public AssetId Skin;

    public static string TypeName => "Heat";

    public static void Describe(EntityFields<Heat> fields)
    {
        fields.Add("degrees", (ref h) => ref h.Degrees);
        fields.Add("on", (ref h) => ref h.On);
        fields.Add("count", (ref h) => ref h.Count);
        fields.Add("now", (ref h) => ref h.Now);
        fields.Add("two", (ref h) => ref h.Two);
        fields.Add("three", (ref h) => ref h.Three);
        fields.Add("four", (ref h) => ref h.Four);
        fields.AddColor("glow", (ref h) => ref h.Glow);
        fields.AddRotation("turn", (ref h) => ref h.Turn);
        fields.Add("source", (ref h) => ref h.Source);
        fields.Add("skin", (ref h) => ref h.Skin);
    }
}

/// <summary>A mark: no members, so nothing to describe</summary>
struct Frozen : IEntityComponent<Frozen>
{
    public static string TypeName => "Frozen";
}

struct Unregistered : IEntityComponent<Unregistered>
{
    public Entity Value;
    public static string TypeName => "Unregistered";
}

static unsafe class Things
{
    /// <summary>The engine's own structs have to lie as in C: the size, and the last member where the types are mixed</summary>
    public static Result Layout(Arguments arguments)
    {
        Same<Entity, n2_entity>();
        Same<AssetId, n2_asset_id>();
        Same<Position, n2_position>();
        Same<Rotation, n2_rotation>();
        Same<Scale, n2_scale>();
        Same<Velocity, n2_velocity>();
        Same<Lifetime, n2_lifetime>();
        Same<Tint, n2_tint>();
        Same<Parent, n2_parent>();
        Same<Look, n2_look>();
        Same<Sprite, n2_sprite>();
        Same<Networked, n2_networked>();
        Same<Body, n2_body>();
        Same<BodyShape, n2_body_shape>();
        Same<Steering, n2_steering>();
        Same<Seek, n2_seek>();
        Same<Flee, n2_flee>();
        Same<NearEntity, n2_near_entity>();

        var parent = new Parent { Scale = new Scale(1, 2, 3) };
        Expect(((n2_parent*)&parent)->scale.z == 3 && ((n2_parent*)&parent)->rotation.w == 1);
        var sprite = new Sprite { SortingOrder = 7, Circle = true };
        Expect(((n2_sprite*)&sprite)->circle == 1 && ((n2_sprite*)&sprite)->additive == 0 && ((n2_sprite*)&sprite)->sorting_order == 7);
        Expect(((n2_sprite*)&sprite)->region_size[1] == 1 && ((n2_sprite*)&sprite)->pivot[0] == 0.5f);
        var shape = new BodyShape { Kind = BodyShapeKind.Capsule, Offset = new Float3(1, 2, 3) };
        Expect(((n2_body_shape*)&shape)->offset[2] == 3 && ((n2_body_shape*)&shape)->height == 2 && ((n2_body_shape*)&shape)->kind == 1);
        var steering = new Steering { Plane = SteerPlane.Space };
        Expect(((n2_steering*)&steering)->plane == 2 && ((n2_steering*)&steering)->look_ahead == 1);
        var seek = new Seek { Entity = new Entity(1, 2) };
        Expect(((n2_seek*)&seek)->entity.generation == 2 && ((n2_seek*)&seek)->stopping_distance == 0.1f);
        var flee = new Flee();
        Expect(((n2_flee*)&flee)->distance == 10);
        var networked = new Networked { Jump = 4 };
        Expect(((n2_networked*)&networked)->jump == 4 && ((n2_networked*)&networked)->priority == 1);
        Expect(new Rotation() is { W: 1 } && new Scale() is { Z: 1 } && new Lifetime().Seconds == 1 && new Tint().A == 1 && new Body().Radius == 0.5f);
        return true;
    }

    private static void Expect(bool holds, [CallerArgumentExpression(nameof(holds))] string what = "")
    {
        if (!holds) throw new InvalidOperationException("not true: " + what);
    }

    private static void Same<T, TRaw>() where T : unmanaged where TRaw : unmanaged => Expect(sizeof(T) == sizeof(TRaw), typeof(T).Name);

    /// <summary>Run by harness.c on several threads at once: every entity cools by its velocity, and each chunk leaves garbage</summary>
    private static void Cool(Chunk chunk)
    {
        var heat = chunk.Write<Heat>();
        var velocity = chunk.Read<Velocity>();
        var frozen = new List<string>();
        for (var i = 0; i < chunk.Count; ++i)
        {
            heat[i].Degrees -= velocity[i].X * chunk.DeltaTime;
            if (heat[i].Degrees < 0) frozen.Add($"{chunk.Entities[i].Slot}");
        }
        if (chunk.Worker == 0 && frozen.Count > 0) GC.Collect();
        foreach (ref var one in heat)
        {
            if (one.Degrees < 0) one.Count = frozen.Count;
        }
    }

    /// <summary>Every command, by the slot of the first entity</summary>
    private static void Change(Chunk chunk)
    {
        var first = chunk.Entities[0];
        switch (first.Slot)
        {
            case 1:
                chunk.Create(new EntityValues { new Position(1, 2, 3), new Heat() }, 2);
                chunk.Set(first, new Tint(1, 0, 0));
                chunk.Remove<Heat>(first);
                chunk.Destroy(chunk.Entities[1]);
                break;
            case 2: throw new InvalidOperationException("a system's message");
            case 3: chunk.Write<Velocity>(); break;
            case 4: Engine.Log("from a system"); break;
            case 5: _ = new GameObject(1).Position; break;
            case 6: chunk.Set(first, new Unregistered { Value = first }); break;
            case 7: chunk.Set(default, new Heat()); break; // the harness refuses it
        }
    }

    public static void Add(Plugin plugin)
    {
        plugin.AddEntityComponent<Heat>();
        plugin.AddEntityComponent<Frozen>();
        plugin.AddSystem(new EntitySystem("Cool", Cool) { Order = 5 }.Writes<Heat>().Reads<Velocity>().Without<Frozen>());
        plugin.AddSystem(new EntitySystem("Change", Change) { Stage = Stage.Frame, Serial = true }.Reads<Heat>().Without("other.Asleep"));
        plugin.AddState(new Score());
    }
}

/// <summary>What the plugin keeps beside its components</summary>
sealed class Score : IPluginState
{
    public static long Points;

    public void SaveState(StateWriter writer) => writer.Write(Points);
    public void LoadState(ref StateReader reader) => Points = reader.ReadInt64();
}

/// <summary>A component that hashes its state itself</summary>
sealed class Hashed : Component, IComponent<Hashed>, IComponentState, IStateHash
{
    private int _value = 21;

    public static string TypeName => "Hashed";

    public void SaveState(StateWriter writer) => writer.Write(_value);
    public void LoadState(ref StateReader reader) => _value = reader.ReadInt32();
    public ulong HashState() => (ulong)_value * 2;
}
