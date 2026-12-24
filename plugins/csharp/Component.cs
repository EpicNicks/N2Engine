// Component types written as C# classes, over n2_component (docs/scripting-lua.html#native-csharp):
//
//   sealed class Turner : Component, IComponent<Turner>, IOnUpdate
//   {
//       public static string TypeName => "Turner";       // the component type "<plugin>.Turner"
//
//       public double Speed = 90;                        // the initial values are the fields' defaults
//       public double Angle;
//
//       public static void Describe(Fields<Turner> fields)
//       {
//           fields.Add("speed", c => ref c.Speed).Range(0, 3600).Tooltip("Degrees a second");
//           fields.Add("angle", c => ref c.Angle).Replicated();
//       }
//
//       public void OnUpdate(double deltaTime) => Angle += Speed * deltaTime;
//   }
//
//   - The engine owns the values of the fields. They are copied into the members before each callback and the changed ones
//     back after it, so a member that is a field is only current inside a callback, and not in the constructor: use OnAttach.
//   - A callback is an interface below: a method without its interface is never called.
//   - An exception that leaves a callback is the callback's failure: the engine logs the first of each component and drops
//     what it wrote to the fields. Changes made to other members stay.
//   - Everything here is for the engine's main thread, during a callback: after an await, neither holds.
using System.Buffers.Binary;
using System.Reflection;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using System.Text;
using N2.Native;

namespace N2;

/// <summary>The base of a component class</summary>
public abstract class Component
{
    /// <summary>The object the component is on, in a callback</summary>
    public GameObject Self;
}

/// <summary>What Plugin.Add asks of a component class</summary>
public interface IComponent<TSelf> where TSelf : Component, IComponent<TSelf>, new()
{
    /// <summary>Letters, digits and '_': the type is "&lt;plugin&gt;.&lt;TypeName&gt;"</summary>
    static abstract string TypeName { get; }

    /// <summary>Adds the fields</summary>
    static virtual void Describe(Fields<TSelf> fields) { }

    /// <summary>At most one on an object</summary>
    static virtual bool Singleton => false;
}

public interface IOnAttach { void OnAttach(); }
public interface IOnEnable { void OnEnable(); }
public interface IOnDisable { void OnDisable(); }
public interface IOnDestroy { void OnDestroy(); }
public interface IOnUpdate { void OnUpdate(double deltaTime); }
public interface IOnFixedUpdate { void OnFixedUpdate(double deltaTime); }
public interface IOnLateUpdate { void OnLateUpdate(double deltaTime); }
public interface IOnCollisionEnter { void OnCollisionEnter(in Contact contact); }
public interface IOnCollisionStay { void OnCollisionStay(in Contact contact); }
public interface IOnCollisionExit { void OnCollisionExit(in Contact contact); }
public interface IOnTriggerEnter { void OnTriggerEnter(in Contact contact); }
public interface IOnTriggerStay { void OnTriggerStay(in Contact contact); }
public interface IOnTriggerExit { void OnTriggerExit(in Contact contact); }
public interface IOnCollisionEnter2D { void OnCollisionEnter2D(in Contact contact); }
public interface IOnCollisionStay2D { void OnCollisionStay2D(in Contact contact); }
public interface IOnCollisionExit2D { void OnCollisionExit2D(in Contact contact); }
public interface IOnTriggerEnter2D { void OnTriggerEnter2D(in Contact contact); }
public interface IOnTriggerStay2D { void OnTriggerStay2D(in Contact contact); }
public interface IOnTriggerExit2D { void OnTriggerExit2D(in Contact contact); }
public interface IOnMouseEnter { void OnMouseEnter(); }
public interface IOnMouseExit { void OnMouseExit(); }
public interface IOnMouseDown { void OnMouseDown(); }
public interface IOnMouseUp { void OnMouseUp(); }
public interface IOnMouseUpAsButton { void OnMouseUpAsButton(); }

/// <summary>The component's own simulation state (docs/netcode.html#component-state), for members that are no fields: in rollback
/// snapshots, and hashed as the bytes written. SaveState changes nothing; LoadState replaces everything it wrote.</summary>
public interface IComponentState
{
    void SaveState(StateWriter writer);
    /// <summary>The bytes may come from another player: check the values</summary>
    void LoadState(ref StateReader reader);
}

/// <summary>A hash of the state for a component with IComponentState or a plugin's IPluginState: of all that the simulation depends
/// on, equal on every platform for equal states. Without it the bytes that SaveState wrote are hashed, which is right for most; write one
/// when that is too slow, or when equal states can be written differently. It changes nothing.</summary>
public interface IStateHash
{
    ulong HashState();
}

/// <summary>What the whole plugin keeps between calls and its results depend on (docs/netcode.html#plugin-state), for Plugin.AddState:
/// in rollback snapshots and the state hash. It changes only inside the simulation's ticks.</summary>
public interface IPluginState
{
    void SaveState(StateWriter writer);
    /// <summary>The bytes may come from another player: check the values</summary>
    void LoadState(ref StateReader reader);
}

