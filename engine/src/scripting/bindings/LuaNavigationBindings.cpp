// The Lua side of navigation (docs/navigation.html): the NavMesh table, NavMeshSurface and NavAgent. Without the module
// nothing is ever on a mesh, and the components keep their data.

#include "engine/scripting/bindings/LuaBindings.hpp"

#include <cmath>
#include <cstdint>
#include <format>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <tuple>
#include <vector>

#include <math/Random.hpp>
#include <math/Vector3.hpp>

#include "engine/GameObjectScene.hpp"
#include "engine/io/Resources.hpp"
#include "engine/navigation/NavAgent.hpp"
#include "engine/navigation/NavMesh.hpp"
#include "engine/navigation/NavMeshSurface.hpp"
#include "engine/sceneManagement/SceneManager.hpp"
#include "engine/scripting/LuaRuntime.hpp"

namespace N2Engine::Scripting::Bindings
{
    namespace
    {
        using Math::Vector3;
        using AI::NavAgent;
        using AI::NavMesh;
        using AI::NavMeshSurface;
        using AgentRef = ComponentRef<NavAgent>;
        using SurfaceRef = ComponentRef<NavMeshSurface>;

        std::shared_ptr<const NavMesh> MeshNear(const Vector3 &point, const float reach)
        {
            const Scene *const scene = SceneManager::GetCurScene();
            return scene != nullptr ? AI::MeshAt(*scene, point, reach) : nullptr;
        }

        /// A setter that takes a number from `lowest` to `highest`, and the getter
        template <typename Owner>
        auto Setter(float Owner::*const member, const char *const method, const float lowest, const float highest)
        {
            return [=](const ComponentRef<Owner> &c, const float value)
            {
                if (!(value >= lowest && value <= highest))
                {
                    throw std::runtime_error(std::format("{}: value must be between {} and {}", method, lowest, highest));
                }
                (*c.Pin()).*member = value;
            };
        }
        template <typename Owner>
        auto Getter(float Owner::*const member)
        {
            return [=](const ComponentRef<Owner> &c) { return (*c.Pin()).*member; };
        }

        const char *NameOf(const AI::NavPathStatus status)
        {
            switch (status)
            {
            case AI::NavPathStatus::Complete:
                return "Complete";
            case AI::NavPathStatus::Partial:
                return "Partial";
            default:
                return "None";
            }
        }
        const char *NameOf(const AI::NavMeshSource source)
        {
            return source == AI::NavMeshSource::Meshes ? "Meshes" : (source == AI::NavMeshSource::Colliders ? "Colliders" : "Both");
        }
    }

