using N2;

/// <summary>Reaches everything of the engine that Everything does not: harness.c has the same numbers, writes down each call it gets, and
/// gives the answers that are checked here. An unexpected one is this callback's failure.</summary>
sealed class Reach : Component, IComponent<Reach>, IOnUpdate
{
    public int What;
    public string Said = "";

    private Entity _kept;

    public static string TypeName => "Reach";

    public static void Describe(Fields<Reach> fields)
    {
        fields.Add("what", c => ref c.What);
        fields.Add("said", c => ref c.Said).Capacity(64);
    }

    private static void Expect(bool holds, [System.Runtime.CompilerServices.CallerArgumentExpression(nameof(holds))] string what = "")
    {
        if (!holds) throw new InvalidOperationException("not true: " + what);
    }

    private static string Refusal(Action act)
    {
        try { act(); }
        catch (EngineException e) { return $"{e.Code} {e.Message}"; }
        return "nothing was refused";
    }

    public void OnUpdate(double deltaTime)
    {
        switch (What)
        {
            case 1: Layers(); break;
            case 2: Queries(); break;
            case 3: Queries2D(); break;
            case 4: Bodies(); break;
            case 5: References(); break;
            case 6: ComponentsOfSelf(); break;
            case 7: Entities(); break;
            case 8: Crowds(); break;
            case 9: Said = Refusal(() => Self.Entities.Create(new EntityValues { new Unregistered { Value = new Entity(1, 1) } }))[..53]; break;
        }
    }

    private void Layers()
    {
        Self.Layer = 3;
        Self.SetLayer(4, recursive: true);
        Expect(Self.Layer == 7);
        Expect(Physics.LayerMask() == 0);
        Expect(Physics.LayerMask("Enemy", "Wall") == ((1 << 5) | (1 << 4)));
        Said = Refusal(() => Physics.LayerMask("nobody has this one"));
    }

    private static void ExpectHits(Hit[] hits, int count)
    {
        Expect(hits.Length == count);
        for (var i = 0; i < count; ++i)
        {
            Expect(hits[i] == new Hit(new GameObject(2), new ComponentRef((ulong)(100 + i)), new Vector3(i, 1, 2), new Vector3(0, 1, 0), i + 0.5));
        }
    }

    private void Queries()
    {
        Vector3 from = new(1, 2, 3), way = new(0, 0, -1);
        var hit = Physics.Raycast(from, way, 50, layers: 6, ignoreTriggers: true);
        Expect(hit?.Object.Handle == 2 && hit?.Collider.Handle == 100 && hit?.Distance == 0.5);
        ExpectHits(Physics.RaycastAll(from, way), 20); // more than there is room for at first
        Expect(Physics.SphereCast(from, 0.5, way) != null);
        Expect(Physics.CapsuleCast(from, new Vector3(1, 4, 3), 0.25, way) != null);
        ExpectHits(Physics.OverlapSphere(from, 2), 20);
        ExpectHits(Physics.OverlapBox(from, new Vector3(1, 2, 3)), 20);
        ExpectHits(Physics.OverlapBox(from, new Vector3(1, 2, 3), new Quaternion(1, 0, 0, 0), 2), 20);
        ExpectHits(Physics.OverlapCapsule(from, new Vector3(1, 4, 3), 0.25), 20);
        Expect(Physics.Raycast(from, default) == null);
    }

    private void Queries2D()
    {
        Vector2 from = new(1, 2), way = new(0, -1);
        Expect(Physics.Raycast2D(from, way, 5) != null);
        ExpectHits(Physics.RaycastAll2D(from, way), 20);
        Expect(Physics.CircleCast2D(from, 0.5, way) != null);
        Expect(Physics.BoxCast2D(from, new Vector2(1, 2), 0.75, way) != null);
        ExpectHits(Physics.OverlapCircle2D(from, 2, ignoreTriggers: true), 20);
        ExpectHits(Physics.OverlapBox2D(from, new Vector2(1, 2), 0.75), 20);
    }

    private void Bodies()
    {
        Self.AddForce(new Vector3(1, 2, 3));
        Self.AddImpulse(new Vector3(4, 5, 6));
        Expect(Self.Velocity == new Vector3(1, 2, 3) && Self.AngularVelocity == new Vector3(4, 5, 6));
        Self.Velocity = new Vector3(7, 8, 9);
        Self.AngularVelocity = new Vector3(0, 1, 0);
        Self.AddForce2D(new Vector2(1, 2));
        Self.AddImpulse2D(new Vector2(3, 4));
        Self.AddTorque2D(5);
        Self.AddAngularImpulse2D(-6);
        Expect(Self.Velocity2D == new Vector2(1, 2) && Self.AngularVelocity2D == 6);
        Self.Velocity2D = new Vector2(7, 8);
        Self.AngularVelocity2D = 9;
        Said = Refusal(() => new GameObject(2).AddForce(default));
    }