/// <summary>Numbers little-endian; a string as the length of its UTF-8 in 32 bits, then that</summary>
public sealed class StateWriter
{
    private byte[] _bytes = new byte[64];
    private int _length;

    public void Write(bool value) => Room(1)[0] = value ? (byte)1 : (byte)0;
    public void Write(int value) => BinaryPrimitives.WriteInt32LittleEndian(Room(4), value);
    public void Write(uint value) => BinaryPrimitives.WriteUInt32LittleEndian(Room(4), value);
    public void Write(long value) => BinaryPrimitives.WriteInt64LittleEndian(Room(8), value);
    public void Write(ulong value) => BinaryPrimitives.WriteUInt64LittleEndian(Room(8), value);
    public void Write(float value) => BinaryPrimitives.WriteSingleLittleEndian(Room(4), value);
    public void Write(double value) => BinaryPrimitives.WriteDoubleLittleEndian(Room(8), value);
    public void Write(string value)
    {
        var length = Encoding.UTF8.GetByteCount(value);
        Write((uint)length);
        Encoding.UTF8.GetBytes(value, Room(length));
    }

    internal ReadOnlySpan<byte> Bytes => _bytes.AsSpan(0, _length);
    internal void Clear() => _length = 0;

    private Span<byte> Room(int count)
    {
        if (_bytes.Length - _length < count) Array.Resize(ref _bytes, Math.Max(_bytes.Length * 2, _length + count));
        _length += count;
        return _bytes.AsSpan(_length - count, count);
    }
}

/// <summary>Reads it back in the same order; past the end is an EngineException</summary>
public ref struct StateReader(ReadOnlySpan<byte> bytes)
{
    private ReadOnlySpan<byte> _left = bytes;

    public bool ReadBool() => Take(1)[0] != 0;
    public int ReadInt32() => BinaryPrimitives.ReadInt32LittleEndian(Take(4));
    public uint ReadUInt32() => BinaryPrimitives.ReadUInt32LittleEndian(Take(4));
    public long ReadInt64() => BinaryPrimitives.ReadInt64LittleEndian(Take(8));
    public ulong ReadUInt64() => BinaryPrimitives.ReadUInt64LittleEndian(Take(8));
    public float ReadSingle() => BinaryPrimitives.ReadSingleLittleEndian(Take(4));
    public double ReadDouble() => BinaryPrimitives.ReadDoubleLittleEndian(Take(8));
    public string ReadString() => Encoding.UTF8.GetString(Take(ReadUInt32()));

    public readonly int Remaining => _left.Length;

    private ReadOnlySpan<byte> Take(uint count)
    {
        if (count > (uint)_left.Length) throw new EngineException(-1, "the saved state is too short");
        var taken = _left[..(int)count];
        _left = _left[(int)count..];
        return taken;
    }
}

/// <summary>One field's description, given by Fields.Add: each method returns it, to be chained</summary>
public sealed class Field
{
    internal n2_field Raw;
    internal readonly string Name;
    internal string? TooltipText;
    internal string[]? OptionNames;
    internal uint CapacityBytes;

    internal Field(string name, uint kind)
    {
        Name = name;
        Raw.kind = kind;
    }

    /// <summary>Whole and floating-point numbers: the inspector keeps the value in it, and replication clamps to it</summary>
    public Field Range(double minimum, double maximum)
    {
        Raw.flags |= C.N2_FIELD_RANGE;
        (Raw.minimum, Raw.maximum) = (minimum, maximum);
        return this;
    }

    /// <summary>A network server sends it to its clients; with a step, floating-point fields and vectors as whole steps</summary>
    public Field Replicated(double step = 0)
    {
        Raw.flags |= C.N2_FIELD_REPLICATED;
        Raw.replication_step = step;
        return this;
    }

    /// <summary>Shown by the inspector, not editable there</summary>
    public Field ReadOnly()
    {
        Raw.flags |= C.N2_FIELD_READ_ONLY;
        return this;
    }

    /// <summary>Saved, but not shown by the inspector</summary>
    public Field Hidden()
    {
        Raw.flags |= C.N2_FIELD_HIDDEN;
        return this;
    }

    public Field Tooltip(string text)
    {
        TooltipText = text;
        return this;
    }

    /// <summary>The most bytes of UTF-8 a string holds (without it 256, or the default's length when that is more; at most
    /// 4096)</summary>
    public Field Capacity(int bytes)
    {
        CapacityBytes = (uint)bytes;
        return this;
    }
}

/// <summary>What a component class adds its fields to: a name (the key in saved data, and what the inspector shows, "maxSpeed" as
/// "Max Speed") and the member, as c => ref c.Member</summary>
public sealed class Fields<T> where T : Component
{
    /// <summary>Where the member of a component is</summary>
    public delegate ref TMember Member<TMember>(T component);

    internal readonly List<Binding<T>> Bindings = [];

