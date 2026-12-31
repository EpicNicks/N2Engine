// Objects, their transforms and components, as a component's callback reaches them: a layer over n2_world
// (docs/scripting-lua.html#native-csharp). Physics.cs has the queries and Entities.cs the entities; Engine.World is the C table
// itself.
using System.Text;
using N2.Native;

namespace N2;

public readonly record struct Vector2(double X, double Y)
{
    public static Vector2 operator +(Vector2 a, Vector2 b) => new(a.X + b.X, a.Y + b.Y);
    public static Vector2 operator -(Vector2 a, Vector2 b) => new(a.X - b.X, a.Y - b.Y);
    public static Vector2 operator *(Vector2 a, double s) => new(a.X * s, a.Y * s);
    public double Length => Math.Sqrt(X * X + Y * Y);
}

public readonly record struct Vector3(double X, double Y, double Z)
{
    public static Vector3 operator +(Vector3 a, Vector3 b) => new(a.X + b.X, a.Y + b.Y, a.Z + b.Z);
    public static Vector3 operator -(Vector3 a, Vector3 b) => new(a.X - b.X, a.Y - b.Y, a.Z - b.Z);
    public static Vector3 operator *(Vector3 a, double s) => new(a.X * s, a.Y * s, a.Z * s);
    public double Length => Math.Sqrt(X * X + Y * Y + Z * Z);
}

public readonly record struct Vector4(double X, double Y, double Z, double W);

/// <summary>default is all zeros, which the engine takes as the identity for a field's default and refuses as a rotation</summary>
public readonly record struct Quaternion(double X, double Y, double Z, double W)
{
    public static Quaternion Identity => new(0, 0, 0, 1);
}

public readonly record struct Color(double R, double G, double B, double A = 1)
{
    public static Color White => new(1, 1, 1);
}

/// <summary>What this layer throws when the engine refuses something. Left to leave a callback, it is that callback's
/// failure.</summary>
public sealed class EngineException(int code, string message) : Exception(message)
{
    /// <summary>The N2_* code (C.N2_GONE, C.N2_NO_TRANSFORM, ...), or -1 for a failure that has none</summary>
    public int Code { get; } = code;
}

/// <summary>The engine's tables, and its log</summary>
public static unsafe class Engine
{
    /// <summary>The C table of the host. Null until the plugin is loaded.</summary>
    public static n2_host* Host { get; internal set; }

    /// <summary>The C table of the world, which the classes here cover. Null until the first callback; its functions work during a
    /// callback only.</summary>
    public static n2_world* World { get; internal set; }

    /// <summary>Whether the engine offers all of these C.N2_FEATURE_* bits</summary>
    public static bool Offers(ulong features) => (Host->engine_features & features) == features;

    /// <summary>"Plugin &lt;name&gt;: &lt;text&gt;" in the engine's log. On any thread, from an engine with
    /// C.N2_FEATURE_POST_EVENT on.</summary>
    public static void Log(string text) => Write(C.N2_LOG_INFO, text);
    public static void LogWarning(string text) => Write(C.N2_LOG_WARN, text);
    public static void LogError(string text) => Write(C.N2_LOG_ERROR, text);

    /// <summary>What the game set for this plugin and this platform (build.pluginSettings in project.n2proj); null when it is not
    /// set, or when the engine is older than this. On the engine's thread.</summary>
    public static string? Setting(string key)
    {
        if (Host == null || !Offers(C.N2_FEATURE_SETTINGS)) return null;
        using var text = new CText(key, stackalloc byte[CText.Small]);
        return System.Runtime.InteropServices.Marshal.PtrToStringUTF8((nint)Host->get_setting(Host->context, text.Pointer));
    }

    /// <summary>Hands scripts an event: Plugins.Get("&lt;plugin&gt;"):On(name, function(data) ... end). On any thread. False when it is
    /// refused (over 64 KiB, too many waiting, the game is ending or not running), or when the engine is older than this.</summary>
    public static bool PostEvent(string name, ReadOnlySpan<byte> data)
    {
        if (Host == null || !Offers(C.N2_FEATURE_POST_EVENT)) return false;
        using var text = new CText(name, stackalloc byte[CText.Small]);
        fixed (byte* bytes = data) return Host->post_event(Host->context, text.Pointer, bytes, (uint)data.Length) == 0;
    }

    /// <summary>The same with a text, which the script gets as UTF-8</summary>
    public static bool PostEvent(string name, string data = "") => PostEvent(name, Encoding.UTF8.GetBytes(data).AsSpan());

