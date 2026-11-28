#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <numbers>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

#include "LuaComponentBindingsInternal.hpp"
#include "engine/GameObjectScene.hpp"
#include "engine/common/Color.hpp"
#include "engine/physics/SoftBody.hpp"
#include "engine/rendering/Material.hpp"
#include "engine/rendering/ParticleSystem.hpp"
#include "engine/rendering/Shader.hpp"
#include "engine/rendering/Texture.hpp"
#include "engine/scripting/LuaRuntime.hpp"

namespace N2Engine::Scripting::Bindings
{
    namespace
    {
        /// The most particles ParticleSystem:GetParticles copies into Lua in one call (issue #445): enough to test
        /// particles against game objects, not a way to copy a whole large system into tables every frame
        constexpr int kLuaParticleReadLimit = 1024;
    }

    void BindEffectComponents(LuaRuntime &runtime)
    {
        auto &lua = runtime.GetState();

        // ===== ParticleSystem =====
        // Emits and draws particles (see docs/particles.html). Particles exist only while the scene plays. Settings
        // apply at once, except Backend, MaxParticles and Seed, which are read when the system starts (it attaches).
        using ParticleSystemRef = ComponentRef<Rendering::ParticleSystem>;
        BindComponentType<Rendering::ParticleSystem>(
            lua, "ParticleSystem",
            // Control: Play starts emitting (the rate, and the burst once); Stop stops emitting but lets the
            // particles finish; Clear removes them all; EmitBurst(n) starts n particles now, playing or not
            "Play", [](const ParticleSystemRef &c) { c.Pin()->Play(); },
            // A user shader (a .n2shader path) for the particle quads, nil for the built-in one; its parameters are set on the
            // MaterialInstance of GetMaterialInstance (nil without a shader). Runtime only: not saved in the scene
            "SetShader", [](const ParticleSystemRef &c, const sol::optional<std::string> path)
            { c.Pin()->SetShader(path ? LoadShaderOrThrow(*path, "ParticleSystem:SetShader") : nullptr); },
            "GetShader", [](const ParticleSystemRef &c) -> sol::optional<std::string>
            {
                const auto &shader = c.Pin()->GetShader();
                return shader ? sol::optional<std::string>(ShaderPathForLua(*shader)) : sol::nullopt;
            },
            "GetMaterialInstance", [](const ParticleSystemRef &c, const sol::this_state state)
            { return PrivateMaterialInstance(state, c.Pin()->GetShaderMaterial()); },
            "Stop", [](const ParticleSystemRef &c) { c.Pin()->Stop(); },
            "Clear", [](const ParticleSystemRef &c) { c.Pin()->Clear(); },
            // EmitBurst uses the object's pose at the call: a burst right after the object moved starts at the new position
            "EmitBurst", [](const ParticleSystemRef &c, const int count) { c.Pin()->EmitBurst(count); },
            // Kills (issue #445): remove the living particles inside a region; each returns how many it removed
            "KillInCircle", [](const ParticleSystemRef &c, const sol::object &center, const float radius)
            {
                // A Vector2, or a Vector3 whose z is ignored: the circle is in the XY plane, at any depth
                Math::Vector2 point;
                if (center.is<Math::Vector2>())
                {
                    point = center.as<Math::Vector2>();
                }
                else if (center.is<Math::Vector3>())
                {
                    const Math::Vector3 v = center.as<Math::Vector3>();
                    point = Math::Vector2(v.x, v.y);
                }
                else
                {
                    throw std::runtime_error("ParticleSystem:KillInCircle: the centre must be a Vector2 or a Vector3");
                }
                return static_cast<int>(c.Pin()->KillInCircle(point, radius));
            },
            "KillInSphere", [](const ParticleSystemRef &c, const Math::Vector3 &center, const float radius)
            { return static_cast<int>(c.Pin()->KillInSphere(center, radius)); },
            "KillInBox", [](const ParticleSystemRef &c, const Math::Vector3 &cornerA, const Math::Vector3 &cornerB)
            { return static_cast<int>(c.Pin()->KillInBox(cornerA, cornerB)); },
            // A copy of at most `most` living particles (default and cap kLuaParticleReadLimit), each a table
            // { position = Vector3, velocity = Vector3, age = fraction of its life, rotation = degrees }
            "GetParticles", [](const ParticleSystemRef &c, const sol::optional<int> most, const sol::this_state state)
            {
                const auto ps = c.Pin();
                const int limit = std::clamp(most.value_or(kLuaParticleReadLimit), 0, kLuaParticleReadLimit);
                std::vector<Math::Vector4> positions;
                std::vector<Math::Vector4> motion;
                ps->GetParticles(positions);
                ps->GetParticleMotion(motion);
                const std::size_t count = std::min(positions.size(), static_cast<std::size_t>(limit));
                const bool hasMotion = motion.size() == positions.size();
                sol::state_view view(state);
                sol::table list = view.create_table(static_cast<int>(count), 0);
                for (std::size_t i = 0; i < count; ++i)
                {
                    const Math::Vector4 &p = positions[i];
                    sol::table entry = view.create_table(0, 4);
                    entry["position"] = Math::Vector3(p.x, p.y, p.z);
                    entry["age"] = p.w;
                    entry["velocity"] = hasMotion ? Math::Vector3(motion[i].x, motion[i].y, motion[i].z) : Math::Vector3();
                    entry["rotation"] = hasMotion ? motion[i].w * (180.0f / std::numbers::pi_v<float>) : 0.0f;
                    list[i + 1] = entry;
                }
                return list;
            },
            "IsPlaying", [](const ParticleSystemRef &c) { return c.Pin()->IsPlaying(); },
            // Living particles
            "GetAliveCount", [](const ParticleSystemRef &c) { return static_cast<int>(c.Pin()->GetAliveCount()); },
            // The backend that simulates this system: "CPU", "PhysX" or "WebGPU"; nil until the system has started
            "GetActiveBackend", [](const ParticleSystemRef &c) -> sol::optional<std::string>
            {
                const std::string_view name = c.Pin()->GetActiveBackendName();
                if (name.empty())
                {
                    return sol::nullopt;
                }
                return std::string(name);
            },
            // "Auto", "PhysX", "CPU" or "WebGPU"; an unknown name raises an error and changes nothing
            "SetBackend", [](const ParticleSystemRef &c, const std::string &name)
            {
                c.Pin()->backend = ParseEnumName<Particles::ParticleBackend>(name, "ParticleSystem:SetBackend");
            },
            "GetBackend", [](const ParticleSystemRef &c) { return EnumName(c.Pin()->backend); },
            // The PhysX backend's material preset: "Water", "Sand" or "Smoke" (read when the system starts)
            "SetPbdMaterial", [](const ParticleSystemRef &c, const std::string &name)
            {
                c.Pin()->pbdMaterial = ParseEnumName<Physics::ParticleMaterial>(name, "ParticleSystem:SetPbdMaterial");
            },
            "GetPbdMaterial", [](const ParticleSystemRef &c) { return EnumName(c.Pin()->pbdMaterial); },
            "SetPlayOnAwake", [](const ParticleSystemRef &c, const bool value) { c.Pin()->playOnAwake = value; },
            "GetPlayOnAwake", [](const ParticleSystemRef &c) { return c.Pin()->playOnAwake; },
            "SetMaxParticles", [](const ParticleSystemRef &c, const int value) { c.Pin()->maxParticles = value; },
            "GetMaxParticles", [](const ParticleSystemRef &c) { return c.Pin()->maxParticles; },
            "SetSeed", [](const ParticleSystemRef &c, const int value) { c.Pin()->seed = value; },
            "GetSeed", [](const ParticleSystemRef &c) { return c.Pin()->seed; },
            // Emission: particles per second, the burst every Play starts, and the shape ("Cone", "Sphere", "Circle",
            // "Edge" or "Box")
            "SetEmissionRate", [](const ParticleSystemRef &c, const float value) { c.Pin()->emissionRate = value; },
            "GetEmissionRate", [](const ParticleSystemRef &c) { return c.Pin()->emissionRate; },
            "SetBurstCount", [](const ParticleSystemRef &c, const int value) { c.Pin()->burstCount = value; },
            "GetBurstCount", [](const ParticleSystemRef &c) { return c.Pin()->burstCount; },
            "SetShape", [](const ParticleSystemRef &c, const std::string &name)
            {
                c.Pin()->shape = ParseEnumName<Particles::EmitterShape>(name, "ParticleSystem:SetShape");
            },
            "GetShape", [](const ParticleSystemRef &c) { return EnumName(c.Pin()->shape); },
            "SetShapeRadius", [](const ParticleSystemRef &c, const float value) { c.Pin()->shapeRadius = value; },
            "GetShapeRadius", [](const ParticleSystemRef &c) { return c.Pin()->shapeRadius; },
            "SetConeAngle", [](const ParticleSystemRef &c, const float value) { c.Pin()->coneAngle = value; },
            "GetConeAngle", [](const ParticleSystemRef &c) { return c.Pin()->coneAngle; },
            // Start on the shape's outline instead of inside it
            "SetEmitFromEdge", [](const ParticleSystemRef &c, const bool value) { c.Pin()->emitFromEdge = value; },
            "GetEmitFromEdge", [](const ParticleSystemRef &c) { return c.Pin()->emitFromEdge; },
            // The Box shape's full size along the object's local axes
            "SetBoxSize", [](const ParticleSystemRef &c, const Math::Vector3 &size) { c.Pin()->boxSize = size; },
            "GetBoxSize", [](const ParticleSystemRef &c) { return c.Pin()->boxSize; },
            // Each particle's start rotation (degrees) and angular velocity (degrees per second), picked from a range
            "SetStartRotation", [](const ParticleSystemRef &c, const float lo, const float hi)
            {
                const auto ps = c.Pin();
                ps->startRotationMin = lo;
                ps->startRotationMax = hi;
            },
            "GetStartRotation", [](const ParticleSystemRef &c)
            {
                const auto ps = c.Pin();
                return std::make_tuple(ps->startRotationMin, ps->startRotationMax);
            },
            "SetAngularVelocity", [](const ParticleSystemRef &c, const float lo, const float hi)
            {
                const auto ps = c.Pin();
                ps->angularVelocityMin = lo;
                ps->angularVelocityMax = hi;
            },
            "GetAngularVelocity", [](const ParticleSystemRef &c)
            {
                const auto ps = c.Pin();
                return std::make_tuple(ps->angularVelocityMin, ps->angularVelocityMax);
            },
            // Start values: lifetime in seconds and speed in world units per second, each a min and a max
            "SetLifetime", [](const ParticleSystemRef &c, const float lo, const float hi)
            {
                const auto ps = c.Pin();
                ps->lifetimeMin = lo;
                ps->lifetimeMax = hi;
            },
            "GetLifetime", [](const ParticleSystemRef &c)
            {
                const auto ps = c.Pin();
                return std::make_tuple(ps->lifetimeMin, ps->lifetimeMax);
            },
            "SetSpeed", [](const ParticleSystemRef &c, const float lo, const float hi)
            {
                const auto ps = c.Pin();
                ps->speedMin = lo;
                ps->speedMax = hi;
            },
            "GetSpeed", [](const ParticleSystemRef &c)
            {
                const auto ps = c.Pin();
                return std::make_tuple(ps->speedMin, ps->speedMax);
            },
            // Over a particle's life: the quad's edge in world units, and its colour, from start to end
            "SetSize", [](const ParticleSystemRef &c, const float start, const float end)
            {
                const auto ps = c.Pin();
                ps->startSize = start;
                ps->endSize = end;
            },
            "GetSize", [](const ParticleSystemRef &c)
            {
                const auto ps = c.Pin();
                return std::make_tuple(ps->startSize, ps->endSize);
            },
            "SetStartColor", [](const ParticleSystemRef &c, const Common::Color &color) { c.Pin()->startColor = color; },
            "GetStartColor", [](const ParticleSystemRef &c) { return Common::Color(c.Pin()->startColor); },
            "SetEndColor", [](const ParticleSystemRef &c, const Common::Color &color) { c.Pin()->endColor = color; },
            "GetEndColor", [](const ParticleSystemRef &c) { return Common::Color(c.Pin()->endColor); },
            // Motion: a multiple of the world gravity, and the share of the velocity lost per second
            "SetGravityScale", [](const ParticleSystemRef &c, const float value) { c.Pin()->gravityScale = value; },
            "GetGravityScale", [](const ParticleSystemRef &c) { return c.Pin()->gravityScale; },
            "SetDrag", [](const ParticleSystemRef &c, const float value) { c.Pin()->drag = value; },
            "GetDrag", [](const ParticleSystemRef &c) { return c.Pin()->drag; },
            // The ground plane y = height particles bounce off, keeping `bounce` (0 to 1) of their speed
            "SetGround", [](const ParticleSystemRef &c, const bool enabled, const float height, const float bounce)
            {
                const auto ps = c.Pin();
                ps->collideWithGround = enabled;
                ps->groundHeight = height;
                ps->bounce = bounce;
            },
            "GetGround", [](const ParticleSystemRef &c)
            {
                const auto ps = c.Pin();
                return std::make_tuple(ps->collideWithGround, ps->groundHeight, ps->bounce);
            },
            // Per-particle collision with the scene's colliders (issue #445): which kinds, and what a hit does
            "SetColliderCollision", [](const ParticleSystemRef &c, const bool with2D, const bool with3D)
            {
                const auto ps = c.Pin();
                ps->collideWith2D = with2D;
                ps->collideWith3D = with3D;
            },
            "GetColliderCollision", [](const ParticleSystemRef &c)
            {
                const auto ps = c.Pin();
                return std::make_tuple(ps->collideWith2D, ps->collideWith3D);
            },
            "SetCollisionResponse", [](const ParticleSystemRef &c, const float radius, const float bounce,
                                       const float dampen, const float lifetimeLoss)
            {
                if (!(std::isfinite(radius) && radius >= 0.0f) || !(bounce >= 0.0f && bounce <= 1.0f) ||
                    !(dampen >= 0.0f && dampen <= 1.0f) || !(lifetimeLoss >= 0.0f && lifetimeLoss <= 1.0f))
                {
                    throw std::runtime_error("ParticleSystem:SetCollisionResponse: the radius must be 0 or more, and "
                                             "bounce, dampen and lifetimeLoss 0 to 1");
                }
                const auto ps = c.Pin();
                ps->collisionRadius = radius;
                ps->bounce = bounce;
                ps->collisionDampen = dampen;
                ps->collisionLifetimeLoss = lifetimeLoss;
            },
            "GetCollisionResponse", [](const ParticleSystemRef &c)
            {
                const auto ps = c.Pin();
                return std::make_tuple(ps->collisionRadius, ps->bounce, ps->collisionDampen, ps->collisionLifetimeLoss);
            },
            // A layer mask, as the physics queries take
            "SetCollisionLayers", [](const ParticleSystemRef &c, const std::int64_t mask)
            { c.Pin()->collisionLayers = static_cast<int>(static_cast<std::uint32_t>(mask)); },
            "GetCollisionLayers", [](const ParticleSystemRef &c)
            { return static_cast<std::int64_t>(static_cast<std::uint32_t>(c.Pin()->collisionLayers)); },
            "GetCollisionCount", [](const ParticleSystemRef &c)
            { return static_cast<int>(c.Pin()->GetCollisionCount()); },
            // The last fixed step's collisions (at most 64): { position = Vector3, normal = Vector3, gameObject = go }
            "GetCollisions", [](const ParticleSystemRef &c, sol::this_state state)
            {
                const auto ps = c.Pin();
                sol::state_view view(state);
                sol::table result = view.create_table();
                int index = 0;
                for (const Rendering::ParticleSystem::Collision &collision : ps->GetCollisions())
                {
                    sol::table entry = view.create_table();
                    entry["position"] = collision.position;
                    entry["normal"] = collision.normal;
                    if (const std::shared_ptr<GameObject> object = collision.gameObject.lock();
                        object && !object->IsDestroyed())
                    {
                        entry["gameObject"] = GameObjectRef(object);
                    }
                    result[++index] = entry;
                }
                return result;
            },
            // "Alpha" or "Additive"
            "SetBlendMode", [](const ParticleSystemRef &c, const std::string &name)
            {
                c.Pin()->blendMode = ParseEnumName<Rendering::ParticleBlend>(name, "ParticleSystem:SetBlendMode");
            },
            "GetBlendMode", [](const ParticleSystemRef &c) { return EnumName(c.Pin()->blendMode); },
            // "Billboard", "Stretched", "HorizontalBillboard" or "VerticalBillboard"
            "SetRenderMode", [](const ParticleSystemRef &c, const std::string &name)
            {
                c.Pin()->renderMode = ParseEnumName<Particles::ParticleRenderMode>(name, "ParticleSystem:SetRenderMode");
            },
            "GetRenderMode", [](const ParticleSystemRef &c) { return EnumName(c.Pin()->renderMode); },
            // Stretched: the quad's length is size * lengthScale + speed * speedScale
            "SetStretch", [](const ParticleSystemRef &c, const float lengthScale, const float speedScale)
            {
                const auto ps = c.Pin();
                ps->lengthScale = lengthScale;
                ps->speedScale = speedScale;
            },
            "GetStretch", [](const ParticleSystemRef &c)
            {
                const auto ps = c.Pin();
                return std::make_tuple(ps->lengthScale, ps->speedScale);
            },
            // An image file, e.g. "res://particles/spark.png"; nil draws plain colours. A path that doesn't load
            // raises an error and keeps the current texture.
            "SetTexture", [](const ParticleSystemRef &c, sol::optional<std::string> path)
            {
                const auto ps = c.Pin();
                if (!path)
                {
                    ps->texture = nullptr;
                    return;
                }
                ps->texture = LoadTextureOrThrow(*path, "ParticleSystem:SetTexture");
            },
            "GetTexture", [](const ParticleSystemRef &c) -> sol::optional<std::string>
            {
                const auto ps = c.Pin();
                if (!ps->texture)
                {
                    return sol::nullopt;
                }
                return TexturePathForLua(*ps->texture);
            }
        );

        // ===== SoftBody =====
        // Makes the MeshRenderer on the same object squash and wobble (see docs/soft-bodies.html). The body exists
        // only while the scene plays. Settings apply at once, except Backend and Resolution, which are read when the
        // body starts (it attaches); Reset restarts it.
        using SoftBodyRef = ComponentRef<Physics::SoftBody>;
        BindComponentType<Physics::SoftBody>(
            lua, "SoftBody",
            // Adds a velocity (world units per second) to the whole body
            "AddVelocity", [](const SoftBodyRef &c, const Math::Vector3 &velocity) { c.Pin()->AddVelocity(velocity); },
            // Back to the rest shape at the object's current pose, at rest
            "Reset", [](const SoftBodyRef &c) { c.Pin()->Reset(); },
            // The backend that simulates this body: "CPU" or "PhysX"; "" when it is inert or hasn't started
            "GetActiveBackendName", [](const SoftBodyRef &c) { return std::string(c.Pin()->GetActiveBackendName()); },
            // "Auto", "PhysX" or "CPU"; an unknown name raises an error and changes nothing
            "SetBackend", [](const SoftBodyRef &c, const std::string &name)
            {
                c.Pin()->backend = ParseEnumName<SoftBodies::SoftBodyBackend>(name, "SoftBody:SetBackend");
            },
            "GetBackend", [](const SoftBodyRef &c) { return EnumName(c.Pin()->backend); },
            "SetResolution", [](const SoftBodyRef &c, const int value) { c.Pin()->resolution = value; },
            "GetResolution", [](const SoftBodyRef &c) { return c.Pin()->resolution; },
            "SetDensity", [](const SoftBodyRef &c, const float value) { c.Pin()->density = value; },
            "GetDensity", [](const SoftBodyRef &c) { return c.Pin()->density; },
            "SetStiffness", [](const SoftBodyRef &c, const float value) { c.Pin()->stiffness = value; },
            "GetStiffness", [](const SoftBodyRef &c) { return c.Pin()->stiffness; },
            "SetPoisson", [](const SoftBodyRef &c, const float value) { c.Pin()->poisson = value; },
            "GetPoisson", [](const SoftBodyRef &c) { return c.Pin()->poisson; },
            "SetDamping", [](const SoftBodyRef &c, const float value) { c.Pin()->damping = value; },
            "GetDamping", [](const SoftBodyRef &c) { return c.Pin()->damping; },
            "SetFriction", [](const SoftBodyRef &c, const float value) { c.Pin()->friction = value; },
            "GetFriction", [](const SoftBodyRef &c) { return c.Pin()->friction; },
            "SetSolverIterations", [](const SoftBodyRef &c, const int value) { c.Pin()->solverIterations = value; },
            "GetSolverIterations", [](const SoftBodyRef &c) { return c.Pin()->solverIterations; },
            "SetGround", [](const SoftBodyRef &c, const bool enabled, const float height)
            {
                const auto body = c.Pin();
                body->collideWithGround = enabled;
                body->groundHeight = height;
            },
            "GetGround", [](const SoftBodyRef &c)
            {
                const auto body = c.Pin();
                return std::make_tuple(body->collideWithGround, body->groundHeight);
            },
            // The PhysX backend's settings ("CoRotational" or "NeoHookean", and self collision); the CPU backend
            // ignores them
            "SetMaterialModel", [](const SoftBodyRef &c, const std::string &name)
            {
                c.Pin()->materialModel = ParseEnumName<Physics::SoftMaterialModel>(name, "SoftBody:SetMaterialModel");
            },
            "GetMaterialModel", [](const SoftBodyRef &c) { return EnumName(c.Pin()->materialModel); },
            "SetSelfCollision", [](const SoftBodyRef &c, const bool value) { c.Pin()->selfCollision = value; },
            "GetSelfCollision", [](const SoftBodyRef &c) { return c.Pin()->selfCollision; }
        );
    }
}