    public unsafe Field Add(string name, Member<bool> member) => Add<bool>(name, C.N2_FIELD_BOOL, member, &Value.Read, &Value.Write);
    /// <summary>The field has 64 bits: a value an int cannot hold is read as the nearest it can</summary>
    public unsafe Field Add(string name, Member<int> member) => Add<int>(name, C.N2_FIELD_INT, member, &Value.Read, &Value.Write);
    public unsafe Field Add(string name, Member<long> member) => Add<long>(name, C.N2_FIELD_INT, member, &Value.Read, &Value.Write);
    public unsafe Field Add(string name, Member<float> member) => Add<float>(name, C.N2_FIELD_FLOAT, member, &Value.Read, &Value.Write);
    public unsafe Field Add(string name, Member<double> member) => Add<double>(name, C.N2_FIELD_FLOAT, member, &Value.Read, &Value.Write);
    public unsafe Field Add(string name, Member<Vector2> member) => Add<Vector2>(name, C.N2_FIELD_VECTOR2, member, &Value.ReadNumbers, &Value.WriteNumbers);
    public unsafe Field Add(string name, Member<Vector3> member) => Add<Vector3>(name, C.N2_FIELD_VECTOR3, member, &Value.ReadNumbers, &Value.WriteNumbers);
    public unsafe Field Add(string name, Member<Vector4> member) => Add<Vector4>(name, C.N2_FIELD_VECTOR4, member, &Value.ReadNumbers, &Value.WriteNumbers);
    public unsafe Field Add(string name, Member<Quaternion> member) => Add<Quaternion>(name, C.N2_FIELD_QUATERNION, member, &Value.ReadNumbers, &Value.WriteNumbers);
    public unsafe Field Add(string name, Member<Color> member) => Add<Color>(name, C.N2_FIELD_COLOR, member, &Value.ReadNumbers, &Value.WriteNumbers);

    /// <summary>A null member is the empty text</summary>
    public Field Add(string name, Member<string> member)
    {
        var binding = new TextBinding<T>(new Field(name, C.N2_FIELD_STRING), member, Bindings.Count);
        Bindings.Add(binding);
        return binding.Field;
    }

    /// <summary>An enum with the values 0, 1, 2, ... Its names are what is saved and shown.</summary>
    public unsafe Field AddEnum<TEnum>(string name, Member<TEnum> member) where TEnum : unmanaged, Enum
    {
        var names = Enum.GetNames<TEnum>();
        for (var i = 0; i < names.Length; ++i)
        {
            if (sizeof(TEnum) != sizeof(int) || !Enum.IsDefined(Unsafe.As<int, TEnum>(ref i)))
            {
                throw new EngineException(-1, $"the field {name}: an enum has the values 0, 1, 2, ... of an int");
            }
        }
        var field = Add<TEnum>(name, C.N2_FIELD_ENUM, member, &Value.ReadEnum, &Value.WriteEnum);
        field.OptionNames = names;
        return field;
    }

    private unsafe Field Add<TMember>(string name, uint kind, Member<TMember> member, delegate*<n2_field_value*, out TMember, void> read,
        delegate*<n2_field_value*, in TMember, void> write)
    {
        var binding = new ValueBinding<T, TMember>(new Field(name, kind), member, read, write);
        Bindings.Add(binding);
        return binding.Field;
    }
}

/// <summary>A member's value from and to the engine's</summary>
internal static unsafe class Value
{
    public static void Read(n2_field_value* from, out bool to) => to = from->integer != 0;
    public static void Write(n2_field_value* to, in bool from) => to->integer = from ? 1 : 0;
    public static void Read(n2_field_value* from, out int to) => to = (int)Math.Clamp(from->integer, int.MinValue, int.MaxValue);
    public static void Write(n2_field_value* to, in int from) => to->integer = from;
    public static void Read(n2_field_value* from, out long to) => to = from->integer;
    public static void Write(n2_field_value* to, in long from) => to->integer = from;
    public static void Read(n2_field_value* from, out float to) => to = (float)from->number[0];
    public static void Write(n2_field_value* to, in float from) => to->number[0] = from;
    public static void Read(n2_field_value* from, out double to) => to = from->number[0];
    public static void Write(n2_field_value* to, in double from) => to->number[0] = from;
    // Vector2 to Color are two to four doubles in the order of n2_field_value.number
    public static void ReadNumbers<T>(n2_field_value* from, out T to) where T : unmanaged => to = *(T*)from->number;
    public static void WriteNumbers<T>(n2_field_value* to, in T from) where T : unmanaged => *(T*)to->number = from;
    public static void ReadEnum<T>(n2_field_value* from, out T to) where T : unmanaged
    {
        var index = (int)from->integer;
        to = *(T*)&index;
    }
    public static void WriteEnum<T>(n2_field_value* to, in T from) where T : unmanaged
    {
        var copy = from;
        to->integer = *(int*)&copy;
    }
}

/// <summary>A field and the member of T that holds it</summary>
internal abstract unsafe class Binding<T>(Field field)
{
    public readonly Field Field = field;

