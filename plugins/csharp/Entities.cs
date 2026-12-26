// Entities (docs/entities.html#plugins): many simple things beside a scene's objects. Each is a handle and a set of plain structs,
// which lie in arrays that systems walk. A plugin describes structs of its own and systems over them:
//
//   struct Heat() : IEntityComponent<Heat>
//   {
//       public float Degrees = 20;                      // the initial values are the fields' defaults
//
//       public static string TypeName => "Heat";        // the entity component "<plugin>.Heat"
//       public static void Describe(EntityFields<Heat> fields) => fields.Add("degrees", (ref h) => ref h.Degrees);
//   }
//
//   plugin.AddEntityComponent<Heat>();
//   plugin.AddSystem(new EntitySystem("Cool", static chunk =>
//   {
//       foreach (ref var heat in chunk.Write<Heat>()) heat.Degrees -= chunk.DeltaTime;
//   }).Writes<Heat>().Reads<Velocity>());
//
// SEVERAL CALLS OF A SYSTEM RUN AT ONCE, ON DIFFERENT THREADS. It may touch its Chunk, the chunk's arrays, and data nobody writes
// meanwhile, and calls nothing else of the engine; the classes here throw an EngineException when it does.
//
// A component's callbacks reach the entities of their object's scene through Self.Entities.
using System.Collections;
using System.Runtime.CompilerServices;
using N2.Native;

namespace N2;

/// <summary>An entity's handle. It can be kept: once the entity is gone it names nothing, and never another entity.</summary>
public readonly record struct Entity(uint Slot, uint Generation)
{
    /// <summary>Whether it names one at all; the entity may be gone all the same</summary>
    public bool Exists => Generation != 0;

    internal n2_entity Raw => new() { slot = Slot, generation = Generation };
}

/// <summary>An asset, for a member of an entity component: Engine.FindAsset gives it, and default is none</summary>
public readonly record struct AssetId
{
#pragma warning disable CS0649 // the engine writes them
    private readonly uint _a, _b, _c, _d;
#pragma warning restore CS0649
    public bool Exists => (_a | _b | _c | _d) != 0;
}

/// <summary>Members for entity components, whose numbers are floats</summary>
public record struct Float2(float X, float Y);

public record struct Float3(float X, float Y, float Z)
{
    public static Float3 operator +(Float3 a, Float3 b) => new(a.X + b.X, a.Y + b.Y, a.Z + b.Z);
    public static Float3 operator -(Float3 a, Float3 b) => new(a.X - b.X, a.Y - b.Y, a.Z - b.Z);
    public static Float3 operator *(Float3 a, float s) => new(a.X * s, a.Y * s, a.Z * s);
}

public record struct Float4(float X, float Y, float Z, float W);

/// <summary>What Plugin.AddEntityComponent asks of a struct. It is copied as bytes: numbers, bool, enums, the Float types, Entity and
/// AssetId, and no references.</summary>
public interface IEntityComponent<TSelf> where TSelf : unmanaged, IEntityComponent<TSelf>
{
    /// <summary>Letters, digits and '_': the type is "&lt;plugin&gt;.&lt;TypeName&gt;"</summary>
    static abstract string TypeName { get; }

    /// <summary>Adds the fields: what scripts and the editor see. Describe every member: one that is no field is zero in a new
    /// component, whatever the struct says.</summary>
    static virtual void Describe(EntityFields<TSelf> fields) { }
}

// ----- the engine's own components, as they lie in memory (n2plugin.h says more of each) -----

public struct Position(float x, float y, float z) : IEntityComponent<Position>
{
    /// <summary>In the world, also with a Parent</summary>
    public float X = x, Y = y, Z = z;
    public static string TypeName => "Position";
}

public struct Rotation(float x, float y, float z, float w) : IEntityComponent<Rotation>
{
    public Rotation() : this(0, 0, 0, 1) { }
    public float X = x, Y = y, Z = z, W = w;
    public static string TypeName => "Rotation";
}

