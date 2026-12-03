#pragma once

// One 2D physics world, owned by its Scene and created by the first 2D component that attaches, so a scene without any has no
// world and no cost. It is abstract so that the only code naming Box2D is Physics2DWorld.cpp: with N2ENGINE_USE_BOX2D=OFF,
// Create returns null, the components cope with that, and no Box2D code is in the binary (docs/physics2d.html#stripping).
// Main thread only.

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

#include <math/Vector2.hpp>
#include <math/Vector3.hpp>

#include "engine/physics/PhysicsHandle.hpp"
#include "engine/physics/PhysicsMaterial.hpp"
#include "engine/physics/Raycast.hpp"
#include "engine/physics2d/Physics2DTypes.hpp"

namespace N2Engine::Physics2D
{
    using Physics::PhysicsBodyHandle;
    using Physics::QueryTriggers;

    struct BodyDesc2D
    {
        BodyType2D type = BodyType2D::Static;
        GameObject *owner = nullptr;
        Rigidbody2D *rigidbody = nullptr; // null for a collider's own static body
        Math::Vector2 linearVelocity;
        float angularVelocity = 0.0f;
        float linearDamping = 0.0f;
        float angularDamping = 0.0f;
        float gravityScale = 1.0f;
        bool fixedRotation = false;
        bool bullet = false;
        bool enabled = true;
    };

    struct ShapeDesc2D
    {
        enum class Kind : std::uint8_t
        {
            Box,
            Circle,
            Polygon
        };

        Kind kind = Kind::Box;
        Math::Vector2 offset;
        Math::Vector2 halfExtents{0.5f, 0.5f}; // Box
        float radius = 0.5f;                   // Circle
        std::vector<Math::Vector2> vertices;   // Polygon
        bool isTrigger = false;
        Physics::PhysicsMaterial material = Physics::PhysicsMaterial::Default();
        float density = 1.0f;
        float surfaceSpeed = 0.0f;
        int layer = 0;
    };

    /// A joint of a Physics2DWorld (Box2D's joint id); 0 is none
    using JointHandle2D = std::uint64_t;

    /// Everything the world needs to make a joint (Joint2D builds it). `self` is the joint component's body; `other` is the
    /// connected body, or invalid for the world. The joint is made from the bodies' poses at that moment: that pose is its
    /// zero (a hinge's angle 0, a slider's translation 0, a distance joint's length).
    struct JointDesc2D
    {
        JointType2D type = JointType2D::Fixed;
        PhysicsBodyHandle self;
        PhysicsBodyHandle other;
        Math::Vector2 anchor;          // on self, local
        Math::Vector2 connectedAnchor; // on other, local; the world point without one (and Target's target)
        Math::Vector2 axis{1.0f, 0.0f}; // Slider and Wheel, in self's local space
        bool collideConnected = false;
        bool useLimits = false;
        float limitMin = 0.0f; // radians for a hinge, metres otherwise
        float limitMax = 0.0f;
        bool useSpring = false;
        float springFrequency = 0.0f; // hertz; 0 is rigid for Fixed, no spring force otherwise
        float springDamping = 0.0f;   // damping ratio
        bool useMotor = false;
        float motorSpeed = 0.0f;    // radians per second for Hinge and Wheel, metres per second for Slider and Distance
        float maxMotorForce = 0.0f; // newtons, or newton-metres for Hinge and Wheel
        float maxForce = 0.0f;      // Target: the most force its spring may apply
        float breakForce = 0.0f;    // 0: unbreakable
        float breakTorque = 0.0f;
        Joint2D *owner = nullptr;
    };

    /// What a joint reads now
    struct JointReading2D
    {
        Math::Vector2 reactionForce; // the force the joint applied in the last step
        float reactionTorque = 0.0f;
        float angle = 0.0f;       // Hinge: radians from the zero pose
        float translation = 0.0f; // Slider and Wheel: metres along the axis from the zero pose; Distance: the current length
    };