    /// <summary>The engine's value into the member</summary>
    public abstract void Load(T component, ReadText[] texts, n2_field_value* from);
    /// <summary>The member into the engine's value, when it is not what Load read from it</summary>
    public abstract void Store(T component, ReadText[] texts, n2_field_value* to);
    /// <summary>The member of a new component as the field's default</summary>
    public abstract void Default(T prototype, Arena arena);
}

internal sealed unsafe class ValueBinding<T, TMember>(Field field, Fields<T>.Member<TMember> member,
    delegate*<n2_field_value*, out TMember, void> read, delegate*<n2_field_value*, in TMember, void> write) : Binding<T>(field) where T : Component
{
    private readonly delegate*<n2_field_value*, out TMember, void> _read = read;
    private readonly delegate*<n2_field_value*, in TMember, void> _write = write;

    public override void Load(T component, ReadText[] texts, n2_field_value* from) => _read(from, out member(component));

    public override void Store(T component, ReadText[] texts, n2_field_value* to)
    {
        // Left alone when the member still is what was read: a float member of a field that holds a double would round it, and
        // so change a field nobody touched
        ref var value = ref member(component);
        _read(to, out var given);
        if (!EqualityComparer<TMember>.Default.Equals(given, value)) _write(to, in value);
    }

    public override void Default(T prototype, Arena arena)
    {
        fixed (n2_field_value* to = &Field.Raw.default_value) _write(to, in member(prototype));
    }
}

/// <summary>A text field as an instance last read it: a string is made only when the engine's bytes change, not every
/// frame</summary>
internal struct ReadText
{
    public byte[]? Bytes;
    public string Text;
}

internal sealed unsafe class TextBinding<T>(Field field, Fields<T>.Member<string> member, int index) : Binding<T>(field) where T : Component
{
    public override void Load(T component, ReadText[] texts, n2_field_value* from)
    {
        var bytes = new ReadOnlySpan<byte>(from->text.data, (int)from->text.length);
        ref var read = ref texts[index];
        if (read.Bytes == null || !bytes.SequenceEqual(read.Bytes))
        {
            read.Text = Encoding.UTF8.GetString(bytes);
            read.Bytes = bytes.ToArray();
        }
        member(component) = read.Text;
    }

    public override void Store(T component, ReadText[] texts, n2_field_value* to)
    {
        var text = member(component) ?? "";
        if (text == texts[index].Text) return;
        var length = (uint)Encoding.UTF8.GetByteCount(text);
        if (length <= to->text.capacity)
        {
            Encoding.UTF8.GetBytes(text, new Span<byte>(to->text.data, (int)length));
            to->text.length = length;
        }
        else
        {
            // Too long: the engine sees the length, keeps the old text and says so
            to->text.length = to->text.capacity + 1;
        }
    }

    public override void Default(T prototype, Arena arena)
    {
        var length = 0;
        ref var to = ref Field.Raw.default_value.text;
        to.data = arena.Text(member(prototype) ?? "", out length);
        to.length = (uint)length;
        to.capacity = Field.CapacityBytes != 0 ? Field.CapacityBytes : length > C.N2_PLUGIN_DEFAULT_TEXT ? (uint)length : 0;
    }
}

#if N2_CSHARP_MONO
/// <summary>Mono compiles a generic class for the types it sees it used with, and does not see through Fields.Add: the copies of the
/// fields would be interpreted. Every component class shares this code, and an enum that of int. A struct's is not shared, so
/// the copies of vectors, quaternions and colours stay interpreted. Nothing calls this: N2CSharpMono.targets keeps it for the
/// compiler.</summary>
internal static unsafe class MonoInstances
{
    private static void All()
    {
        _ = new ValueBinding<Component, bool>(null!, null!, null, null);
        _ = new ValueBinding<Component, int>(null!, null!, null, null);
        _ = new ValueBinding<Component, long>(null!, null!, null, null);
        _ = new ValueBinding<Component, float>(null!, null!, null, null);
        _ = new ValueBinding<Component, double>(null!, null!, null, null);
    }
}
#endif

/// <summary>What n2_component.user names: a component type</summary>
internal abstract class ComponentType
{
    public abstract Instance Create();
}

/// <summary>What create_instance returned: a component and its fields as they were read</summary>
internal abstract unsafe class Instance
{
    public abstract Component Component { get; }
    public abstract void Load(n2_component_call* call);
    public abstract void Store(n2_component_call* call);
}

internal sealed unsafe class ComponentType<T>(Binding<T>[] bindings) : ComponentType where T : Component, new()
{
    public override Instance Create() => new Of(bindings);

    private sealed class Of(Binding<T>[] bindings) : Instance
    {
        private readonly T _component = new();
        private readonly ReadText[] _texts = new ReadText[bindings.Length];

        public override Component Component => _component;