    /// <summary>The app's own objects on Android and iOS; null elsewhere. On the engine's thread. Ask each time and keep nothing of
    /// it.</summary>
    public static n2_platform? Platform()
    {
        if (Host == null || !Offers(C.N2_FEATURE_PLATFORM)) return null;
        n2_platform platform = default;
        platform.struct_size = (uint)sizeof(n2_platform);
        return Host->get_platform(Host->context, &platform) == 0 ? platform : null;
    }

    /// <summary>The number of a profiler scope's or counter's name, for ProfileBegin and ProfileCounter: ask once and keep it. 0
    /// on an engine without the profiler's recorder, which those take and ignore. On any thread.</summary>
    public static uint ProfileName(string name)
    {
        if (Host == null || !Offers(C.N2_FEATURE_PROFILER)) return 0;
        using var text = new CText(name, stackalloc byte[CText.Small]);
        return Host->profile_name(Host->context, text.Pointer);
    }

    /// <summary>Times what follows, until ProfileEnd on the same thread. Every begin needs its end, also when an exception is
    /// thrown: put it in a finally.</summary>
    public static void ProfileBegin(uint name)
    {
        if (Host != null && Offers(C.N2_FEATURE_PROFILER)) Host->profile_begin(Host->context, name);
    }
    public static void ProfileEnd()
    {
        if (Host != null && Offers(C.N2_FEATURE_PROFILER)) Host->profile_end(Host->context);
    }

    /// <summary>A number for this frame, on the engine's thread</summary>
    public static void ProfileCounter(uint name, double value)
    {
        if (Host != null && Offers(C.N2_FEATURE_PROFILER)) Host->profile_counter(Host->context, name, value);
    }

    private static void Write(int level, string text)
    {
        if (InSystem) throw InASystem("the log");
        using var bytes = new CText(text, stackalloc byte[CText.Small]);
        if (Host != null) Host->log(Host->context, level, bytes.Pointer);
    }

    internal static void Check(int code, string what)
    {
        if (code != C.N2_OK) throw Refused(code, what);
    }

    internal static EngineException Refused(int code, string what) => new(code, what + ": " + code switch
    {
        C.N2_GONE => "the object or component is gone",
        C.N2_NO_TRANSFORM => "the object has no transform",
        C.N2_NO_FIELD => "the component has no such field",
        C.N2_BAD_VALUE => "the value or index cannot be used",
        C.N2_NOT_NOW => "this can only be asked during a callback, on the engine's thread",
        C.N2_NO_BODY => "the object has no such body (Rigidbody or Rigidbody2D)",
        C.N2_NO_ACTION => "there is no input action of that name",
        C.N2_REFUSED => "the engine refused it, and its log says why",
        _ => "refused",
    });

    /// <summary>Set on a thread while it runs an entity system: the engine's functions are not for that time</summary>
    [ThreadStatic] internal static bool InSystem;

    private static EngineException InASystem(string what) =>
        new(C.N2_NOT_NOW, what + ": an entity system calls nothing of the engine but its Chunk");

    /// <summary>The first world table: objects and transforms</summary>
    internal static n2_world* Objects(string what)
    {
        if (InSystem) throw InASystem(what);
        return World != null ? World : throw Refused(C.N2_NOT_NOW, what);
    }

    /// <summary>With the fields of other components</summary>
    internal static n2_world* Fields(string what) => Newer(what, C.N2_FEATURE_FIELDS);

    /// <summary>With what came together in one engine version: any component, new objects, physics and input</summary>
    internal static n2_world* Later(string what) =>
        Newer(what, C.N2_FEATURE_ENGINE_COMPONENTS | C.N2_FEATURE_SPAWN | C.N2_FEATURE_PHYSICS | C.N2_FEATURE_INPUT);

    /// <summary>With the entities and crowds, which grew under one feature bit: the last function of them tells</summary>
    internal static n2_world* Entities(string what)
    {
        var world = Newer(what, C.N2_FEATURE_ENTITIES);
        return world->struct_size >= (byte*)&world->raycast_entities - (byte*)world + sizeof(void*) ? world : throw Older(what);
    }

    /// <summary>The number of the entity component of that name, or C.N2_NO_ENTITY_TYPE: also in a system, which cannot ask</summary>
    internal static uint FindEntityType(string name)
    {
        if (InSystem || Host == null || !Offers(C.N2_FEATURE_ENTITIES)) return C.N2_NO_ENTITY_TYPE;
        using var text = new CText(name, stackalloc byte[CText.Small]);
        return Host->find_entity_type(Host->context, text.Pointer);
    }

