using N2;

namespace N2Sample;

/// <summary>Moves its object towards the one named Target, at Speed units a second</summary>
sealed class Follower : Component, IComponent<Follower>, IOnUpdate, IOnCollisionEnter
{
    public enum Phase
    {
        Searching,
        Following,
        Arrived,
    }

    public string Target = "Player";
    public double Speed = 3;
    public double StopDistance = 1;
    public Vector3 Offset;
    public Phase State;
    public long Touches;

    private GameObject _found;

    public static string TypeName => "Follower";

    public static void Describe(Fields<Follower> fields)
    {
        fields.Add("target", c => ref c.Target).Capacity(64).Tooltip("The name of the object to follow");
        fields.Add("speed", c => ref c.Speed).Range(0, 100).Tooltip("Units a second");
        fields.Add("stopDistance", c => ref c.StopDistance).Range(0, 100);
        fields.Add("offset", c => ref c.Offset).Tooltip("Added to the target's position");
        fields.AddEnum("state", c => ref c.State).ReadOnly();
        fields.Add("touches", c => ref c.Touches).ReadOnly().Tooltip("Collisions begun");
    }

    public void OnUpdate(double deltaTime)
    {
        // A handle stays good until its object is destroyed; then the name is looked for again
        if (!_found.IsAlive) _found = Self.FindInScene(Target);
        if (!_found.Exists || _found == Self || !_found.HasTransform)
        {
            State = Phase.Searching;
            return;
        }
        var way = _found.Position + Offset - Self.Position;
        var distance = way.Length;
        var left = distance - StopDistance;
        if (!(left > 1e-6))
        {
            State = Phase.Arrived;
            return;
        }
        Self.SetPosition(Self.Position + way * (Math.Min(Speed * deltaTime, left) / distance));
        State = Phase.Following;
    }

    public void OnCollisionEnter(in Contact contact) => ++Touches;
}