public struct Scale(float x, float y, float z) : IEntityComponent<Scale>
{
    public Scale() : this(1, 1, 1) { }
    public float X = x, Y = y, Z = z;
    public static string TypeName => "Scale";
}

/// <summary>Units a second: the engine moves the entity by it each fixed tick</summary>
public struct Velocity(float x, float y, float z) : IEntityComponent<Velocity>
{
    public float X = x, Y = y, Z = z;
    public static string TypeName => "Velocity";
}

/// <summary>The engine counts it down and destroys the entity at 0</summary>
public struct Lifetime(float seconds) : IEntityComponent<Lifetime>
{
    public Lifetime() : this(1) { }
    public float Seconds = seconds;
    public static string TypeName => "Lifetime";
}

/// <summary>A Crowd multiplies its colour by it</summary>
public struct Tint(float r, float g, float b, float a = 1) : IEntityComponent<Tint>
{
    public Tint() : this(1, 1, 1) { }
    public float R = r, G = g, B = b, A = a;
    public static string TypeName => "Tint";
}

/// <summary>The entity follows another: each fixed tick the engine writes its Position, Rotation and Scale from these, which are
/// relative to the parent, and destroys it when the parent is gone</summary>
public struct Parent() : IEntityComponent<Parent>
{
    /// <summary>None: position, rotation and scale are in the world</summary>
    public Entity Entity;
    public Position Position;
    public Rotation Rotation = new();
    public Scale Scale = new();
    public static string TypeName => "Parent";
}

/// <summary>The entity is drawn as this mesh, at its Position, Rotation and Scale. No material is lit white.</summary>
public struct Look : IEntityComponent<Look>
{
    public AssetId Mesh;
    /// <summary>Of the first submesh, and so on</summary>
    public AssetId Material, Material2, Material3, Material4;
    public static string TypeName => "Look";
}

/// <summary>The entity is drawn as a flat picture in its x, y plane, in the colour of its Tint: an image, or a plain shape without
/// one</summary>
public struct Sprite() : IEntityComponent<Sprite>
{
    public AssetId Texture;
    public Float2 Size = new(1, 1);
    /// <summary>Where the entity's position is within the size</summary>
    public Float2 Pivot = new(0.5f, 0.5f);
    /// <summary>The part of the texture shown, in uv with v up: its lower left corner, and its size</summary>
    public Float2 RegionOffset;
    public Float2 RegionSize = new(1, 1);
    /// <summary>Lower draws first</summary>
    public int SortingOrder;
    public bool FlipX, FlipY;
    /// <summary>Added to what is behind it, for glows</summary>
    public bool Additive;
    /// <summary>A circle of that size instead of a rectangle</summary>
    public bool Circle;
    public static string TypeName => "Sprite";
}

/// <summary>In a session of a server and clients, the server sends the entity to the clients, which get those from it alone</summary>
public struct Networked() : IEntityComponent<Networked>
{
    /// <summary>The same number on every machine; the server gives it. 0 until then</summary>
    public int Id;
    /// <summary>0: every client has it. Else those whose observer is this near.</summary>
    public float Radius;
    /// <summary>How much sooner than others it goes when not everything fits</summary>
    public float Priority = 1;
    /// <summary>Change it when you put the entity somewhere else, and clients do not show it gliding there</summary>
    public int Jump;
    public static string TypeName => "Networked";
}

/// <summary>How much room the entity takes up: a ball around its Position. Those that steer keep off it, and the queries Near and
/// Raycast go by it.</summary>
public struct Body(float radius) : IEntityComponent<Body>
{
    public Body() : this(0.5f) { }
    public float Radius = radius;
    public static string TypeName => "Body";
}

public enum BodyShapeKind
{
    Box = C.N2_BODY_BOX,
    /// <summary>Standing along its own y axis</summary>
    Capsule = C.N2_BODY_CAPSULE,
}

