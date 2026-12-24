// The plugin itself: its entry function, and what it registers (docs/scripting-lua.html#native-csharp). A plugin writes the rest
// of PluginMain, in this namespace:
//
//   namespace N2;
//
//   static partial class PluginMain
//   {
//       private static partial string Name => "mine";          // the name project.n2proj lists it by
//       private static partial string Version => "1.0";        // printable ASCII, at most 64 characters
//       private static partial void Register(Plugin plugin) => plugin.Add<Mine.Turner>();
//   }
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using N2.Native;

namespace N2;

internal static unsafe partial class PluginMain
{
    private static partial string Name { get; }
    private static partial string Version { get; }

    /// <summary>An exception out of it refuses to load, with its message</summary>
    private static partial void Register(Plugin plugin);

    // cmake/N2CSharpPlugin.cmake links this into a web player under the name N2_PLUGIN_STATIC gives it (StaticEntry.c)
    [UnmanagedCallersOnly(EntryPoint = "n2_plugin_init", CallConvs = [typeof(CallConvCdecl)])]
    private static int Init(n2_host* host, n2_plugin_info* info, byte* error, uint capacity)
    {
        try
        {
            info->abi = C.N2_PLUGIN_ABI;
            if (host->abi < C.N2_PLUGIN_ABI || host->struct_size < (byte*)&host->engine_features - (byte*)host + sizeof(ulong))
            {
                throw new EngineException(-1, "the engine is older than this plugin");
            }
            Engine.Host = host;
            // Read by the engine once this has returned, so never freed
            var texts = new Arena();
            info->name = texts.Text(Name);
            info->version = texts.Text(Version);
            Register(new Plugin());
            return 0;
        }
        catch (Exception e) { return Callbacks.Fail(error, capacity, e); }
    }

#if N2_CSHARP_MONO
    // MonoEntry.c asks for the entry function with it
    private static nint MonoEntry() => (nint)(delegate* unmanaged[Cdecl]<n2_host*, n2_plugin_info*, byte*, uint, int>)&Init;
#endif
}

/// <summary>What PluginMain.Register adds the plugin's parts to</summary>
public sealed unsafe class Plugin
{
    internal Plugin() { }

    /// <summary>Whether the engine offers all of these C.N2_FEATURE_* bits: to go on without a component that needs
    /// them</summary>
    public bool Offers(ulong features) => Engine.Offers(features);

    /// <summary>Registers the component type "&lt;plugin&gt;.&lt;T.TypeName&gt;". Throws when the engine refuses it (it logs the
    /// reason) or lacks a feature its callbacks need: the plugin then does not load.</summary>
    public void Add<T>() where T : Component, IComponent<T>, new()
    {
        // The defaults, and the interfaces, are those of a new one
        var prototype = new T();
        n2_component description = default;
        description.struct_size = (uint)sizeof(n2_component);
        description.field_size = (uint)sizeof(n2_field);
        description.flags = T.Singleton ? C.N2_COMPONENT_SINGLETON : 0;
        if (!Offers(Callbacks.Describe(prototype, &description)))
        {
            throw new EngineException(-1, $"the engine is older than what component {T.TypeName} needs");
        }

        var fields = new Fields<T>();
        T.Describe(fields);
        var bindings = fields.Bindings.ToArray();
        using var arena = new Arena();
        var described = arena.Array<n2_field>(bindings.Length);
        for (var i = 0; i < bindings.Length; ++i)
        {
            var field = bindings[i].Field;
            bindings[i].Default(prototype, arena);
            field.Raw.name = arena.Text(field.Name);
            field.Raw.tooltip = field.TooltipText == null ? null : arena.Text(field.TooltipText);
            if (field.OptionNames is { } names)
            {
                var options = (byte**)arena.Array<nint>(names.Length);
                for (var option = 0; option < names.Length; ++option) options[option] = arena.Text(names[option]);
                field.Raw.options = options;
                field.Raw.option_count = (uint)names.Length;
            }
            described[i] = field.Raw;
        }
        description.name = arena.Text(T.TypeName);
        description.fields = described;
        description.field_count = (uint)bindings.Length;
        // Kept as long as the engine keeps the type: until the process ends
        description.user = Kept<ComponentType>(new ComponentType<T>(bindings));
        if (Engine.Host->register_component(Engine.Host->context, &description) != 0)
        {
            throw new EngineException(-1, $"component {T.TypeName} was refused");
        }
    }