    /// A soft body (SoftBody2D builds it): a ring of small circle bodies joined to their neighbours and to a centre body by
    /// distance springs. The centre is a body of this world owned by `owner` (no Rigidbody2D, no collider, it collides with
    /// nothing); its handle names the soft body. Queries and collision and trigger messages see the nodes as shapes of the
    /// centre body with no collider: one hit, overlap or pair per soft body. docs/physics2d.html#soft-bodies
    struct SoftBodyDesc2D
    {
        GameObject *owner = nullptr;
        std::vector<Math::Vector2> ring; // world positions of the outline nodes, counter-clockwise
        Math::Vector2 centre;            // world position of the centre body
        std::vector<std::uint8_t> pinned; // per node: 1 holds it where it is (a static body)
        float nodeRadius = 0.05f;
        float density = 1.0f;
        Physics::PhysicsMaterial material = Physics::PhysicsMaterial::Default();
        int layer = 0;
        float edgeFrequency = 10.0f; // hertz, the outline's springs (neighbours and next-but-one)
        float edgeDamping = 0.3f;
        float shapeFrequency = 4.0f; // hertz, the spokes to the centre that keep the shape
        float shapeDamping = 0.3f;
        float gravityScale = 1.0f;
        float linearDamping = 0.0f;
        bool enabled = true;
    };

    class Physics2DWorld
    {
    public:
        /// A new world, or null in a build without Box2D (which warns once)
        [[nodiscard]] static std::shared_ptr<Physics2DWorld> Create();
        /// Re-reads Layers' collision matrix into every shape of every live world. Layers calls it when the matrix changes.
        static void RefreshAllCollisionMatrices();
        /// The gravity new worlds start with, and every live world's from now on. Process-wide: nothing resets it. Scripts use a
        /// scene's own gravity instead (SetWorldGravity), which ends with the scene.
        static void SetGravity(const Math::Vector2 &gravity);
        [[nodiscard]] static Math::Vector2 GetGravity();

        virtual ~Physics2DWorld() = default;

        // ===== The fixed step, in Application::PhysicsUpdate's order =====
        /// Applies transforms the engine changed since the last step
        virtual void ApplyPendingChanges() = 0;
        /// Simulates, writes moved bodies back to their transforms, then delivers events. No engine or game code runs while
        /// Box2D is stepping; events are copied before the first handler runs.
        virtual void Step(float deltaTime) = 0;

        /// This world's gravity only; a non-finite value is refused with a warning. Wakes its dynamic bodies.
        virtual void SetWorldGravity(const Math::Vector2 &gravity) = 0;
        [[nodiscard]] virtual Math::Vector2 GetWorldGravity() const = 0;

        // ===== Bodies =====
        virtual PhysicsBodyHandle CreateBody(const BodyDesc2D &desc) = 0;
        /// Pairs through the body end with an Exit in the next dispatch, on both sides
        virtual void DestroyBody(PhysicsBodyHandle body) = 0;
        virtual void SetBodyEnabled(PhysicsBodyHandle body, bool enabled) = 0;
        virtual void MarkTransformDirty(PhysicsBodyHandle body) = 0;
        /// True while this body's own simulated pose is being written to its transform. A child's body moved by that write is not
        /// exempt: it has to follow.
        [[nodiscard]] virtual bool IsSyncingTransforms(PhysicsBodyHandle body) const = 0;

        virtual void SetBodyType(PhysicsBodyHandle body, BodyType2D type) = 0;
        virtual void SetLinearVelocity(PhysicsBodyHandle body, const Math::Vector2 &velocity) = 0;
        [[nodiscard]] virtual Math::Vector2 GetLinearVelocity(PhysicsBodyHandle body) const = 0;
        virtual void SetAngularVelocity(PhysicsBodyHandle body, float radiansPerSecond) = 0;
        [[nodiscard]] virtual float GetAngularVelocity(PhysicsBodyHandle body) const = 0;
        virtual void SetDamping(PhysicsBodyHandle body, float linear, float angular) = 0;
        virtual void SetGravityScale(PhysicsBodyHandle body, float scale) = 0;
        virtual void SetFixedRotation(PhysicsBodyHandle body, bool fixed) = 0;
        virtual void SetBullet(PhysicsBodyHandle body, bool bullet) = 0;
        virtual void AddForce(PhysicsBodyHandle body, const Math::Vector2 &force) = 0;
        virtual void AddImpulse(PhysicsBodyHandle body, const Math::Vector2 &impulse) = 0;
        virtual void AddTorque(PhysicsBodyHandle body, float torque) = 0;
        virtual void AddAngularImpulse(PhysicsBodyHandle body, float impulse) = 0;
        /// autoMass: the mass comes from the solid shapes' density. Otherwise `mass` is authoritative and the inertia is rescaled.
        virtual void SetMass(PhysicsBodyHandle body, bool autoMass, float mass) = 0;
        [[nodiscard]] virtual float GetMass(PhysicsBodyHandle body) const = 0;