        public override void Load(n2_component_call* call)
        {
            if (call->field_count != bindings.Length) throw new EngineException(-1, "the engine gave another number of fields than were declared");
            for (var i = 0; i < bindings.Length; ++i) bindings[i].Load(_component, _texts, &call->fields[i]);
        }

        public override void Store(n2_component_call* call)
        {
            for (var i = 0; i < bindings.Length; ++i) bindings[i].Store(_component, _texts, &call->fields[i]);
        }
    }
}

/// <summary>Memory for a description: the engine copies what it points at before the registration returns</summary>
internal sealed unsafe class Arena : IDisposable
{
    private readonly List<nint> _blocks = [];

    public T* Array<T>(int count) where T : unmanaged
    {
        if (count == 0) return null;
        var block = NativeMemory.AllocZeroed((nuint)count, (nuint)sizeof(T));
        _blocks.Add((nint)block);
        return (T*)block;
    }

    public byte* Text(string text) => Text(text, out _);

    public byte* Text(string text, out int length)
    {
        length = Encoding.UTF8.GetByteCount(text);
        var bytes = Array<byte>(length + 1);
        Encoding.UTF8.GetBytes(text, new Span<byte>(bytes, length));
        return bytes;
    }

    public void Dispose()
    {
        foreach (var block in _blocks) NativeMemory.Free((void*)block);
        _blocks.Clear();
    }
}

/// <summary>The functions the engine calls. Nothing thrown leaves them.</summary>
internal static unsafe class Callbacks
{
    /// <summary>1, with a message in the engine's buffer</summary>
    public static int Fail(byte* error, uint capacity, Exception exception)
    {
        if (error == null || capacity == 0) return 1;
        string message;
        try
        {
            // What .NET puts around an exception of a static member's initializer, and of the constructor behind new T()
            while (exception is TypeInitializationException or TargetInvocationException && exception.InnerException is { } inner) exception = inner;
            message = exception is EngineException ? exception.Message : $"{exception.GetType().Name}: {exception.Message}";
        }
        catch (Exception)
        {
            message = "an exception whose message cannot be read";
        }
        // Cut between two characters when it does not fit
        System.Text.Unicode.Utf8.FromUtf16(message, new Span<byte>(error, (int)capacity - 1), out _, out var written);
        error[written] = 0;
        return 1;
    }

    internal static T Target<T>(void* handle) where T : class => GCHandle<T>.FromIntPtr((nint)handle).Target;