    private void References()
    {
        var other = Self.FindComponent("Joint");
        Expect(other.GetObject("target") == new GameObject(2) && !other.GetComponent("body").Exists);
        other.Set("target", default(GameObject));
        Expect(!other.GetObject("target").Exists);
        other.Set("target", Self);
        other.Set("body", new ComponentRef(5));
        Expect(other.GetObject("target") == Self && other.GetComponent("body").Handle == 5);

        other.Set("two", new Vector2(1, 2));
        other.Set("three", new Vector3(1, 2, 3));
        other.Set("four", new Vector4(1, 2, 3, 4));
        other.Set("turn", new Quaternion(0, 1, 0, 0));
        other.Set("tint", new Color(1, 0.5, 0.25, 0.75));
        Expect(other.GetVector2("two") == new Vector2(1, 2) && other.GetVector3("three") == new Vector3(1, 2, 3));
        Expect(other.GetVector4("four") == new Vector4(1, 2, 3, 4) && other.GetQuaternion("turn") == new Quaternion(0, 1, 0, 0));
        Expect(other.GetColor("tint") == new Color(1, 0.5, 0.25, 0.75));
        Expect(Refusal(() => other.GetVector2("three")).StartsWith("4 three"));
        Said = Refusal(() => other.Set("body", Self));
    }

    private void ComponentsOfSelf()
    {
        var all = Self.Components();
        Expect(all.Length == 3 && all[0].Handle == 5 && !all[1].Exists && all[2].Handle == 6);
        Expect(all[2].Type == "Joint" && all[2].Active);
        all[2].Active = false;
        Expect(!all[2].Active);
        Said = $"{all[2]} {Self}";
    }

    private void Entities()
    {
        var store = Self.Entities;
        var bullet = new EntityValues { new Position(1, 2, 3), new Heat { Degrees = 30 } };
        _kept = store.Create(bullet);
        Expect(_kept == new Entity(10, 1));
        var many = store.CreateMany(3, bullet);
        Expect(many.Length == 3 && many[2] == new Entity(13, 1));
        Expect(store.Create([]) == new Entity(14, 1));
        Expect(store.Spawn("res://fish.prefab") == new Entity(15, 1));
        Expect(store.SpawnMany(2, "res://fish.prefab", bullet)[1] == new Entity(17, 1));

        // The harness keeps one Heat
        Expect(store.TryGet<Heat>(_kept, out var heat) && heat.Degrees == 30 && heat is { Count: 5, On: true });
        heat.Degrees = 40;
        Expect(store.Set(_kept, heat) && store.TryGet(_kept, out heat) && heat.Degrees == 40);
        Expect(!store.TryGet<Velocity>(_kept, out _) && !store.TryGet<Heat>(default, out _));
        Expect(store.Remove<Heat>(_kept) && !store.Remove<Heat>(_kept));
        Expect(store.Destroy(_kept) && !store.Destroy(default));

        Expect(store.Count() == 40 && store.With<Heat>().Count() == 39);
        var found = store.With<Heat>().With<Frozen>().With<Position>().ToArray();
        Expect(found.Length == 37 && found[36] == new Entity(36, 1));
        Expect(store.With<Heat>().First() == new Entity(0, 1));
        var near = store.Near(new Vector3(1, 2, 3), 4);
        Expect(near.Length == 40 && near[39] == new NearEntity(new Entity(39, 1), 39.5f));
        Expect(store.Near(new Vector3(1, 2, 3), 4, most: 2).Length == 2);
        Expect(store.With<Heat>().Near(new Vector3(1, 2, 3), 4, most: 35).Length == 35);
        Expect(store.Raycast(new Vector3(1, 2, 3), new Vector3(0, 0, 1), 9) == new EntityRayHit(new Entity(8, 1), 2.5, new Vector3(1, 2, 5.5)));
        Expect(store.With<Heat>().Raycast(new Vector3(1, 2, 3), new Vector3(0, 0, 1), 9) == null);
        Expect(Engine.FindAsset("Cube").Exists && !Engine.FindAsset("nothing").Exists);
    }

    private void Crowds()
    {
        var crowd = new Crowd(new ComponentRef(6));
        crowd.SetValue(new Heat { Degrees = 1 });
        Expect(crowd.Spawn(200) == 150 && crowd.Spawn(20, new Vector3(1, 2, 3)) == 15);
        Expect(crowd.Count == 165);
        crowd.Clear();
    }
}