        // ===== Shapes, one per collider =====
        /// Adds or updates the collider's shape; false, with a warning, for geometry Box2D cannot use. Changing the trigger flag
        /// re-creates the shape (Box2D cannot change it), so its pairs end with an Exit and start again if still overlapping.
        virtual bool SetCollider(PhysicsBodyHandle body, Collider2D *collider, const ShapeDesc2D &desc) = 0;
        virtual void RemoveCollider(Collider2D *collider) = 0;

        // ===== Queries, following Physics::QueryRules =====
        virtual bool Raycast(const Math::Vector2 &origin, const Math::Vector2 &direction, RaycastHit2D &hit, float maxDistance,
                             std::uint32_t layerMask, QueryTriggers triggers) = 0;
        virtual int RaycastAll(const Math::Vector2 &origin, const Math::Vector2 &direction, std::vector<RaycastHit2D> &hits,
                               float maxDistance, std::uint32_t layerMask, QueryTriggers triggers) = 0;
        virtual bool CircleCast(const Math::Vector2 &origin, float radius, const Math::Vector2 &direction, RaycastHit2D &hit,
                                float maxDistance, std::uint32_t layerMask, QueryTriggers triggers) = 0;
        virtual bool BoxCast(const Math::Vector2 &origin, const Math::Vector2 &halfExtents, float angleRadians,
                             const Math::Vector2 &direction, RaycastHit2D &hit, float maxDistance, std::uint32_t layerMask,
                             QueryTriggers triggers) = 0;
        virtual int OverlapCircle(const Math::Vector2 &center, float radius, std::vector<OverlapHit2D> &hits,
                                  std::uint32_t layerMask, QueryTriggers triggers) = 0;
        virtual int OverlapBox(const Math::Vector2 &center, const Math::Vector2 &halfExtents, float angleRadians,
                               std::vector<OverlapHit2D> &hits, std::uint32_t layerMask, QueryTriggers triggers) = 0;
        /// A 3D ray against the 2D shapes, for picking (PointerDispatcher::PickWorld). Each shape lies in the plane z = its
        /// collider's object's world z; the hit is the shape containing the point where the ray crosses that plane, nearest
        /// along the ray (ties as in QueryRules). `distance` is along the 3D ray, `point` is that crossing's x and y, and
        /// `normal` is zero. A ray parallel to the plane (no z direction) hits nothing, nor does degenerate input.
        virtual bool PickRay(const Math::Vector3 &origin, const Math::Vector3 &direction, RaycastHit2D &hit, float maxDistance,
                             std::uint32_t layerMask, QueryTriggers triggers) = 0;

        // ===== Joints (docs/physics2d.html#joints) =====
        /// Makes a joint between two bodies of this world; 0 when a body is missing or Box2D refuses it
        virtual JointHandle2D CreateJoint(const JointDesc2D &desc) = 0;
        /// Ends the joint and wakes its bodies; nothing for one that is gone
        virtual void DestroyJoint(JointHandle2D joint) = 0;
        /// The settings that can change while the joint lives: collideConnected, limits, spring, motor, Target's target and force,
        /// and the break thresholds
        virtual void ConfigureJoint(JointHandle2D joint, const JointDesc2D &desc) = 0;
        /// Whether the joint is still desc.owner's, between desc.self and desc.other (a body destroyed with its joints, a break,
        /// or a rollback restore makes it false)
        [[nodiscard]] virtual bool JointHolds(JointHandle2D joint, const JointDesc2D &desc) const = 0;
        /// After a rollback restore or a late join, the joints of the restored instant wait for their owners: the first unclaimed
        /// joint of desc's type and bodies is given to desc.owner (it keeps its saved zero pose and impulses). 0 for none.
        /// Joints nobody claimed are ended by the next Step.
        virtual JointHandle2D ClaimJoint(const JointDesc2D &desc) = 0;
        [[nodiscard]] virtual JointReading2D ReadJoint(JointHandle2D joint) const = 0;