    /// <summary>The asset of that res:// path, or the built-in mesh of that name ("Cube", "Sphere", "Quad"), which is loaded, for a
    /// Look or a Sprite. Empty when there is none.</summary>
    public static AssetId FindAsset(string text)
    {
        var world = Entities("FindAsset");
        using var name = new CText(text, stackalloc byte[CText.Small]);
        AssetId found = default;
        var code = world->find_asset(world->context, name.Pointer, (n2_asset_id*)&found);
        if (code == C.N2_GONE) return default;
        Check(code, "FindAsset");
        return found;
    }

    private static EngineException Older(string what) => new(-1, what + ": the engine is older than this function");

    private static n2_world* Newer(string what, uint features)
    {
        var world = Objects(what);
        return Offers(features) ? world : throw Older(what);
    }

    internal delegate int CopyText(byte* buffer, uint capacity, uint* length);

    /// <summary>A text the engine copies out</summary>
    internal static string Copied(CopyText get, string what)
    {
        const int small = 128;
        var buffer = stackalloc byte[small];
        uint length = 0;
        Check(get(buffer, small, &length), what);
        if (length < small) return Encoding.UTF8.GetString(buffer, (int)length);
        var bytes = new byte[length + 1];
        fixed (byte* larger = bytes) Check(get(larger, length + 1, &length), what);
        return Encoding.UTF8.GetString(bytes, 0, (int)length);
    }

    /// <summary>What an input action does this frame, from the current action map or the one named. Exists is false where
    /// there is no such action. In a network game, only the player's own object may ask.</summary>
    public static InputState Input(string action, string? map = null)
    {
        var world = Later("Input");
        using var name = new CText(action, stackalloc byte[CText.Small]);
        using var mapName = new CText(map ?? "", stackalloc byte[CText.Small]);
        n2_action state = default;
        state.struct_size = (uint)sizeof(n2_action);
        var code = world->get_action(world->context, map == null ? null : mapName.Pointer, name.Pointer, &state);
        if (code == C.N2_NO_ACTION) return default;
        Check(code, "Input");
        return new InputState(true, (state.flags & C.N2_ACTION_STARTED) != 0, (state.flags & C.N2_ACTION_ACTIVE) != 0,
            (state.flags & C.N2_ACTION_ENDED) != 0, state.number, new Vector2(state.x, state.y));
    }
}

/// <summary>Started: it began this frame. Active: it is in effect (a button is held). Ended: it ended this frame.</summary>
public readonly record struct InputState(bool Exists, bool Started, bool Active, bool Ended, double Value, Vector2 Direction);

/// <summary>What a collision or trigger callback gets. Other is empty when the engine names none; the numbers are zeros for a
/// trigger. The normal points from the other collider to this one.</summary>
public readonly record struct Contact(GameObject Other, int PointCount, Vector3 Point, Vector3 Normal, Vector3 RelativeVelocity);

public enum Space
{
    /// <summary>Relative to the parent (the world's for a root object)</summary>
    Local = 0,
    World = 1,
}