/// <summary>What the entity is for the queries instead of the ball. It turns with its Rotation; its Scale does not count. Those that
/// steer go by Body alone.</summary>
public struct BodyShape() : IEntityComponent<BodyShape>
{
    public BodyShapeKind Kind;
    /// <summary>Of a box: from its middle to its sides</summary>
    public Float3 HalfExtents = new(0.5f, 0.5f, 0.5f);
    /// <summary>Of a capsule, and its height with the round ends</summary>
    public float Radius = 0.5f;
    public float Height = 2;
    /// <summary>Of its middle from the entity's Position, turned with it</summary>
    public Float3 Offset;
    public static string TypeName => "BodyShape";
}

public enum SteerPlane
{
    /// <summary>In x and z</summary>
    Ground = C.N2_STEER_GROUND,
    /// <summary>In x and y, for 2D games</summary>
    Picture = C.N2_STEER_PICTURE,
    /// <summary>In all three; it does not look ahead there</summary>
    Space = C.N2_STEER_SPACE,
}

/// <summary>The engine sets the entity's Velocity each fixed tick: to where Seek and Flee want it, and past the others with a
/// Body</summary>
public struct Steering() : IEntityComponent<Steering>
{
    public float Speed = 3.5f;
    /// <summary>0: at once</summary>
    public float Acceleration = 20;
    /// <summary>How much room it likes between its Body and another</summary>
    public float Spacing = 0.25f;
    /// <summary>It goes round whom it would run into within so many seconds; 0: it does not</summary>
    public float LookAhead = 1;
    /// <summary>Degrees a second its Rotation turns to where it goes</summary>
    public float TurnSpeed;
    public SteerPlane Plane;
    public static string TypeName => "Steering";
}

public struct Seek() : IEntityComponent<Seek>
{
    public Float3 Target;
    /// <summary>While it is alive, the engine sets Target to where it is</summary>
    public Entity Entity;
    /// <summary>It slows down from this far, and stands from StoppingDistance</summary>
    public float SlowingDistance = 1;
    public float StoppingDistance = 0.1f;
    public static string TypeName => "Seek";
}

public struct Flee() : IEntityComponent<Flee>
{
    public Float3 From;
    /// <summary>As in Seek, for From</summary>
    public Entity Entity;
    /// <summary>Farther away than this it does not mind</summary>
    public float Distance = 10;
    public static string TypeName => "Flee";
}

// ----- describing a component -----

/// <summary>What an entity component adds its fields to: a name and the member, as (ref c) => ref c.Member</summary>
public sealed unsafe class EntityFields<T> where T : unmanaged, IEntityComponent<T>
{
    /// <summary>Where the member of a component is</summary>
    public delegate ref TMember Member<TMember>(ref T component);

    internal readonly List<(string Name, uint Kind, uint Offset)> Described = [];

    /// <summary>A bool, int, enum of int, float, Float2, Float3, Float4, Entity or AssetId</summary>
    public void Add<TMember>(string name, Member<TMember> member) where TMember : unmanaged
    {
        var kind = typeof(TMember) == typeof(bool) ? C.N2_FIELD_BOOL
            : typeof(TMember) == typeof(int) ? C.N2_FIELD_INT
            : typeof(TMember) == typeof(float) ? C.N2_FIELD_FLOAT
            : typeof(TMember) == typeof(Float2) ? C.N2_FIELD_VECTOR2
            : typeof(TMember) == typeof(Float3) ? C.N2_FIELD_VECTOR3
            : typeof(TMember) == typeof(Float4) ? C.N2_FIELD_VECTOR4
            : typeof(TMember) == typeof(Entity) ? C.N2_FIELD_ENTITY
            : typeof(TMember) == typeof(AssetId) ? C.N2_FIELD_ASSET_ID
            : typeof(TMember).IsEnum && sizeof(TMember) == sizeof(int) ? C.N2_FIELD_INT
            : throw new EngineException(-1, $"the field {name}: an entity component has no field of type {typeof(TMember).Name}");
        Add(name, member, kind);
    }

