// Asking the loaded scene what a ray meets and what a shape touches, over n2_world's cast and overlap
// (docs/scripting-lua.html#native-csharp). In a component's callbacks.
using N2.Native;

namespace N2;

/// <summary>One collider a query found. An overlap gives its object and collider only; in 2D every z is 0. The distance is 0 for a
/// start inside the collider.</summary>
public readonly record struct Hit(GameObject Object, ComponentRef Collider, Vector3 Point, Vector3 Normal, double Distance);

/// <summary>
/// Questions to the physics world. A direction need not be of length 1. The options are those of all of them:
/// maxDistance (0: no limit), layers (LayerMask("Enemy", "Wall"); 0: every layer but Ignore Raycast) and ignoreTriggers.
/// </summary>
public static unsafe class Physics
{
    /// <summary>The layers of these names, for a query's layers. A name no layer has is an EngineException.</summary>
    public static uint LayerMask(params ReadOnlySpan<string> names)
    {
        var world = Engine.Later("LayerMask");
        uint mask = 0;
        foreach (var name in names) mask |= LayerBit(world, name);
        return mask;
    }

    private static uint LayerBit(n2_world* world, string name)
    {
        using var text = new CText(name, stackalloc byte[CText.Small]);
        uint bit;
        Engine.Check(world->get_layer_mask(world->context, text.Pointer, &bit), name);
        return bit;
    }

    // ----- 3D -----

    /// <summary>The nearest collider along a ray, or null</summary>
    public static Hit? Raycast(Vector3 origin, Vector3 direction, double maxDistance = 0, uint layers = 0, bool ignoreTriggers = false)
    {
        var query = Along(C.N2_PHYSICS_3D, C.N2_SHAPE_RAY, origin, direction, maxDistance, layers, ignoreTriggers);
        return Nearest(&query, "Raycast");
    }

    /// <summary>Every collider along it, the nearest first</summary>
    public static Hit[] RaycastAll(Vector3 origin, Vector3 direction, double maxDistance = 0, uint layers = 0, bool ignoreTriggers = false)
    {
        var query = Along(C.N2_PHYSICS_3D, C.N2_SHAPE_RAY, origin, direction, maxDistance, layers, ignoreTriggers);
        return AllAlong(&query, "RaycastAll");
    }

    /// <summary>The first collider a ball meets on its way. It cannot leave out triggers.</summary>
    public static Hit? SphereCast(Vector3 origin, double radius, Vector3 direction, double maxDistance = 0, uint layers = 0)
    {
        var query = Along(C.N2_PHYSICS_3D, C.N2_SHAPE_SPHERE, origin, direction, maxDistance, layers, false);
        query.radius = radius;
        return Nearest(&query, "SphereCast");
    }

    /// <summary>from and to are the centres of the capsule's round ends</summary>
    public static Hit? CapsuleCast(Vector3 from, Vector3 to, double radius, Vector3 direction, double maxDistance = 0, uint layers = 0,
        bool ignoreTriggers = false)
    {
        var query = Along(C.N2_PHYSICS_3D, C.N2_SHAPE_CAPSULE, from, direction, maxDistance, layers, ignoreTriggers);
        *(Vector3*)query.end = to;
        query.radius = radius;
        return Nearest(&query, "CapsuleCast");
    }

    /// <summary>Every collider that touches the ball, each once</summary>
    public static Hit[] OverlapSphere(Vector3 center, double radius, uint layers = 0, bool ignoreTriggers = false)
    {
        var query = At(C.N2_PHYSICS_3D, C.N2_SHAPE_SPHERE, center, layers, ignoreTriggers);
        query.radius = radius;
        return Touching(&query, "OverlapSphere");
    }

    /// <summary>halfExtents go from the box's middle to its sides</summary>
    public static Hit[] OverlapBox(Vector3 center, Vector3 halfExtents, Quaternion? rotation = null, uint layers = 0, bool ignoreTriggers = false)
    {
        var query = At(C.N2_PHYSICS_3D, C.N2_SHAPE_BOX, center, layers, ignoreTriggers);
        *(Vector3*)query.half_extents = halfExtents;
        *(Quaternion*)query.rotation = rotation ?? Quaternion.Identity;
        return Touching(&query, "OverlapBox");
    }

    public static Hit[] OverlapCapsule(Vector3 from, Vector3 to, double radius, uint layers = 0, bool ignoreTriggers = false)
    {
        var query = At(C.N2_PHYSICS_3D, C.N2_SHAPE_CAPSULE, from, layers, ignoreTriggers);
        *(Vector3*)query.end = to;
        query.radius = radius;
        return Touching(&query, "OverlapCapsule");
    }

    // ----- 2D: the colliders with 2D in their name -----

    public static Hit? Raycast2D(Vector2 origin, Vector2 direction, double maxDistance = 0, uint layers = 0, bool ignoreTriggers = false)
    {
        var query = Along(C.N2_PHYSICS_2D, C.N2_SHAPE_RAY, Flat(origin), Flat(direction), maxDistance, layers, ignoreTriggers);
        return Nearest(&query, "Raycast2D");
    }