/// <summary>
/// An object of the scene, named by a handle that can be kept across callbacks. Its members ask the engine, so they work only
/// while a callback runs, and throw an EngineException when it refuses: C.N2_GONE once the object is destroyed (ask IsAlive
/// first when that can happen). default names no object.
/// </summary>
public readonly unsafe record struct GameObject(ulong Handle)
{
    /// <summary>The handle only: a record would ask the engine for every property</summary>
    public override string ToString() => $"GameObject {Handle}";

    /// <summary>Whether it names an object at all: false for what a find that found none gives. See IsAlive.</summary>
    public bool Exists => Handle != 0;

    /// <summary>Whether the object is still there</summary>
    public bool IsAlive
    {
        get
        {
            if (Handle == 0) return false;
            var world = Engine.Objects("IsAlive");
            var code = world->get_active(world->context, Handle, null, null);
            if (code != C.N2_GONE) Engine.Check(code, "IsAlive");
            return code == C.N2_OK;
        }
    }

    public string Name
    {
        get
        {
            var (world, handle) = (new Table(Engine.Objects("Name")), Handle);
            return Engine.Copied((buffer, capacity, length) => world.At->get_name(world.At->context, handle, buffer, capacity, length), "Name");
        }
        set
        {
            var world = Engine.Later("Name");
            using var text = new CText(value, stackalloc byte[CText.Small]);
            Engine.Check(world->set_name(world->context, Handle, text.Pointer), "Name");
        }
    }

    public string Tag
    {
        get
        {
            var (world, handle) = (new Table(Engine.Objects("Tag")), Handle);
            return Engine.Copied((buffer, capacity, length) => world.At->get_tag(world.At->context, handle, buffer, capacity, length), "Tag");
        }
        set
        {
            var world = Engine.Later("Tag");
            using var text = new CText(value, stackalloc byte[CText.Small]);
            Engine.Check(world->set_tag(world->context, Handle, text.Pointer), "Tag");
        }
    }

    /// <summary>0 to 31. See Physics.LayerMask for a query's layers.</summary>
    public int Layer
    {
        get
        {
            var world = Engine.Later("Layer");
            int layer;
            Engine.Check(world->get_layer(world->context, Handle, &layer), "Layer");
            return layer;
        }
        set => SetLayer(value);
    }

    /// <summary>With recursive, that of everything below it too</summary>
    public void SetLayer(int layer, bool recursive = false)
    {
        var world = Engine.Later("SetLayer");
        Engine.Check(world->set_layer(world->context, Handle, layer, recursive ? 1 : 0), "SetLayer");
    }

    /// <summary>The object's own active flag. Setting it takes effect when the callback returns.</summary>
    public bool Active
    {
        get
        {
            var world = Engine.Objects("Active");
            int self;
            Engine.Check(world->get_active(world->context, Handle, &self, null), "Active");
            return self != 0;
        }
        set
        {
            var world = Engine.Objects("Active");
            Engine.Check(world->set_active(world->context, Handle, value ? 1 : 0), "Active");
        }
    }

    /// <summary>Whether it and all its parents are active</summary>
    public bool ActiveInHierarchy
    {
        get
        {
            var world = Engine.Objects("ActiveInHierarchy");
            int all;
            Engine.Check(world->get_active(world->context, Handle, null, &all), "ActiveInHierarchy");
            return all != 0;
        }
    }

    /// <summary>Destroys it with its children at the end of the frame</summary>
    public void Destroy()
    {
        var world = Engine.Objects("Destroy");
        Engine.Check(world->destroy(world->context, Handle), "Destroy");
    }

    // ----- the hierarchy -----

    /// <summary>Empty for a root object</summary>
    public GameObject Parent
    {
        get
        {
            var world = Engine.Objects("Parent");
            ulong parent;
            Engine.Check(world->get_parent(world->context, Handle, &parent), "Parent");
            return new GameObject(parent);
        }
    }

    /// <summary>Moves it under another object when the callback returns (default: makes it a root). It stays where it is in the
    /// world, or without keepWorld keeps its local transform.</summary>
    public void SetParent(GameObject parent, bool keepWorld = true)
    {
        var world = Engine.Later("SetParent");
        Engine.Check(world->set_parent(world->context, Handle, parent.Handle, keepWorld ? 1 : 0), "SetParent");
    }

    public int ChildCount
    {
        get
        {
            var world = Engine.Objects("ChildCount");
            uint count;
            Engine.Check(world->get_child_count(world->context, Handle, &count), "ChildCount");
            return (int)count;
        }
    }

    public GameObject Child(int index)
    {
        var world = Engine.Objects("Child");
        ulong child;
        Engine.Check(world->get_child(world->context, Handle, (uint)index, &child), "Child");
        return new GameObject(child);
    }

    /// <summary>The first child of that name; with recursive, failing that, the first found among their descendants. Empty when
    /// there is none.</summary>
    public GameObject FindChild(string name, bool recursive = false)
    {
        var world = Engine.Objects("FindChild");
        using var text = new CText(name, stackalloc byte[CText.Small]);
        ulong child;
        Engine.Check(world->find_child(world->context, Handle, text.Pointer, recursive ? 1 : 0, &child), "FindChild");
        return new GameObject(child);
    }

    /// <summary>The first object of that name in this object's scene, or an empty one</summary>
    public GameObject FindInScene(string name)
    {
        var world = Engine.Objects("FindInScene");
        using var text = new CText(name, stackalloc byte[CText.Small]);
        ulong found;
        Engine.Check(world->find_object(world->context, Handle, text.Pointer, &found), "FindInScene");
        return new GameObject(found);
    }

    /// <summary>The first object with that tag in this object's scene, or an empty one</summary>
    public GameObject FindInSceneWithTag(string tag)
    {
        var world = Engine.Objects("FindInSceneWithTag");
        using var text = new CText(tag, stackalloc byte[CText.Small]);
        ulong found;
        Engine.Check(world->find_object_with_tag(world->context, Handle, text.Pointer, &found), "FindInSceneWithTag");
        return new GameObject(found);
    }

    // ----- the transform: C.N2_NO_TRANSFORM for an object without one -----

    public bool HasTransform
    {
        get
        {
            var world = Engine.Objects("HasTransform");
            var xyz = stackalloc double[3];
            var code = world->get_position(world->context, Handle, C.N2_SPACE_LOCAL, xyz);
            if (code != C.N2_NO_TRANSFORM) Engine.Check(code, "HasTransform");
            return code == C.N2_OK;
        }
    }

    /// <summary>In the world. See GetPosition for the local one.</summary>
    public Vector3 Position { get => GetPosition(); set => SetPosition(value); }
    public Quaternion Rotation { get => GetRotation(); set => SetRotation(value); }
    public Vector3 Scale { get => GetScale(); set => SetScale(value); }

    public Vector3 GetPosition(Space space = Space.World)
    {
        var world = Engine.Objects("Position");
        Vector3 position;
        Engine.Check(world->get_position(world->context, Handle, (uint)space, (double*)&position), "Position");
        return position;
    }

    public void SetPosition(Vector3 position, Space space = Space.World)
    {
        var world = Engine.Objects("Position");
        Engine.Check(world->set_position(world->context, Handle, (uint)space, (double*)&position), "Position");
    }

    public Quaternion GetRotation(Space space = Space.World)
    {
        var world = Engine.Objects("Rotation");
        Quaternion rotation;
        Engine.Check(world->get_rotation(world->context, Handle, (uint)space, (double*)&rotation), "Rotation");
        return rotation;
    }

    /// <summary>Normalised by the engine</summary>
    public void SetRotation(Quaternion rotation, Space space = Space.World)
    {
        var world = Engine.Objects("Rotation");
        Engine.Check(world->set_rotation(world->context, Handle, (uint)space, (double*)&rotation), "Rotation");
    }

    public Vector3 GetScale(Space space = Space.World)
    {
        var world = Engine.Objects("Scale");
        Vector3 scale;
        Engine.Check(world->get_scale(world->context, Handle, (uint)space, (double*)&scale), "Scale");
        return scale;
    }

    public void SetScale(Vector3 scale, Space space = Space.World)
    {
        var world = Engine.Objects("Scale");
        Engine.Check(world->set_scale(world->context, Handle, (uint)space, (double*)&scale), "Scale");
    }

    // ----- components -----

    /// <summary>The object's first component of that type, or an empty one: "plugin.Component" for a plugin's, and the engine's
    /// own by the name a scene saves ("Rigidbody", "Light", "LuaComponent")</summary>
    public ComponentRef FindComponent(string typeName)
    {
        var world = Engine.Fields("FindComponent");
        using var text = new CText(typeName, stackalloc byte[CText.Small]);
        ulong found;
        Engine.Check(world->find_component(world->context, Handle, text.Pointer, &found), "FindComponent");
        return new ComponentRef(found);
    }

    /// <summary>Every component, in the inspector's order. An empty one stands for a component whose plugin is not loaded.</summary>
    public ComponentRef[] Components()
    {
        var world = Engine.Later("Components");
        var components = new List<ComponentRef>();
        while (true)
        {
            ulong found;
            var code = world->get_component_at(world->context, Handle, (uint)components.Count, &found);
            if (code == C.N2_BAD_VALUE) return components.ToArray(); // the end of the list
            Engine.Check(code, "Components");
            components.Add(new ComponentRef(found));
        }
    }

    /// <summary>Adds a component, a plugin's or the engine's. None of its callbacks runs before this one is over, so its fields
    /// can be set first.</summary>
    public ComponentRef AddComponent(string typeName)
    {
        var world = Engine.Later("AddComponent");
        using var text = new CText(typeName, stackalloc byte[CText.Small]);
        ulong added;
        Engine.Check(world->add_component(world->context, Handle, text.Pointer, &added), "AddComponent");
        return new ComponentRef(added);
    }

    // ----- making objects -----

    /// <summary>A new object with a transform, at the root of this object's scene</summary>
    public GameObject CreateInScene(string name) => Create(0, name);

    /// <summary>A new object with a transform, this one's last child, at its place</summary>
    public GameObject CreateChild(string name) => Create(Handle, name);

    /// <summary>A copy of a prefab (its res:// path or UUID) at the root of this object's scene: at the prefab's own place, or at
    /// the one given in world space. Its components start after this callback.</summary>
    public GameObject Spawn(string prefab, Vector3? position = null, Quaternion? rotation = null) => Instantiate(0, prefab, position, rotation);

    /// <summary>The same as this object's last child, at the prefab's own place under it</summary>
    public GameObject SpawnChild(string prefab) => Instantiate(Handle, prefab, null, null);

    private GameObject Create(ulong parent, string name)
    {
        var world = Engine.Later("Create");
        using var text = new CText(name, stackalloc byte[CText.Small]);
        ulong created;
        Engine.Check(world->create_object(world->context, Handle, parent, text.Pointer, &created), "Create");
        return new GameObject(created);
    }

    private GameObject Instantiate(ulong parent, string prefab, Vector3? position, Quaternion? rotation)
    {
        var world = Engine.Later("Spawn");
        using var text = new CText(prefab, stackalloc byte[CText.Small]);
        var at = position.GetValueOrDefault();
        var turned = rotation.GetValueOrDefault();
        ulong created;
        Engine.Check(world->instantiate_prefab(world->context, Handle, parent, text.Pointer, position.HasValue ? (double*)&at : null,
            rotation.HasValue ? (double*)&turned : null, &created), "Spawn");
        return new GameObject(created);
    }

    // ----- its body: a Rigidbody, or with 2D in the name a Rigidbody2D. C.N2_NO_BODY for an object without one. -----

    /// <summary>Over the next step: for a push that lasts, call it every OnFixedUpdate</summary>
    public void AddForce(Vector3 force) => Push(C.N2_PHYSICS_3D, C.N2_PUSH_FORCE, force);
    /// <summary>At once: a jump, a hit</summary>
    public void AddImpulse(Vector3 impulse) => Push(C.N2_PHYSICS_3D, C.N2_PUSH_IMPULSE, impulse);

    /// <summary>Units a second</summary>
    public Vector3 Velocity { get => Moving(C.N2_PHYSICS_3D, false); set => Move(C.N2_PHYSICS_3D, false, value); }
    /// <summary>Radians a second, about the world's axes. The way to turn a 3D body: it has no torque.</summary>
    public Vector3 AngularVelocity { get => Moving(C.N2_PHYSICS_3D, true); set => Move(C.N2_PHYSICS_3D, true, value); }

    public void AddForce2D(Vector2 force) => Push(C.N2_PHYSICS_2D, C.N2_PUSH_FORCE, new Vector3(force.X, force.Y, 0));
    public void AddImpulse2D(Vector2 impulse) => Push(C.N2_PHYSICS_2D, C.N2_PUSH_IMPULSE, new Vector3(impulse.X, impulse.Y, 0));
    /// <summary>Turns it over the next step, counter-clockwise</summary>
    public void AddTorque2D(double torque) => Push(C.N2_PHYSICS_2D, C.N2_PUSH_TORQUE, new Vector3(0, 0, torque));
    /// <summary>Turns it at once</summary>
    public void AddAngularImpulse2D(double impulse) => Push(C.N2_PHYSICS_2D, C.N2_PUSH_ANGULAR_IMPULSE, new Vector3(0, 0, impulse));

    public Vector2 Velocity2D
    {
        get
        {
            var velocity = Moving(C.N2_PHYSICS_2D, false);
            return new Vector2(velocity.X, velocity.Y);
        }
        set => Move(C.N2_PHYSICS_2D, false, new Vector3(value.X, value.Y, 0));
    }

    /// <summary>Radians a second, counter-clockwise</summary>
    public double AngularVelocity2D { get => Moving(C.N2_PHYSICS_2D, true).Z; set => Move(C.N2_PHYSICS_2D, true, new Vector3(0, 0, value)); }

    private void Push(uint dimensions, uint push, Vector3 value)
    {
        var world = Engine.Later("a push");
        Engine.Check(world->push_body(world->context, Handle, dimensions, push, (double*)&value), "a push");
    }

    private Vector3 Moving(uint dimensions, bool angular)
    {
        var world = Engine.Later("a velocity");
        Vector3 velocity;
        var to = (double*)&velocity;
        Engine.Check(world->get_velocity(world->context, Handle, dimensions, angular ? null : to, angular ? to : null), "a velocity");
        return velocity;
    }

    private void Move(uint dimensions, bool angular, Vector3 velocity)
    {
        var world = Engine.Later("a velocity");
        var from = (double*)&velocity;
        Engine.Check(world->set_velocity(world->context, Handle, dimensions, angular ? null : from, angular ? from : null), "a velocity");
    }

    /// <summary>The entities of this object's scene</summary>
    public EntityStore Entities => new(this);
}