    /// <summary>Red, green, blue and alpha</summary>
    public void AddColor(string name, Member<Float4> member) => Add(name, member, C.N2_FIELD_COLOR);

    /// <summary>A quaternion: x, y, z and w</summary>
    public void AddRotation(string name, Member<Float4> member) => Add(name, member, C.N2_FIELD_QUATERNION);

    private void Add<TMember>(string name, Member<TMember> member, uint kind) where TMember : unmanaged
    {
        T component = default;
        var offset = Unsafe.ByteOffset(ref Unsafe.As<T, byte>(ref component), ref Unsafe.As<TMember, byte>(ref member(ref component)));
        if (offset < 0 || offset > sizeof(T) - sizeof(TMember)) throw new EngineException(-1, $"the field {name} is no member of {typeof(T).Name}");
        Described.Add((name, kind, (uint)offset));
    }
}

/// <summary>The engine's number for T in this process</summary>
internal static unsafe class EntityType<T> where T : unmanaged, IEntityComponent<T>
{
    /// <summary>Memory that never moves: for a plugin's own type the engine writes the number here once the plugin has
    /// loaded</summary>
    public static readonly uint* At = Unknown();

    public static uint Id => TryFind() ? *At : throw new EngineException(C.N2_BAD_VALUE, $"the entity component {T.TypeName} is not registered: "
        + "Plugin.AddEntityComponent does it, and it counts once the plugin has loaded");

    /// <summary>On the engine's thread for one that was not found yet</summary>
    public static bool TryFind()
    {
        if (*At == C.N2_NO_ENTITY_TYPE) *At = Engine.FindEntityType(T.TypeName);
        return *At != C.N2_NO_ENTITY_TYPE;
    }

    private static uint* Unknown()
    {
        var at = (uint*)System.Runtime.InteropServices.NativeMemory.Alloc(sizeof(uint));
        *at = C.N2_NO_ENTITY_TYPE;
        return at;
    }
}

internal static class EngineEntityTypes
{
    private static readonly string[] Names = ["Position", "Rotation", "Scale", "Velocity", "Lifetime", "Tint", "Parent", "Look", "Sprite", "Networked",
        "Body", "BodyShape", "Steering", "Seek", "Flee"];

    public static bool Has(string name) => Array.IndexOf(Names, name) >= 0;

    /// <summary>Looks them all up: a system may name one that its thread cannot ask for. An engine that lacks one only says so when it
    /// is used.</summary>
    public static void Find()
    {
        EntityType<Position>.TryFind();
        EntityType<Rotation>.TryFind();
        EntityType<Scale>.TryFind();
        EntityType<Velocity>.TryFind();
        EntityType<Lifetime>.TryFind();
        EntityType<Tint>.TryFind();
        EntityType<Parent>.TryFind();
        EntityType<Look>.TryFind();
        EntityType<Sprite>.TryFind();
        EntityType<Networked>.TryFind();
        EntityType<Body>.TryFind();
        EntityType<BodyShape>.TryFind();
        EntityType<Steering>.TryFind();
        EntityType<Seek>.TryFind();
        EntityType<Flee>.TryFind();
    }
}

/// <summary>
/// The components a new entity gets: new EntityValues { new Position(0, 5, 0), new Heat() }. It can be kept and used again.
/// </summary>
public sealed unsafe class EntityValues : IEnumerable
{
    private readonly List<(uint Type, int At)> _items = [];
    private byte[] _bytes = new byte[64];
    private int _length;

    public int Count => _items.Count;

    public void Add<T>(in T component) where T : unmanaged, IEntityComponent<T>
    {
        if (_items.Count == (int)C.N2_SYSTEM_MAX_COMPONENTS) throw new EngineException(C.N2_BAD_VALUE, "an entity has too many components");
        var type = EntityType<T>.Id;
        if (_bytes.Length - _length < sizeof(T)) Array.Resize(ref _bytes, Math.Max(_bytes.Length * 2, _length + sizeof(T)));
        Unsafe.WriteUnaligned(ref _bytes[_length], component);
        _items.Add((type, _length));
        _length += sizeof(T);
    }