    public static Hit[] RaycastAll2D(Vector2 origin, Vector2 direction, double maxDistance = 0, uint layers = 0, bool ignoreTriggers = false)
    {
        var query = Along(C.N2_PHYSICS_2D, C.N2_SHAPE_RAY, Flat(origin), Flat(direction), maxDistance, layers, ignoreTriggers);
        return AllAlong(&query, "RaycastAll2D");
    }

    public static Hit? CircleCast2D(Vector2 origin, double radius, Vector2 direction, double maxDistance = 0, uint layers = 0,
        bool ignoreTriggers = false)
    {
        var query = Along(C.N2_PHYSICS_2D, C.N2_SHAPE_SPHERE, Flat(origin), Flat(direction), maxDistance, layers, ignoreTriggers);
        query.radius = radius;
        return Nearest(&query, "CircleCast2D");
    }

    /// <summary>angle in radians, counter-clockwise</summary>
    public static Hit? BoxCast2D(Vector2 origin, Vector2 halfExtents, double angle, Vector2 direction, double maxDistance = 0, uint layers = 0,
        bool ignoreTriggers = false)
    {
        var query = Along(C.N2_PHYSICS_2D, C.N2_SHAPE_BOX, Flat(origin), Flat(direction), maxDistance, layers, ignoreTriggers);
        *(Vector3*)query.half_extents = Flat(halfExtents);
        query.angle = angle;
        return Nearest(&query, "BoxCast2D");
    }

    public static Hit[] OverlapCircle2D(Vector2 center, double radius, uint layers = 0, bool ignoreTriggers = false)
    {
        var query = At(C.N2_PHYSICS_2D, C.N2_SHAPE_SPHERE, Flat(center), layers, ignoreTriggers);
        query.radius = radius;
        return Touching(&query, "OverlapCircle2D");
    }

    public static Hit[] OverlapBox2D(Vector2 center, Vector2 halfExtents, double angle = 0, uint layers = 0, bool ignoreTriggers = false)
    {
        var query = At(C.N2_PHYSICS_2D, C.N2_SHAPE_BOX, Flat(center), layers, ignoreTriggers);
        *(Vector3*)query.half_extents = Flat(halfExtents);
        query.angle = angle;
        return Touching(&query, "OverlapBox2D");
    }

    // ----- -----

    private static Vector3 Flat(Vector2 from) => new(from.X, from.Y, 0);

    private static n2_query At(uint dimensions, uint shape, Vector3 origin, uint layers, bool ignoreTriggers)
    {
        n2_query query = default;
        query.struct_size = (uint)sizeof(n2_query);
        query.hit_size = (uint)sizeof(n2_hit);
        query.dimensions = dimensions;
        query.shape = shape;
        query.flags = ignoreTriggers ? C.N2_QUERY_IGNORE_TRIGGERS : 0;
        query.layer_mask = layers;
        *(Vector3*)query.origin = origin;
        return query;
    }

    private static n2_query Along(uint dimensions, uint shape, Vector3 origin, Vector3 direction, double maxDistance, uint layers, bool ignoreTriggers)
    {
        var query = At(dimensions, shape, origin, layers, ignoreTriggers);
        *(Vector3*)query.direction = direction;
        query.max_distance = maxDistance;
        return query;
    }

    private static Hit Read(n2_hit* from) => new(new GameObject(from->@object), new ComponentRef(from->collider), *(Vector3*)from->point,
        *(Vector3*)from->normal, from->distance);

    private static Hit? Nearest(n2_query* query, string what)
    {
        var world = Engine.Later(what);
        n2_hit hit = default;
        uint found = 0;
        Engine.Check(world->cast(world->context, query, &hit, 1, &found), what);
        return found != 0 ? Read(&hit) : null;
    }

    private static Hit[] AllAlong(n2_query* query, string what)
    {
        query->flags |= C.N2_QUERY_ALL;
        return Collect(Engine.Later(what)->cast, query, what);
    }

    private static Hit[] Touching(n2_query* query, string what) => Collect(Engine.Later(what)->overlap, query, what);

    private static Hit[] Collect(delegate* unmanaged[Cdecl]<void*, n2_query*, n2_hit*, uint, uint*, int> ask, n2_query* query, string what)
    {
        const int small = 16;
        var few = stackalloc n2_hit[small];
        uint found = 0;
        Engine.Check(ask(Engine.World->context, query, few, small, &found), what);
        if (found <= small) return Read(few, (int)found);
        var room = found;
        fixed (n2_hit* many = new n2_hit[room])
        {
            Engine.Check(ask(Engine.World->context, query, many, room, &found), what);
            return Read(many, (int)Math.Min(found, room));
        }
    }

    private static Hit[] Read(n2_hit* from, int count)
    {
        var hits = new Hit[count];
        for (var i = 0; i < count; ++i) hits[i] = Read(&from[i]);
        return hits;
    }
}