    /// <summary>A function scripts call: Plugins.Get("&lt;plugin&gt;").name(...). An exception is a Lua error.</summary>
    public void AddFunction(string name, Function function)
    {
        using var text = new CText(name, stackalloc byte[CText.Small]);
        if (Engine.Host->register_function(Engine.Host->context, text.Pointer, &Call, Kept(function)) != 0)
        {
            throw new EngineException(-1, $"function {name} was refused");
        }
    }

    /// <summary>What the plugin keeps outside its components, for rollback: at most one, and only for a plugin that has such
    /// state. The plugin's version is then in every snapshot.</summary>
    public void AddState(IPluginState state)
    {
        n2_state_hooks hooks = default;
        hooks.struct_size = (uint)sizeof(n2_state_hooks);
        hooks.user = Kept(state);
        hooks.save = &Callbacks.SavePlugin;
        hooks.load = &Callbacks.LoadPlugin;
        hooks.hash = &Callbacks.HashPlugin;
        if (Engine.Host->register_state(Engine.Host->context, &hooks) != 0) throw new EngineException(-1, "the plugin's state was refused");
    }

    /// <summary>Registers the entity component "&lt;plugin&gt;.&lt;T.TypeName&gt;" (Entities.cs), at most 1024 bytes. Throws when the
    /// engine refuses it or has no entities.</summary>
    public void AddEntityComponent<T>() where T : unmanaged, IEntityComponent<T>
    {
        NeedEntities(T.TypeName);
        if (EngineEntityTypes.Has(T.TypeName)) throw new EngineException(-1, $"entity component {T.TypeName} has the name of one of the engine's");
        var fields = new EntityFields<T>();
        T.Describe(fields);
        using var arena = new Arena();
        var described = arena.Array<n2_entity_field>(fields.Described.Count);
        for (var i = 0; i < fields.Described.Count; ++i)
        {
            var (name, kind, offset) = fields.Described[i];
            described[i].name = arena.Text(name);
            described[i].kind = kind;
            described[i].offset = offset;
        }
        var prototype = new T();
        Aligned<T> aligned = default;
        n2_entity_component description = default;
        description.struct_size = (uint)sizeof(n2_entity_component);
        description.field_size = (uint)sizeof(n2_entity_field);
        description.name = arena.Text(T.TypeName);
        description.size = (uint)sizeof(T);
        description.alignment = (uint)((byte*)&aligned.Value - (byte*)&aligned);
        description.fields = described;
        description.field_count = (uint)fields.Described.Count;
        description.defaults = &prototype;
        description.type = EntityType<T>.At;
        if (Engine.Host->register_entity_component(Engine.Host->context, &description) != 0)
        {
            throw new EngineException(-1, $"entity component {T.TypeName} was refused");
        }
    }

    private struct Aligned<T> where T : unmanaged
    {
        public byte First;
        public T Value;
    }

    /// <summary>Registers a system: new EntitySystem("Cool", static chunk => ...).Writes&lt;Heat&gt;().Reads&lt;Velocity&gt;(). Its
    /// function is called for several chunks at once on different threads (Entities.cs has the rules).</summary>
    public void AddSystem(EntitySystem system)
    {
        NeedEntities(system.Name);
        // Now, on the engine's thread: a system may name any of them in its commands
        EngineEntityTypes.Find();
        using var arena = new Arena();
        n2_system description = default;
        description.struct_size = (uint)sizeof(n2_system);
        description.flags = system.Serial ? C.N2_SYSTEM_SERIAL : 0;
        description.name = arena.Text(system.Name);
        description.stage = (uint)system.Stage;
        description.order = system.Order;
        description.writes = Names(arena, system.Written.ConvertAll(static one => one.Name));
        description.reads = Names(arena, system.Read.ConvertAll(static one => one.Name));
        description.without = Names(arena, system.LeftOut);
        description.write_count = (uint)system.Written.Count;
        description.read_count = (uint)system.Read.Count;
        description.without_count = (uint)system.LeftOut.Count;
        description.update = &Callbacks.RunSystem;
        description.user = Kept(system);
        if (Engine.Host->register_system(Engine.Host->context, &description) != 0) throw new EngineException(-1, $"system {system.Name} was refused");
    }