    /// <summary>To fill it anew without a new object</summary>
    public void Clear()
    {
        _items.Clear();
        _length = 0;
    }

    /// <summary>For the initializer in braces</summary>
    IEnumerator IEnumerable.GetEnumerator() => _items.GetEnumerator();

    /// <summary>For a call that is given no components</summary>
    internal static readonly EntityValues None = [];

    /// <summary>To be held in place for the time of a call, with what Point writes</summary>
    internal byte[] Bytes => _bytes;

    /// <summary>The components as the engine takes them, for room for Count of them</summary>
    internal void Point(n2_entity_value* to, byte* bytes)
    {
        for (var i = 0; i < Count; ++i)
        {
            to[i].type = _items[i].Type;
            to[i].reserved = 0;
            to[i].value = bytes + _items[i].At;
        }
    }
}

// ----- systems -----

public enum Stage : uint
{
    /// <summary>Every fixed tick, after OnFixedUpdate and before the physics step: what the game depends on</summary>
    Fixed = C.N2_STAGE_FIXED,
    /// <summary>Every frame, after OnLateUpdate and before drawing: what is only seen</summary>
    Frame = C.N2_STAGE_FRAME,
}

public delegate void SystemUpdate(Chunk chunk);

/// <summary>
/// A function over the entities that have what it names, for Plugin.AddSystem. The engine calls it for one chunk of them after
/// another, SEVERAL AT ONCE ON DIFFERENT THREADS. An exception is the system's failure: the engine logs it, each message once, and
/// drops what the system asked of its chunks.
/// </summary>
public sealed class EntitySystem(string name, SystemUpdate update)
{
    internal readonly string Name = name;
    internal readonly SystemUpdate Update = update;
    internal readonly List<(Type Type, string Name)> Written = [], Read = [];
    internal readonly List<string> LeftOut = [];

    public Stage Stage { get; init; } = Stage.Fixed;
    /// <summary>Lowest first within a stage; the engine's own have 1000</summary>
    public int Order { get; init; }
    /// <summary>One chunk after another, on the main thread. The rest of the rule for systems still holds.</summary>
    public bool Serial { get; init; }

    /// <summary>Its entities have this component, and it may change it: chunk.Write&lt;T&gt;()</summary>
    public EntitySystem Writes<T>() where T : unmanaged, IEntityComponent<T>
    {
        Written.Add((typeof(T), T.TypeName));
        return this;
    }

    /// <summary>Its entities have this component, which it only looks at: chunk.Read&lt;T&gt;()</summary>
    public EntitySystem Reads<T>() where T : unmanaged, IEntityComponent<T>
    {
        Read.Add((typeof(T), T.TypeName));
        return this;
    }

    /// <summary>Entities that have this component are left out</summary>
    public EntitySystem Without<T>() where T : unmanaged, IEntityComponent<T> => Without(T.TypeName);

    /// <summary>By name, for a type of another plugin: "other.Frozen"</summary>
    public EntitySystem Without(string typeName)
    {
        LeftOut.Add(typeName);
        return this;
    }
}