        // ===== Soft bodies (docs/physics2d.html#soft-bodies) =====
        /// Makes the soft body; its centre's handle, or invalid for bad input. DestroyBody(centre) ends all of it, and
        /// SetBodyEnabled(centre) takes all of it out of the simulation and back (where it is, not at the owner's pose).
        virtual PhysicsBodyHandle CreateSoftBody(const SoftBodyDesc2D &desc) = 0;
        /// Whether `centre` is still a soft body of `owner` (a rollback restore to before it was made makes it false)
        [[nodiscard]] virtual bool SoftBodyHolds(PhysicsBodyHandle centre, const GameObject *owner) const = 0;
        /// The nodes' world positions (ring order) and the centre's; false for no such soft body
        virtual bool ReadSoftBody(PhysicsBodyHandle centre, std::vector<Math::Vector2> &ring, Math::Vector2 &centrePosition) const = 0;
        virtual void SetSoftNodePinned(PhysicsBodyHandle centre, std::size_t node, bool pinned) = 0;
        /// An impulse shared over the nodes and the centre by their mass, so the whole body takes the velocity change
        virtual void AddSoftBodyImpulse(PhysicsBodyHandle centre, const Math::Vector2 &impulse) = 0;

        /// Hash of the whole simulation (every body, parked ones included, the contacts and the id pools), for tests
        [[nodiscard]] virtual std::uint64_t HashState() const = 0;
        /// The hash two peers of a network session compare: only the bodies IN the simulation (enabled), their pose,
        /// velocities and sleep state. A body parked by a rollback (disabled) is not in it, so a peer that keeps a despawned
        /// body for a while hashes like one that already destroyed it.
        [[nodiscard]] virtual std::uint64_t HashSimulatedState() const = 0;

        // ===== Rollback (netcode C5): docs/physics2d.html#rollback =====
        /// Replaces `out` with the whole world's state: Box2D's own snapshot image (contact cache, sleep timers, id pools,
        /// everything the solver carries) and what this wrapper keeps beside it (body flags, which collider owns which
        /// shape, the touching pairs events are made from). Between steps only. The bytes belong to this build.
        [[nodiscard]] virtual bool SaveState(std::vector<std::byte> &out) const = 0;
        /// Puts a SaveState back into this world, in place. Bodies that did not exist then are removed (their Rigidbody2D
        /// and Collider2D lose the body: OnBodyLost), bodies destroyed since come back only to be removed again (a
        /// destroyed body is not restored). The bodies' transforms are written from the restored poses, as after a step.
        /// False for bytes that are not a state of this world's bodies; the world must then not be used.
        [[nodiscard]] virtual bool RestoreState(std::span<const std::byte> in) = 0;

        /// A body of this world (its handle here) and the handle the peer that saved a state gave the same body
        struct BodyRename
        {
            PhysicsBodyHandle here;
            PhysicsBodyHandle saved;
        };
        struct JoinRestore2D
        {
            enum class Status : std::uint8_t
            {
                /// The state was taken: Box2D's world is the saved one (less `removed` bodies)
                Restored,
                /// The image is not one this build reads (another Box2D version, precision or layout); nothing changed
                Refused,
                /// The state was not consistent with this world after the restore began; the world must not be used
                Broken
            };
            Status status = Status::Refused;
            /// Bodies of this world that are not in the state, or whose handle the state gives another body: they lost
            /// their body (OnBodyLost)
            std::size_t lost = 0;
            /// Bodies of the state that no component here owns: removed again after the restore
            std::size_t removed = 0;
        };
        /// For a late joiner or spectator (RollbackWorld::RestoreForJoin): RestoreState of a state ANOTHER peer saved, whose
        /// bodies carry that peer's handles. Each `renames` entry names a body here by the handle the state gives it
        /// (the bodies of networked objects, matched by net id and hierarchy position); a body named in no entry keeps its
        /// handle (a scene object loaded the same way on both peers). The image is checked against this build's first
        /// (Refused leaves the world as it was); otherwise the result is RestoreState's, with the counts of what did not match.
        [[nodiscard]] virtual JoinRestore2D RestoreStateForJoin(std::span<const std::byte> in,
                                                                std::span<const BodyRename> renames) = 0;
    };
}