/// <summary>A lambda cannot capture a pointer</summary>
internal readonly unsafe struct Table(n2_world* at)
{
    public readonly n2_world* At = at;
}

/// <summary>A component, a plugin's or the engine's own, named by a handle that can be kept: every use checks it. default names
/// none. A field is named as in a scene file, without its first '_' if you like ("mass" is a Rigidbody's "_mass").</summary>
public readonly unsafe record struct ComponentRef(ulong Handle)
{
    public override string ToString() => $"ComponentRef {Handle}";

    /// <summary>False for what a find that found none gives</summary>
    public bool Exists => Handle != 0;

    /// <summary>Its type's name, as a scene saves it: "Rigidbody", "n2samplecs.Follower"</summary>
    public string Type
    {
        get
        {
            var (world, handle) = (new Table(Engine.Later("Type")), Handle);
            return Engine.Copied((buffer, capacity, length) => world.At->get_component_type(world.At->context, handle, buffer, capacity, length), "Type");
        }
    }

    /// <summary>Its own active flag, the tick beside it in the inspector. Setting it takes effect when the callback returns, and calls
    /// no OnEnable or OnDisable.</summary>
    public bool Active
    {
        get
        {
            var world = Engine.Later("Active");
            int active;
            Engine.Check(world->get_component_active(world->context, Handle, &active), "Active");
            return active != 0;
        }
        set
        {
            var world = Engine.Later("Active");
            Engine.Check(world->set_component_active(world->context, Handle, value ? 1 : 0), "Active");
        }
    }

    public GameObject Owner
    {
        get
        {
            var world = Engine.Later("Owner");
            ulong owner;
            Engine.Check(world->get_component_object(world->context, Handle, &owner), "Owner");
            return new GameObject(owner);
        }
    }

    /// <summary>A field that holds a whole number can be read as a number too</summary>
    public double GetNumber(string field)
    {
        n2_field_value value = default;
        return Read(field, &value) switch
        {
            C.N2_FIELD_FLOAT => value.number[0],
            C.N2_FIELD_INT => value.integer,
            _ => throw OtherKind(field),
        };
    }

    public long GetInteger(string field)
    {
        n2_field_value value = default;
        return Read(field, &value) == C.N2_FIELD_INT ? value.integer : throw OtherKind(field);
    }

    public bool GetBool(string field)
    {
        n2_field_value value = default;
        return Read(field, &value) == C.N2_FIELD_BOOL ? value.integer != 0 : throw OtherKind(field);
    }

    public Vector2 GetVector2(string field)
    {
        var value = Numbers(field, C.N2_FIELD_VECTOR2);
        return *(Vector2*)value.number;
    }

    public Vector3 GetVector3(string field)
    {
        var value = Numbers(field, C.N2_FIELD_VECTOR3);
        return *(Vector3*)value.number;
    }

    public Vector4 GetVector4(string field)
    {
        var value = Numbers(field, C.N2_FIELD_VECTOR4);
        return *(Vector4*)value.number;
    }

    public Quaternion GetQuaternion(string field)
    {
        var value = Numbers(field, C.N2_FIELD_QUATERNION);
        return *(Quaternion*)value.number;
    }

    public Color GetColor(string field)
    {
        var value = Numbers(field, C.N2_FIELD_COLOR);
        return *(Color*)value.number;
    }

    /// <summary>A field that refers to an object: an empty one when it refers to none</summary>
    public GameObject GetObject(string field) => new(Reference(field, C.N2_FIELD_OBJECT));

    /// <summary>A field that refers to a component</summary>
    public ComponentRef GetComponent(string field) => new(Reference(field, C.N2_FIELD_COMPONENT));

    /// <summary>A string; an ENUM as its option's name; an asset as its UUID; a list or anything else as the JSON a scene
    /// saves</summary>
    public string GetString(string field)
    {
        n2_field_value value = default;
        var kind = Read(field, &value);
        if (kind == C.N2_FIELD_ENUM) return Option(field, (uint)value.integer);
        if (!IsText(kind)) throw OtherKind(field);
        // The first call gave only the length
        if (value.text.length == 0) return "";
        var bytes = new byte[value.text.length];
        fixed (byte* data = bytes)
        {
            value.text.data = data;
            value.text.capacity = (uint)bytes.Length;
            Read(field, &value);
        }
        return Encoding.UTF8.GetString(bytes);
    }

    /// <summary>Sets a field as the editor does: clamped to its range. An INT field takes a whole number.</summary>
    public void Set(string field, double number)
    {
        n2_field_value value = default;
        var kind = Read(field, &value);
        if (kind == C.N2_FIELD_INT && Math.Truncate(number) == number && Math.Abs(number) <= 1L << 53) value.integer = (long)number;
        else if (kind == C.N2_FIELD_FLOAT) value.number[0] = number;
        else throw OtherKind(field);
        Write(field, &value);
    }

    /// <summary>A whole number, exactly in an INT field, also past 2^53, where a double has gaps</summary>
    public void Set(string field, long number)
    {
        n2_field_value value = default;
        var kind = Read(field, &value);
        if (kind == C.N2_FIELD_INT) value.integer = number;
        else if (kind == C.N2_FIELD_FLOAT) value.number[0] = number;
        else throw OtherKind(field);
        Write(field, &value);
    }

    public void Set(string field, bool on)
    {
        n2_field_value value = default;
        if (Read(field, &value) != C.N2_FIELD_BOOL) throw OtherKind(field);
        value.integer = on ? 1 : 0;
        Write(field, &value);
    }

    public void Set(string field, Vector2 vector) => Set(field, C.N2_FIELD_VECTOR2, (double*)&vector, 2);
    public void Set(string field, Vector3 vector) => Set(field, C.N2_FIELD_VECTOR3, (double*)&vector, 3);
    public void Set(string field, Vector4 vector) => Set(field, C.N2_FIELD_VECTOR4, (double*)&vector, 4);
    public void Set(string field, Quaternion rotation) => Set(field, C.N2_FIELD_QUATERNION, (double*)&rotation, 4);
    public void Set(string field, Color color) => Set(field, C.N2_FIELD_COLOR, (double*)&color, 4);

    /// <summary>Makes the field refer to that object; default: to none</summary>
    public void Set(string field, GameObject target) => Refer(field, C.N2_FIELD_OBJECT, target.Handle);
    /// <summary>Makes the field refer to that component; default: to none</summary>
    public void Set(string field, ComponentRef target) => Refer(field, C.N2_FIELD_COMPONENT, target.Handle);

    /// <summary>A string as GetString gives it, and an asset by its res:// path too</summary>
    public void Set(string field, string text)
    {
        n2_field_value value = default;
        var kind = Read(field, &value);
        if (kind == C.N2_FIELD_ENUM)
        {
            // An index past the last option throws C.N2_BAD_VALUE: there is none of that name
            uint index = 0;
            while (Option(field, index) != text) ++index;
            value.integer = index;
            Write(field, &value);
            return;
        }
        if (!IsText(kind)) throw OtherKind(field);
        using var bytes = new CText(text, stackalloc byte[CText.Small]);
        value.text.data = bytes.Pointer;
        value.text.length = value.text.capacity = (uint)bytes.Length;
        Write(field, &value);
    }

    private n2_field_value Numbers(string field, uint kind)
    {
        n2_field_value value = default;
        return Read(field, &value) == kind ? value : throw OtherKind(field);
    }

    private void Set(string field, uint kind, double* numbers, int count)
    {
        n2_field_value value = default;
        if (Read(field, &value) != kind) throw OtherKind(field);
        for (var i = 0; i < count; ++i) value.number[i] = numbers[i];
        Write(field, &value);
    }

    private ulong Reference(string field, uint kind)
    {
        n2_field_value value = default;
        return Read(field, &value) == kind ? (ulong)value.integer : throw OtherKind(field);
    }

    private void Refer(string field, uint kind, ulong handle)
    {
        Reference(field, kind);
        n2_field_value value = default;
        value.integer = (long)handle;
        Write(field, &value);
    }

    private static bool IsText(uint kind) => kind is C.N2_FIELD_STRING or C.N2_FIELD_ASSET or C.N2_FIELD_JSON;

    private static EngineException OtherKind(string field) =>
        new(C.N2_BAD_VALUE, field + ": the field is of another kind than the type asked for");

    private string Option(string field, uint index)
    {
        var (world, handle) = (new Table(Engine.Later(field)), Handle);
        return Engine.Copied((buffer, capacity, length) =>
        {
            using var name = new CText(field, stackalloc byte[CText.Small]);
            return world.At->get_field_option(world.At->context, handle, name.Pointer, index, buffer, capacity, length);
        }, field);
    }

    private uint Read(string field, n2_field_value* value)
    {
        var world = Engine.Fields(field);
        using var name = new CText(field, stackalloc byte[CText.Small]);
        uint kind;
        Engine.Check(world->get_field(world->context, Handle, name.Pointer, &kind, value), field);
        return kind;
    }

    private void Write(string field, n2_field_value* value)
    {
        var world = Engine.Fields(field);
        using var name = new CText(field, stackalloc byte[CText.Small]);
        Engine.Check(world->set_field(world->context, Handle, name.Pointer, value), field);
    }
}

/// <summary>A string as the zero-terminated UTF-8 the C functions take: in the room given, or in the C heap when it is
/// longer</summary>
internal unsafe ref struct CText
{
    public const int Small = 128;

    public CText(string text, Span<byte> room)
    {
        // The room is the caller's stack, which does not move
        fixed (byte* small = room) Pointer = small;
        if (!Encoding.UTF8.TryGetBytes(text, room[..^1], out var length))
        {
            length = Encoding.UTF8.GetByteCount(text);
            Pointer = _allocated = (byte*)System.Runtime.InteropServices.NativeMemory.Alloc((nuint)length + 1);
            Encoding.UTF8.GetBytes(text, new Span<byte>(Pointer, length));
        }
        Length = length;
        Pointer[length] = 0;
    }

    private readonly byte* _allocated;
    public readonly byte* Pointer;
    public readonly int Length;

    public void Dispose() => System.Runtime.InteropServices.NativeMemory.Free(_allocated);
}
