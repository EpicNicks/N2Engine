using N2;

namespace N2Sample;

/// <summary>Rolls a die every fixed step. Its random stream is a plain member, and IComponentState puts it in rollback snapshots
/// (docs/netcode.html#component-state), so a rollback rolls the same numbers again.</summary>
sealed class Dice : Component, IComponent<Dice>, IOnFixedUpdate, IComponentState
{
    public int Sides = 6;
    public int Last;

    private uint _stream = 0x9E3779B9;

    public static string TypeName => "Dice";

    public static void Describe(Fields<Dice> fields)
    {
        fields.Add("sides", c => ref c.Sides).Range(2, 100).Tooltip("Faces of the die");
        fields.Add("last", c => ref c.Last).Replicated().ReadOnly().Tooltip("The last roll");
    }

    public void OnFixedUpdate(double deltaTime)
    {
        // Logged; nothing is written back
        if (Sides < 2) throw new ArgumentException("a die has at least 2 sides");
        _stream ^= _stream << 13;
        _stream ^= _stream >> 17;
        _stream ^= _stream << 5;
        Last = (int)(_stream % (uint)Sides) + 1;
    }

    public void SaveState(StateWriter writer) => writer.Write(_stream);

    public void LoadState(ref StateReader reader)
    {
        var stream = reader.ReadUInt32();
        if (stream == 0) throw new InvalidDataException("a xorshift stream is never 0"); // it may come from another player
        _stream = stream;
    }
}