/// <summary>
/// What a system gets: some of its entities, with their components in arrays. Index i of each is the same entity. The changes it asks
/// for are made once the system has finished with every chunk, in an order that does not depend on the threads.
/// </summary>
public readonly unsafe ref struct Chunk
{
    private readonly n2_chunk* _chunk;
    private readonly EntitySystem _system;

    internal Chunk(n2_chunk* chunk, EntitySystem system)
    {
        _chunk = chunk;
        _system = system;
    }

    public int Count => (int)_chunk->count;
    public float DeltaTime => (float)_chunk->delta_time;
    /// <summary>Which thread runs it, for scratch memory. It differs from run to run: no result may depend on it.</summary>
    public int Worker => (int)_chunk->worker;
    /// <summary>The handles, in the order of the arrays</summary>
    public ReadOnlySpan<Entity> Entities => new(_chunk->entities, Count);

    /// <summary>One the system Writes</summary>
    public Span<T> Write<T>() where T : unmanaged, IEntityComponent<T> => new(_chunk->columns[Find<T>(_system.Written, "write")], Count);

    /// <summary>One the system Reads</summary>
    public ReadOnlySpan<T> Read<T>() where T : unmanaged, IEntityComponent<T> =>
        new(_chunk->columns[_system.Written.Count + Find<T>(_system.Read, "read")], Count);

    private int Find<T>(List<(Type Type, string Name)> among, string what) where T : unmanaged, IEntityComponent<T>
    {
        for (var i = 0; i < among.Count; ++i)
        {
            if (among[i].Type == typeof(T)) return i;
        }
        throw new EngineException(-1, $"the system {_system.Name} does not {what} {T.TypeName}: EntitySystem.{(what == "read" ? "Reads" : "Writes")} says so");
    }

    /// <summary>Makes count entities with these components</summary>
    public void Create(EntityValues components, int count = 1)
    {
        var values = stackalloc n2_entity_value[components.Count];
        fixed (byte* bytes = components.Bytes)
        {
            components.Point(values, bytes);
            Engine.Check(_chunk->commands->create(_chunk->commands_context, values, (uint)components.Count, checked((uint)count)), "Create");
        }
    }

    public void Destroy(Entity entity) => Engine.Check(_chunk->commands->destroy(_chunk->commands_context, entity.Raw), "Destroy");

    /// <summary>Adds the component, or sets the one there is</summary>
    public void Set<T>(Entity entity, in T component) where T : unmanaged, IEntityComponent<T>
    {
        fixed (T* value = &component)
        {
            Engine.Check(_chunk->commands->set(_chunk->commands_context, entity.Raw, EntityType<T>.Id, value), "Set");
        }
    }

    public void Remove<T>(Entity entity) where T : unmanaged, IEntityComponent<T> =>
        Engine.Check(_chunk->commands->remove(_chunk->commands_context, entity.Raw, EntityType<T>.Id), "Remove");
}

// ----- the entities of a scene, for a component's callbacks -----

/// <summary>What Near found: the distance is to its edge, and below 0 for a point inside it</summary>
public readonly record struct NearEntity(Entity Entity, float Distance);

/// <summary>What Raycast met</summary>
public readonly record struct EntityRayHit(Entity Entity, double Distance, Vector3 Point);

