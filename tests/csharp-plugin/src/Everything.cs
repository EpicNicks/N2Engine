using N2;

/// <summary>A field of every kind, and an OnUpdate that does what Count says. harness.c has the same numbers.</summary>
sealed class Everything : Component, IComponent<Everything>, IOnAttach, IOnUpdate, IOnDestroy, IOnTriggerEnter2D, IOnMouseDown
{
    public enum Mode { Idle, Busy, Done }

    public bool On = true;
    public int Count = 7;
    public long Big = 1L << 40;
    public float Ratio = 0.5f;
    public double Exact = 0.1;
    public string Text = "gr\u00fcn";
    public Vector2 Two = new(1, 2);
    public Vector3 Three = new(1, 2, 3);
    public Vector4 Four = new(1, 2, 3, 4);
    public Quaternion Turn = Quaternion.Identity;
    public Color Tint = Color.White;
    public Mode Doing = Mode.Busy;

    private sealed class Node
    {
        public Node? Next;
        public int Value;
    }

    private readonly Node?[] _kept = new Node?[1];
    private int _attached;

    public static string TypeName => "Everything";
    public static bool Singleton => true;

    public static void Describe(Fields<Everything> fields)
    {
        fields.Add("on", c => ref c.On);
        fields.Add("count", c => ref c.Count).Range(0, 100).Tooltip("What to do");
        fields.Add("big", c => ref c.Big).Hidden();
        fields.Add("ratio", c => ref c.Ratio).Replicated(0.25);
        fields.Add("exact", c => ref c.Exact);
        fields.Add("text", c => ref c.Text).Capacity(8);
        fields.Add("two", c => ref c.Two);
        fields.Add("three", c => ref c.Three);
        fields.Add("four", c => ref c.Four);
        fields.Add("turn", c => ref c.Turn);
        fields.Add("tint", c => ref c.Tint);
        fields.AddEnum("doing", c => ref c.Doing);
    }

    public void OnAttach() => ++_attached;

    public unsafe void OnUpdate(double deltaTime)
    {
        switch (Count)
        {
            case 0: // reads only
                break;
            case 1:
                (On, Big, Ratio, Exact, Text) = (false, Big + 1, 0.25f, deltaTime, "caf\u00e9");
                (Two, Three, Four) = (Two * 2, Three + new Vector3(0, 0, 1), new Vector4(4, 3, 2, 1));
                (Turn, Tint, Doing) = (new Quaternion(1, 0, 0, 0), new Color(0, 0.5, 1, 0.25), Mode.Done);
                break;
            case 2:
                Text = "nine bytes";
                break;
            case 3: // the write before it is dropped
                Text = "lost";
                throw new InvalidOperationException("a message of the plugin \u2713");
            case 4:
                _kept[0] = null;
                Count = _kept[0]!.Value;
                break;
            case 5:
                Count = new Dictionary<string, int> { ["a"] = 1 }[Text];
                break;
            case 6: // garbage, and a list that must outlive its collection
                for (var i = 0; i < 2_000_000; ++i)
                {
                    var node = new Node { Value = i };
                    if (i % 1000 == 0) (node.Next, _kept[0]) = (_kept[0], node);
                }
                GC.Collect(); // how much garbage starts one depends on the processor's cache
                Big = 0;
                for (var node = _kept[0]; node != null; node = node.Next) ++Big;
                Doing = GC.CollectionCount(0) > 0 ? Mode.Done : Mode.Idle;
                break;
            case 7:
                Text = string.Join("", Enumerable.Range(1, 4).Where(n => n % 2 == 1).Select(n => $"{n / 2.0}"));
                break;
            case 8:
                Engine.Log($"{Self.Name} {_attached}");
                var body = Self.AddComponent("Rigidbody");
                body.Set("mass", 2);
                body.Set("bodyType", "Kinematic");
                body.Set("serial", (1L << 53) + 1); // no double is this number
                if (body.GetInteger("serial") != (1L << 53) + 1) throw new InvalidOperationException("serial");
                Text = body.GetString("bodyType");
                Exact = body.GetNumber("mass");
                break;
            case 9: // the engine's refusal is an exception
                new GameObject(99).Destroy();
                break;
            case 10:
                try { _ = new GameObject(99).Position; }
                catch (EngineException e) { Big = e.Code; }
                break;
            case 11: // a call that has a struct by value; an exception above goes through a method with one too
                Big = Engine.World->remove_entity_value(Engine.World->context, Self.Handle, new N2.Native.n2_entity { slot = 7, generation = 9 }, 3);
                break;
        }
    }

    public void OnTriggerEnter2D(in Contact contact) => (Three, Count) = (contact.RelativeVelocity, (int)contact.Other.Handle);

    public void OnMouseDown() => On = !On;

    public void OnDestroy() => Engine.LogWarning("destroyed");
}

/// <summary>Its second instance cannot be made: the first is the prototype that Plugin.Add takes the defaults from</summary>
sealed class Broken : Component, IComponent<Broken>
{
    private static int _made;

    public Broken()
    {
        if (++_made > 1) throw new NotSupportedException("no more");
    }

    public static string TypeName => "Broken";
}