    /// <summary>Before a callback: the fields into the members</summary>
    private static Instance Enter(void* handle, n2_component_call* call)
    {
        var instance = Target<Instance>(handle);
        Engine.World = call->world;
        instance.Component.Self = new GameObject(call->self);
        instance.Load(call);
        return instance;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void* Create(void* user)
    {
        const int room = (int)C.N2_PLUGIN_ERROR_CAPACITY;
        var message = stackalloc byte[room];
        try
        {
            return (void*)GCHandle<Instance>.ToIntPtr(new GCHandle<Instance>(Target<ComponentType>(user).Create()));
        }
        catch (Exception e)
        {
            Fail(message, room, e);
            Engine.Host->log(Engine.Host->context, C.N2_LOG_ERROR, message);
            return null;
        }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void Free(void* instance, void* user) => GCHandle<Instance>.FromIntPtr((nint)instance).Dispose();

    private static readonly StateWriter Writer = new(); // kept between saves, which run every tick of a rollback session

    /// <summary>What was written, to the engine</summary>
    private static void Send(delegate* unmanaged[Cdecl]<void*, void*, ulong, int> write, void* to)
    {
        var bytes = Writer.Bytes;
        fixed (byte* data = bytes)
        {
            if (bytes.Length != 0 && write(to, data, (ulong)bytes.Length) != 0) throw new EngineException(-1, "the engine refused the saved state");
        }
    }

    private static void ReadAll(in StateReader reader)
    {
        if (reader.Remaining != 0) throw new EngineException(-1, "LoadState left bytes of the saved state unread");
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int Save(void* instance, void* user, delegate* unmanaged[Cdecl]<void*, void*, ulong, int> write, void* to, byte* error, uint capacity)
    {
        try
        {
            Writer.Clear();
            ((IComponentState)Target<Instance>(instance).Component).SaveState(Writer);
            Send(write, to);
            return 0;
        }
        catch (Exception e) { return Fail(error, capacity, e); }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int Load(void* instance, void* user, void* data, ulong size, byte* error, uint capacity)
    {
        try
        {
            var reader = new StateReader(new ReadOnlySpan<byte>(data, checked((int)size)));
            ((IComponentState)Target<Instance>(instance).Component).LoadState(ref reader);
            ReadAll(reader);
            return 0;
        }
        catch (Exception e) { return Fail(error, capacity, e); }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int Hash(void* instance, void* user, ulong* hash, byte* error, uint capacity)
    {
        try
        {
            *hash = ((IStateHash)Target<Instance>(instance).Component).HashState();
            return 0;
        }
        catch (Exception e) { return Fail(error, capacity, e); }
    }

    // ----- a plugin's state: Plugin.AddState -----

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    public static int SavePlugin(void* user, delegate* unmanaged[Cdecl]<void*, void*, ulong, int> write, void* to, byte* error, uint capacity)
    {
        try
        {
            Writer.Clear();
            Target<IPluginState>(user).SaveState(Writer);
            Send(write, to);
            return 0;
        }
        catch (Exception e) { return Fail(error, capacity, e); }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    public static int LoadPlugin(void* user, void* data, ulong size, byte* error, uint capacity)
    {
        try
        {
            var reader = new StateReader(new ReadOnlySpan<byte>(data, checked((int)size)));
            Target<IPluginState>(user).LoadState(ref reader);
            ReadAll(reader);
            return 0;
        }
        catch (Exception e) { return Fail(error, capacity, e); }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    public static int HashPlugin(void* user, ulong* hash, byte* error, uint capacity)
    {
        try
        {
            var state = Target<IPluginState>(user);
            if (state is IStateHash own)
            {
                *hash = own.HashState();
                return 0;
            }
            Writer.Clear();
            state.SaveState(Writer);
            // FNV-1a
            var sum = 14695981039346656037;
            foreach (var one in Writer.Bytes) sum = unchecked((sum ^ one) * 1099511628211);
            *hash = sum;
            return 0;
        }
        catch (Exception e) { return Fail(error, capacity, e); }
    }

    // ----- a system: Plugin.AddSystem. On any thread, several at once. -----

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    public static int RunSystem(void* user, n2_chunk* chunk, byte* error, uint capacity)
    {
        try
        {
            Engine.InSystem = true;
            var system = Target<EntitySystem>(user);
            system.Update(new Chunk(chunk, system));
            return 0;
        }
        catch (Exception e) { return Fail(error, capacity, e); }
        finally { Engine.InSystem = false; }
    }

    private static Contact Read(n2_contact* from) => new(new GameObject(from->other), (int)from->point_count, *(Vector3*)from->point,
        *(Vector3*)from->normal, *(Vector3*)from->relative_velocity);

    /// <summary>Sets the callbacks of the interfaces the class has, and returns the C.N2_FEATURE_* bits they need</summary>
    public static ulong Describe(Component of, n2_component* description)
    {
        ulong needed = C.N2_FEATURE_WORLD;
        description->create_instance = &Create;
        description->free_instance = &Free;
        if (of is IOnAttach) description->on_attach = &OnAttach;
        if (of is IOnEnable) description->on_enable = &OnEnable;
        if (of is IOnDisable) description->on_disable = &OnDisable;
        if (of is IOnDestroy) description->on_destroy = &OnDestroy;
        if (of is IOnUpdate) description->on_update = &OnUpdate;
        if (of is IOnFixedUpdate) description->on_fixed_update = &OnFixedUpdate;
        if (of is IOnLateUpdate) description->on_late_update = &OnLateUpdate;
        if (of is IOnCollisionEnter)
        {
            needed |= C.N2_FEATURE_EVENTS;
            description->on_collision_enter = &OnCollisionEnter;
        }
        if (of is IOnCollisionStay)
        {
            needed |= C.N2_FEATURE_EVENTS;
            description->on_collision_stay = &OnCollisionStay;
        }
        if (of is IOnCollisionExit)
        {
            needed |= C.N2_FEATURE_EVENTS;
            description->on_collision_exit = &OnCollisionExit;
        }
        if (of is IOnTriggerEnter)
        {
            needed |= C.N2_FEATURE_EVENTS;
            description->on_trigger_enter = &OnTriggerEnter;
        }
        if (of is IOnTriggerStay)
        {
            needed |= C.N2_FEATURE_EVENTS;
            description->on_trigger_stay = &OnTriggerStay;
        }
        if (of is IOnTriggerExit)
        {
            needed |= C.N2_FEATURE_EVENTS;
            description->on_trigger_exit = &OnTriggerExit;
        }
        if (of is IOnCollisionEnter2D)
        {
            needed |= C.N2_FEATURE_EVENTS;
            description->on_collision_enter_2d = &OnCollisionEnter2D;
        }
        if (of is IOnCollisionStay2D)
        {
            needed |= C.N2_FEATURE_EVENTS;
            description->on_collision_stay_2d = &OnCollisionStay2D;
        }
        if (of is IOnCollisionExit2D)
        {
            needed |= C.N2_FEATURE_EVENTS;
            description->on_collision_exit_2d = &OnCollisionExit2D;
        }
        if (of is IOnTriggerEnter2D)
        {
            needed |= C.N2_FEATURE_EVENTS;
            description->on_trigger_enter_2d = &OnTriggerEnter2D;
        }
        if (of is IOnTriggerStay2D)
        {
            needed |= C.N2_FEATURE_EVENTS;
            description->on_trigger_stay_2d = &OnTriggerStay2D;
        }
        if (of is IOnTriggerExit2D)
        {
            needed |= C.N2_FEATURE_EVENTS;
            description->on_trigger_exit_2d = &OnTriggerExit2D;
        }
        if (of is IOnMouseEnter)
        {
            needed |= C.N2_FEATURE_EVENTS;
            description->on_mouse_enter = &OnMouseEnter;
        }
        if (of is IOnMouseExit)
        {
            needed |= C.N2_FEATURE_EVENTS;
            description->on_mouse_exit = &OnMouseExit;
        }
        if (of is IOnMouseDown)
        {
            needed |= C.N2_FEATURE_EVENTS;
            description->on_mouse_down = &OnMouseDown;
        }
        if (of is IOnMouseUp)
        {
            needed |= C.N2_FEATURE_EVENTS;
            description->on_mouse_up = &OnMouseUp;
        }
        if (of is IOnMouseUpAsButton)
        {
            needed |= C.N2_FEATURE_EVENTS;
            description->on_mouse_up_as_button = &OnMouseUpAsButton;
        }
        if (of is IComponentState)
        {
            needed |= C.N2_FEATURE_COMPONENT_STATE;
            description->save_instance = &Save;
            description->load_instance = &Load;
            if (of is IStateHash) description->hash_instance = &Hash;
        }
        else if (of is IStateHash)
        {
            throw new EngineException(-1, $"{of.GetType().Name} has IStateHash without IComponentState");
        }
        return needed;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int OnAttach(void* handle, n2_component_call* call, byte* error, uint capacity)
    {
        try
        {
            var instance = Enter(handle, call);
            ((IOnAttach)instance.Component).OnAttach();
            instance.Store(call);
            return 0;
        }
        catch (Exception e) { return Fail(error, capacity, e); }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int OnEnable(void* handle, n2_component_call* call, byte* error, uint capacity)
    {
        try
        {
            var instance = Enter(handle, call);
            ((IOnEnable)instance.Component).OnEnable();
            instance.Store(call);
            return 0;
        }
        catch (Exception e) { return Fail(error, capacity, e); }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int OnDisable(void* handle, n2_component_call* call, byte* error, uint capacity)
    {
        try
        {
            var instance = Enter(handle, call);
            ((IOnDisable)instance.Component).OnDisable();
            instance.Store(call);
            return 0;
        }
        catch (Exception e) { return Fail(error, capacity, e); }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int OnDestroy(void* handle, n2_component_call* call, byte* error, uint capacity)
    {
        try
        {
            var instance = Enter(handle, call);
            ((IOnDestroy)instance.Component).OnDestroy();
            instance.Store(call);
            return 0;
        }
        catch (Exception e) { return Fail(error, capacity, e); }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int OnUpdate(void* handle, n2_component_call* call, byte* error, uint capacity)
    {
        try
        {
            var instance = Enter(handle, call);
            ((IOnUpdate)instance.Component).OnUpdate(call->delta_time);
            instance.Store(call);
            return 0;
        }
        catch (Exception e) { return Fail(error, capacity, e); }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int OnFixedUpdate(void* handle, n2_component_call* call, byte* error, uint capacity)
    {
        try
        {
            var instance = Enter(handle, call);
            ((IOnFixedUpdate)instance.Component).OnFixedUpdate(call->delta_time);
            instance.Store(call);
            return 0;
        }
        catch (Exception e) { return Fail(error, capacity, e); }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int OnLateUpdate(void* handle, n2_component_call* call, byte* error, uint capacity)
    {
        try
        {
            var instance = Enter(handle, call);
            ((IOnLateUpdate)instance.Component).OnLateUpdate(call->delta_time);
            instance.Store(call);
            return 0;
        }
        catch (Exception e) { return Fail(error, capacity, e); }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int OnCollisionEnter(void* handle, n2_component_call* call, n2_contact* contact, byte* error, uint capacity)
    {
        try
        {
            var instance = Enter(handle, call);
            ((IOnCollisionEnter)instance.Component).OnCollisionEnter(Read(contact));
            instance.Store(call);
            return 0;
        }
        catch (Exception e) { return Fail(error, capacity, e); }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int OnCollisionStay(void* handle, n2_component_call* call, n2_contact* contact, byte* error, uint capacity)
    {
        try
        {
            var instance = Enter(handle, call);
            ((IOnCollisionStay)instance.Component).OnCollisionStay(Read(contact));
            instance.Store(call);
            return 0;
        }
        catch (Exception e) { return Fail(error, capacity, e); }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int OnCollisionExit(void* handle, n2_component_call* call, n2_contact* contact, byte* error, uint capacity)
    {
        try
        {
            var instance = Enter(handle, call);
            ((IOnCollisionExit)instance.Component).OnCollisionExit(Read(contact));
            instance.Store(call);
            return 0;
        }
        catch (Exception e) { return Fail(error, capacity, e); }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int OnTriggerEnter(void* handle, n2_component_call* call, n2_contact* contact, byte* error, uint capacity)
    {
        try
        {
            var instance = Enter(handle, call);
            ((IOnTriggerEnter)instance.Component).OnTriggerEnter(Read(contact));
            instance.Store(call);
            return 0;
        }
        catch (Exception e) { return Fail(error, capacity, e); }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int OnTriggerStay(void* handle, n2_component_call* call, n2_contact* contact, byte* error, uint capacity)
    {
        try
        {
            var instance = Enter(handle, call);
            ((IOnTriggerStay)instance.Component).OnTriggerStay(Read(contact));
            instance.Store(call);
            return 0;
        }
        catch (Exception e) { return Fail(error, capacity, e); }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int OnTriggerExit(void* handle, n2_component_call* call, n2_contact* contact, byte* error, uint capacity)
    {
        try
        {
            var instance = Enter(handle, call);
            ((IOnTriggerExit)instance.Component).OnTriggerExit(Read(contact));
            instance.Store(call);
            return 0;
        }
        catch (Exception e) { return Fail(error, capacity, e); }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int OnCollisionEnter2D(void* handle, n2_component_call* call, n2_contact* contact, byte* error, uint capacity)
    {
        try
        {
            var instance = Enter(handle, call);
            ((IOnCollisionEnter2D)instance.Component).OnCollisionEnter2D(Read(contact));
            instance.Store(call);
            return 0;
        }
        catch (Exception e) { return Fail(error, capacity, e); }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int OnCollisionStay2D(void* handle, n2_component_call* call, n2_contact* contact, byte* error, uint capacity)
    {
        try
        {
            var instance = Enter(handle, call);
            ((IOnCollisionStay2D)instance.Component).OnCollisionStay2D(Read(contact));
            instance.Store(call);
            return 0;
        }
        catch (Exception e) { return Fail(error, capacity, e); }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int OnCollisionExit2D(void* handle, n2_component_call* call, n2_contact* contact, byte* error, uint capacity)
    {
        try
        {
            var instance = Enter(handle, call);
            ((IOnCollisionExit2D)instance.Component).OnCollisionExit2D(Read(contact));
            instance.Store(call);
            return 0;
        }
        catch (Exception e) { return Fail(error, capacity, e); }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int OnTriggerEnter2D(void* handle, n2_component_call* call, n2_contact* contact, byte* error, uint capacity)
    {
        try
        {
            var instance = Enter(handle, call);
            ((IOnTriggerEnter2D)instance.Component).OnTriggerEnter2D(Read(contact));
            instance.Store(call);
            return 0;
        }
        catch (Exception e) { return Fail(error, capacity, e); }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int OnTriggerStay2D(void* handle, n2_component_call* call, n2_contact* contact, byte* error, uint capacity)
    {
        try
        {
            var instance = Enter(handle, call);
            ((IOnTriggerStay2D)instance.Component).OnTriggerStay2D(Read(contact));
            instance.Store(call);
            return 0;
        }
        catch (Exception e) { return Fail(error, capacity, e); }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int OnTriggerExit2D(void* handle, n2_component_call* call, n2_contact* contact, byte* error, uint capacity)
    {
        try
        {
            var instance = Enter(handle, call);
            ((IOnTriggerExit2D)instance.Component).OnTriggerExit2D(Read(contact));
            instance.Store(call);
            return 0;
        }
        catch (Exception e) { return Fail(error, capacity, e); }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int OnMouseEnter(void* handle, n2_component_call* call, byte* error, uint capacity)
    {
        try
        {
            var instance = Enter(handle, call);
            ((IOnMouseEnter)instance.Component).OnMouseEnter();
            instance.Store(call);
            return 0;
        }
        catch (Exception e) { return Fail(error, capacity, e); }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int OnMouseExit(void* handle, n2_component_call* call, byte* error, uint capacity)
    {
        try
        {
            var instance = Enter(handle, call);
            ((IOnMouseExit)instance.Component).OnMouseExit();
            instance.Store(call);
            return 0;
        }
        catch (Exception e) { return Fail(error, capacity, e); }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int OnMouseDown(void* handle, n2_component_call* call, byte* error, uint capacity)
    {
        try
        {
            var instance = Enter(handle, call);
            ((IOnMouseDown)instance.Component).OnMouseDown();
            instance.Store(call);
            return 0;
        }
        catch (Exception e) { return Fail(error, capacity, e); }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int OnMouseUp(void* handle, n2_component_call* call, byte* error, uint capacity)
    {
        try
        {
            var instance = Enter(handle, call);
            ((IOnMouseUp)instance.Component).OnMouseUp();
            instance.Store(call);
            return 0;
        }
        catch (Exception e) { return Fail(error, capacity, e); }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int OnMouseUpAsButton(void* handle, n2_component_call* call, byte* error, uint capacity)
    {
        try
        {
            var instance = Enter(handle, call);
            ((IOnMouseUpAsButton)instance.Component).OnMouseUpAsButton();
            instance.Store(call);
            return 0;
        }
        catch (Exception e) { return Fail(error, capacity, e); }
    }
}