/// <summary>The entities of an object's scene: Self.Entities. Changes are made at once. A system uses its Chunk instead.</summary>
public readonly unsafe struct EntityStore(GameObject inSceneOf)
{
    private readonly ulong _object = inSceneOf.Handle;

    public Entity Create(EntityValues components) => CreateMany(1, components)[0];

    /// <summary>count alike</summary>
    public Entity[] CreateMany(int count, EntityValues components)
    {
        var world = Engine.Entities("Create");
        var created = new Entity[count];
        var values = stackalloc n2_entity_value[components.Count];
        fixed (byte* bytes = components.Bytes)
        fixed (Entity* to = created)
        {
            components.Point(values, bytes);
            Engine.Check(world->create_entities(world->context, _object, values, (uint)components.Count, (uint)count, (n2_entity*)to), "Create");
        }
        return created;
    }

    /// <summary>The objects of a prefab, a res:// path or a UUID, as entities; gives the root's. The components replace the
    /// root's.</summary>
    public Entity Spawn(string prefab, EntityValues? components = null) => SpawnMany(1, prefab, components)[0];

    public Entity[] SpawnMany(int count, string prefab, EntityValues? components = null)
    {
        var world = Engine.Entities("Spawn");
        var created = new Entity[count];
        using var text = new CText(prefab, stackalloc byte[CText.Small]);
        components ??= EntityValues.None;
        var values = stackalloc n2_entity_value[components.Count];
        fixed (byte* bytes = components.Bytes)
        fixed (Entity* to = created)
        {
            components.Point(values, bytes);
            Engine.Check(world->spawn_entities(world->context, _object, text.Pointer, values, (uint)components.Count, (uint)count, (n2_entity*)to), prefab);
        }
        return created;
    }

    /// <summary>False when it was gone already</summary>
    public bool Destroy(Entity entity)
    {
        var world = Engine.Entities("Destroy");
        return Found(world->destroy_entity(world->context, _object, entity.Raw), "Destroy");
    }

    /// <summary>Its component; false when it has none or is gone</summary>
    public bool TryGet<T>(Entity entity, out T component) where T : unmanaged, IEntityComponent<T>
    {
        var world = Engine.Entities("TryGet");
        component = default;
        fixed (T* value = &component)
        {
            return Found(world->get_entity_value(world->context, _object, entity.Raw, EntityType<T>.Id, value), "TryGet");
        }
    }

    /// <summary>Adds the component, or sets the one there is; false when the entity is gone</summary>
    public bool Set<T>(Entity entity, in T component) where T : unmanaged, IEntityComponent<T>
    {
        var world = Engine.Entities("Set");
        fixed (T* value = &component)
        {
            return Found(world->set_entity_value(world->context, _object, entity.Raw, EntityType<T>.Id, value), "Set");
        }
    }

    /// <summary>False when it had none, or is gone</summary>
    public bool Remove<T>(Entity entity) where T : unmanaged, IEntityComponent<T>
    {
        var world = Engine.Entities("Remove");
        return Found(world->remove_entity_value(world->context, _object, entity.Raw, EntityType<T>.Id), "Remove");
    }

    private static bool Found(int code, string what)
    {
        if (code is C.N2_GONE or C.N2_NO_FIELD) return false;
        Engine.Check(code, what);
        return true;
    }

    /// <summary>Those that have this component: Self.Entities.With&lt;Enemy&gt;().With&lt;Position&gt;().ToArray()</summary>
    public EntityQuery With<T>() where T : unmanaged, IEntityComponent<T> => new EntityQuery(_object).With<T>();

    /// <summary>How many there are</summary>
    public long Count() => new EntityQuery(_object).Count();
    /// <summary>EntityQuery.Near, among all</summary>
    public NearEntity[] Near(Vector3 point, double radius, int most = int.MaxValue) => new EntityQuery(_object).Near(point, radius, most);
    /// <summary>EntityQuery.Raycast, among all</summary>
    public EntityRayHit? Raycast(Vector3 from, Vector3 direction, double distance) => new EntityQuery(_object).Raycast(from, direction, distance);
}