    void BindNavigation(LuaRuntime &runtime)
    {
        auto &lua = runtime.GetState();
        sol::table table = lua.create_named_table("NavMesh");
        // FindPath(from, to, reach?) -> corners, complete: nil when one of the two is not near a mesh
        table.set_function("FindPath", [](const Vector3 &from, const Vector3 &to, const sol::optional<float> reach,
                                          const sol::this_state state) -> std::tuple<sol::object, bool>
        {
            const float within = reach.value_or(NavMesh::kReach);
            const auto mesh = MeshNear(from, within);
            std::vector<Vector3> corners;
            const auto status = mesh ? mesh->FindPath(from, to, corners, within) : AI::NavPathStatus::None;
            if (status == AI::NavPathStatus::None)
            {
                return {sol::lua_nil, false};
            }
            return {sol::make_object(state, sol::as_table(std::move(corners))), status == AI::NavPathStatus::Complete};
        });
        table.set_function("NearestPoint", [](const Vector3 &point, const sol::optional<float> reach) -> sol::optional<Vector3>
        {
            const float within = reach.value_or(NavMesh::kReach);
            const auto mesh = MeshNear(point, within);
            const auto near = mesh ? mesh->NearestPoint(point, within) : std::nullopt;
            return near ? sol::optional<Vector3>(*near) : sol::nullopt;
        });
        table.set_function("Raycast", [](const Vector3 &from, const Vector3 &to) -> sol::optional<Vector3>
        {
            const auto mesh = MeshNear(from, NavMesh::kReach);
            const auto hit = mesh ? mesh->Raycast(from, to) : std::nullopt;
            return hit ? sol::optional<Vector3>(*hit) : sol::nullopt;
        });
        table.set_function("RandomPoint", []() -> sol::optional<Vector3>
        {
            if (const Scene *const scene = SceneManager::GetCurScene())
            {
                for (NavMeshSurface *const surface : NavMeshSurface::In(*scene))
                {
                    if (const auto mesh = surface->GetMesh())
                    {
                        const float u = Math::Random::RandomFloat();
                        const float v = Math::Random::RandomFloat();
                        const float w = Math::Random::RandomFloat();
                        return mesh->PointAt(u, v, w);
                    }
                }
            }
            return sol::nullopt;
        });

        BindComponentType<NavMeshSurface>(
            lua, "NavMeshSurface",
            // Bake() -> true, or false and why
            "Bake", [](const SurfaceRef &c) -> std::tuple<bool, sol::optional<std::string>>
            {
                const auto baked = c.Pin()->Bake();
                return baked ? std::tuple(true, sol::optional<std::string>()) : std::tuple(false, sol::optional<std::string>(baked.error()));
            },
            "HasMesh", [](const SurfaceRef &c) { return c.Pin()->GetMesh() != nullptr; },
            "SetNavMesh", [](const SurfaceRef &c, const sol::optional<std::string> path)
            {
                std::shared_ptr<NavMesh> mesh;
                if (path && !(mesh = IO::Resources::Instance().Load<NavMesh>(*path)))
                {
                    throw std::runtime_error(std::format("NavMeshSurface:SetNavMesh: can't load navigation mesh '{}'", *path));
                }
                c.Pin()->SetNavMesh(std::move(mesh));
            },
            "SetAgentRadius", Setter(&NavMeshSurface::agentRadius, "NavMeshSurface:SetAgentRadius", 0, 100),
            "GetAgentRadius", Getter(&NavMeshSurface::agentRadius),
            "SetAgentHeight", Setter(&NavMeshSurface::agentHeight, "NavMeshSurface:SetAgentHeight", 0.01f, 1000),
            "GetAgentHeight", Getter(&NavMeshSurface::agentHeight),
            "SetMaxSlope", Setter(&NavMeshSurface::maxSlope, "NavMeshSurface:SetMaxSlope", 0, 85),
            "GetMaxSlope", Getter(&NavMeshSurface::maxSlope),
            "SetMaxStep", Setter(&NavMeshSurface::maxStep, "NavMeshSurface:SetMaxStep", 0, 100),
            "GetMaxStep", Getter(&NavMeshSurface::maxStep),
            "SetCellSize", Setter(&NavMeshSurface::cellSize, "NavMeshSurface:SetCellSize", 0, 100),
            "GetCellSize", Getter(&NavMeshSurface::cellSize),
            "SetMinArea", Setter(&NavMeshSurface::minArea, "NavMeshSurface:SetMinArea", 0, 1.0e6f),
            "GetMinArea", Getter(&NavMeshSurface::minArea),
            "SetSource", [](const SurfaceRef &c, const std::string &name)
            {
                for (const auto source : {AI::NavMeshSource::Both, AI::NavMeshSource::Meshes, AI::NavMeshSource::Colliders})
                {
                    if (name == NameOf(source))
                    {
                        c.Pin()->source = source;
                        return;
                    }
                }
                throw std::runtime_error("NavMeshSurface:SetSource: \"Both\", \"Meshes\" or \"Colliders\", not \"" + name + "\"");
            },
            "GetSource", [](const SurfaceRef &c) { return NameOf(c.Pin()->source); },
            "SetLayerMask", [](const SurfaceRef &c, const std::int64_t mask)
            { c.Pin()->layerMask = static_cast<int>(static_cast<std::uint32_t>(mask)); },
            "GetLayerMask", [](const SurfaceRef &c) { return static_cast<std::int64_t>(c.Pin()->layerMask); },
            "SetArea", [](const SurfaceRef &c, const Vector3 &half) { c.Pin()->area = half; },
            "GetArea", [](const SurfaceRef &c) { return Vector3(c.Pin()->area); });

        BindComponentType<NavAgent>(
            lua, "NavAgent",
            "SetDestination", [](const AgentRef &c, const Vector3 &goal) { return c.Pin()->SetDestination(goal); },
            "Stop", Forward<AgentRef, &NavAgent::Stop>(),
            "IsMoving", Forward<AgentRef, &NavAgent::IsMoving>(),
            "GetDestination", Forward<AgentRef, &NavAgent::GetDestination>(),
            "GetPathStatus", [](const AgentRef &c) { return NameOf(c.Pin()->GetPathStatus()); },
            "GetRemainingDistance", Forward<AgentRef, &NavAgent::GetRemainingDistance>(),
            "GetCorners", [](const AgentRef &c) { return sol::as_table(c.Pin()->GetCorners()); },
            "GetVelocity", Forward<AgentRef, &NavAgent::GetVelocity>(),
            "SetSpeed", Setter(&NavAgent::speed, "NavAgent:SetSpeed", 0, 1000),
            "GetSpeed", Getter(&NavAgent::speed),
            "SetAcceleration", Setter(&NavAgent::acceleration, "NavAgent:SetAcceleration", 0, 100000),
            "GetAcceleration", Getter(&NavAgent::acceleration),
            "SetTurnSpeed", Setter(&NavAgent::turnSpeed, "NavAgent:SetTurnSpeed", 0, 100000),
            "GetTurnSpeed", Getter(&NavAgent::turnSpeed),
            "SetStoppingDistance", Setter(&NavAgent::stoppingDistance, "NavAgent:SetStoppingDistance", 0, 1000),
            "GetStoppingDistance", Getter(&NavAgent::stoppingDistance),
            "SetRadius", Setter(&NavAgent::radius, "NavAgent:SetRadius", 0, 1000),
            "GetRadius", Getter(&NavAgent::radius),
            "SetLookAhead", Setter(&NavAgent::lookAhead, "NavAgent:SetLookAhead", 0, 10),
            "GetLookAhead", Getter(&NavAgent::lookAhead),
            "SetHeightOffset", Setter(&NavAgent::heightOffset, "NavAgent:SetHeightOffset", -1000, 1000),
            "GetHeightOffset", Getter(&NavAgent::heightOffset));
    }
}