    private static byte** Names(Arena arena, List<string> names)
    {
        var texts = (byte**)arena.Array<nint>(names.Count);
        for (var i = 0; i < names.Count; ++i) texts[i] = arena.Text(names[i]);
        return texts;
    }

    private void NeedEntities(string what)
    {
        if (!Offers(C.N2_FEATURE_ENTITIES)) throw new EngineException(-1, $"the engine has no entities, which {what} needs");
    }

    private static void* Kept<T>(T target) where T : class => (void*)GCHandle<T>.ToIntPtr(new GCHandle<T>(target));

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int Call(void* user, n2_value* arguments, uint count, n2_value* result, byte* error, uint capacity)
    {
        try
        {
            *result = GCHandle<Function>.FromIntPtr((nint)user).Target(new Arguments(arguments, (int)count)).Raw;
            return 0;
        }
        catch (Exception e) { return Callbacks.Fail(error, capacity, e); }
    }
}

public delegate Result Function(Arguments arguments);

/// <summary>What a script passed, from 0. One that is missing or of another type is an EngineException, which the script gets as
/// an error.</summary>
public readonly unsafe ref struct Arguments
{
    private readonly n2_value* _values;

    internal Arguments(n2_value* values, int count)
    {
        _values = values;
        Count = count;
    }

    public int Count { get; }

    public bool IsNil(int index) => (uint)index >= (uint)Count || _values[index].type == C.N2_TYPE_NIL;
    public bool Bool(int index) => Of(index, C.N2_TYPE_BOOL, "a boolean")->@as.boolean != 0;
    public long Integer(int index) => Of(index, C.N2_TYPE_INT, "an integer")->@as.integer;
    /// <summary>An integer is a number too</summary>
    public double Number(int index) => (uint)index < (uint)Count && _values[index].type == C.N2_TYPE_INT
        ? _values[index].@as.integer
        : Of(index, C.N2_TYPE_NUMBER, "a number")->@as.number;

    /// <summary>The script's own memory (Buffer.New), for this call only: "f32" as float, "f64" as double, "i32" as int, "u8" as
    /// byte</summary>
    public Span<T> Buffer<T>(int index) where T : unmanaged
    {
        var element = typeof(T) == typeof(float) ? C.N2_ELEMENT_F32
            : typeof(T) == typeof(double) ? C.N2_ELEMENT_F64
            : typeof(T) == typeof(int) ? C.N2_ELEMENT_I32
            : typeof(T) == typeof(byte) ? C.N2_ELEMENT_U8
            : throw new EngineException(-1, "a buffer is of float, double, int or byte");
        var buffer = &Of(index, C.N2_TYPE_BUFFER, "a buffer")->@as.buffer;
        if (buffer->element != element) throw new EngineException(-1, $"argument {index + 1} is a buffer of another type");
        return new Span<T>(buffer->data, checked((int)buffer->count));
    }

    private n2_value* Of(int index, uint type, string what) => (uint)index < (uint)Count && _values[index].type == type
        ? &_values[index]
        : throw new EngineException(-1, $"argument {index + 1} is not {what}");
}

/// <summary>What a function gives the script: a number, an integer or a boolean converts to it, and default is nil</summary>
public readonly struct Result
{
    internal readonly n2_value Raw;

    private Result(n2_value raw) => Raw = raw;

    public static implicit operator Result(double number)
    {
        n2_value value = default;
        value.type = C.N2_TYPE_NUMBER;
        value.@as.number = number;
        return new Result(value);
    }

    public static implicit operator Result(long integer)
    {
        n2_value value = default;
        value.type = C.N2_TYPE_INT;
        value.@as.integer = integer;
        return new Result(value);
    }

    public static implicit operator Result(bool boolean)
    {
        n2_value value = default;
        value.type = C.N2_TYPE_BOOL;
        value.@as.boolean = boolean ? 1 : 0;
        return new Result(value);
    }
}