/// <summary>The entities that have certain components, given by EntityStore.With. Each question asks the engine anew.</summary>
public readonly unsafe struct EntityQuery
{
    private const int Most = 8;

    [InlineArray(Most)]
    private struct TypeList
    {
        private uint _first;
    }

    private readonly ulong _object;
    private readonly TypeList _types;
    private readonly int _count;

    internal EntityQuery(ulong inSceneOf) => _object = inSceneOf;

    private EntityQuery(in EntityQuery from, uint type)
    {
        if (from._count == Most) throw new EngineException(-1, $"a query names at most {Most} components");
        this = from;
        _types[_count++] = type;
    }

    /// <summary>And this one</summary>
    public EntityQuery With<T>() where T : unmanaged, IEntityComponent<T> => new(this, EntityType<T>.Id);

    public long Count()
    {
        var world = Engine.Entities("Count");
        var types = _types;
        ulong count = 0;
        Engine.Check(world->count_entities(world->context, _object, (uint*)&types, (uint)_count, &count), "Count");
        return (long)count;
    }

    /// <summary>All of them, in the order the engine has them</summary>
    public Entity[] ToArray()
    {
        var world = Engine.Entities("ToArray");
        var types = _types;
        ulong count = 0;
        Engine.Check(world->find_entities(world->context, _object, (uint*)&types, (uint)_count, null, 0, &count), "ToArray");
        var found = new Entity[count];
        if (count == 0) return found;
        fixed (Entity* to = found)
        {
            Engine.Check(world->find_entities(world->context, _object, (uint*)&types, (uint)_count, (n2_entity*)to, count, &count), "ToArray");
        }
        return found;
    }

    /// <summary>The first of them, or an empty one: for the one player, the one boss</summary>
    public Entity First()
    {
        var world = Engine.Entities("First");
        var types = _types;
        Entity found = default;
        ulong count = 0;
        Engine.Check(world->find_entities(world->context, _object, (uint*)&types, (uint)_count, (n2_entity*)&found, 1, &count), "First");
        return count > 0 ? found : default;
    }

    /// <summary>Those within the radius of a point, the nearest first: by its edge for one with a Body, else by its Position. At most
    /// most.</summary>
    public NearEntity[] Near(Vector3 point, double radius, int most = int.MaxValue)
    {
        var found = new NearEntity[Math.Min(most, 32)];
        var wanted = (int)Math.Min(Near(point, radius, found), (ulong)most);
        if (wanted > found.Length)
        {
            found = new NearEntity[wanted];
            wanted = (int)Math.Min(Near(point, radius, found), (ulong)wanted);
        }
        return wanted == found.Length ? found : found[..wanted];
    }

    /// <summary>Fills the array with the first of them and gives how many there are</summary>
    private ulong Near(Vector3 point, double radius, NearEntity[] found)
    {
        var world = Engine.Entities("Near");
        var types = _types;
        ulong count = 0;
        fixed (NearEntity* to = found)
        {
            Engine.Check(world->find_entities_near(world->context, _object, (double*)&point, radius, (uint*)&types, (uint)_count,
                (n2_near_entity*)to, (ulong)found.Length, &count), "Near");
        }
        return count;
    }

    /// <summary>The first one with a Body that a ray meets, or null. One that the ray starts in is not met.</summary>
    public EntityRayHit? Raycast(Vector3 from, Vector3 direction, double distance)
    {
        var world = Engine.Entities("Raycast");
        var types = _types;
        Entity entity = default;
        double away = 0;
        Vector3 point = default;
        Engine.Check(world->raycast_entities(world->context, _object, (double*)&from, (double*)&direction, distance, (uint*)&types, (uint)_count,
            (n2_entity*)&entity, &away, (double*)&point), "Raycast");
        return entity.Exists ? new EntityRayHit(entity, away, point) : null;
    }
}

/// <summary>A Crowd component, which draws the entities it makes: new Crowd(Self.FindComponent("Crowd"))</summary>
public readonly unsafe struct Crowd(ComponentRef component)
{
    private readonly ulong _component = component.Handle;

    /// <summary>Makes count, or fewer when the crowd is full, around its object or at; how many it made</summary>
    public int Spawn(int count, Vector3? at = null)
    {
        var world = Engine.Entities("Spawn");
        var position = at.GetValueOrDefault();
        uint spawned = 0;
        Engine.Check(world->crowd_spawn(world->context, _component, (uint)count, at.HasValue ? (double*)&position : null, &spawned), "Spawn");
        return (int)spawned;
    }

    /// <summary>Destroys its entities</summary>
    public void Clear()
    {
        var world = Engine.Entities("Clear");
        Engine.Check(world->crowd_clear(world->context, _component), "Clear");
    }

    public long Count
    {
        get
        {
            var world = Engine.Entities("Count");
            ulong count = 0;
            Engine.Check(world->crowd_count(world->context, _component, &count), "Count");
            return (long)count;
        }
    }

    /// <summary>What those it makes from now on start with; not Position, Velocity or Lifetime, which its fields decide</summary>
    public void SetValue<T>(in T component) where T : unmanaged, IEntityComponent<T>
    {
        var world = Engine.Entities("SetValue");
        fixed (T* value = &component) Engine.Check(world->crowd_set_value(world->context, _component, EntityType<T>.Id, value), "SetValue");
    }
}
