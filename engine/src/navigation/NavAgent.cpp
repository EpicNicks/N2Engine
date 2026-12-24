#include "engine/navigation/NavAgent.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>

#include <math/DeterministicMath.hpp>
#include <math/Quaternion.hpp>

#include "engine/GameObjectScene.hpp"
#include "engine/Positionable.hpp"
#include "engine/Time.hpp"
#include "engine/common/ScriptUtils.hpp"
#include "engine/navigation/NavMeshSurface.hpp"
#include "engine/physics/CharacterController.hpp"
#if N2ENGINE_NETWORK_ENABLED
#include "engine/network/NetworkClient.hpp"
#include "engine/network/NetworkObject.hpp"
#endif

namespace N2Engine::AI
{
    namespace
    {
        using Math::Vector3;

        // Plain arithmetic, the same on every machine: Vector3's own functions depend on the processor

        bool Same(const Vector3 &a, const Vector3 &b) { return a.x == b.x && a.y == b.y && a.z == b.z; }

        float Flat(const Vector3 &a, const Vector3 &b)
        {
            const float x = b.x - a.x;
            const float z = b.z - a.z;
            return std::sqrt(x * x + z * z);
        }

        Vector3 Towards(const Vector3 &a, const Vector3 &b, const float part)
        {
            return {a.x + (b.x - a.x) * part, a.y + (b.y - a.y) * part, a.z + (b.z - a.z) * part};
        }

        /// How far `at` is from the line between two corners, seen from above
        float FlatFromLine(const Vector3 &at, const Vector3 &a, const Vector3 &b)
        {
            const float x = b.x - a.x;
            const float z = b.z - a.z;
            const float squared = x * x + z * z;
            const float part = squared > 0 ? std::clamp(((at.x - a.x) * x + (at.z - a.z) * z) / squared, 0.0f, 1.0f) : 0.0f;
            return Flat(at, Towards(a, b, part));
        }

        /// `from` turned about the up axis towards the direction, by at most so many radians
        Math::Quaternion Turned(const Math::Quaternion &from, const float x, const float z, const float most)
        {
            constexpr double kPi = 3.14159265358979323846;
            const double frontX = 2.0 * (static_cast<double>(from.GetX()) * from.GetZ() + static_cast<double>(from.GetW()) * from.GetY());
            const double frontZ = 1.0 - 2.0 * (static_cast<double>(from.GetX()) * from.GetX() + static_cast<double>(from.GetY()) * from.GetY());
            const double now = Math::Atan2(frontX, frontZ);
            double turn = Math::Atan2(x, z) - now;
            turn = turn > kPi ? turn - 2 * kPi : (turn < -kPi ? turn + 2 * kPi : turn);
            const double half = (now + std::clamp(turn, -static_cast<double>(most), static_cast<double>(most))) / 2;
            return {static_cast<float>(Math::Cos(half)), 0.0f, static_cast<float>(Math::Sin(half)),
                    0.0f};
        }

        /// Whether a server moves the object, and this is not it
        bool IsTheServersToMove([[maybe_unused]] const GameObject &object)
        {
#if N2ENGINE_NETWORK_ENABLED
            return Network::NetworkClient::Active() != nullptr && object.HasComponent<Network::NetworkObject>();
#else
            return false;
#endif
        }
    }

    NavAgent::NavAgent(GameObject &gameObject) : SerializableComponent(gameObject)
    {
        _gameObject.CreatePositionable();

        RegisterMember(NAMEOF(speed), speed).Range(0.0, 1000.0).Tooltip("Units a second");
        RegisterMember(NAMEOF(acceleration), acceleration).Range(0.0, 100000.0)
            .Tooltip("Units a second, a second, also for slowing down at the goal; 0: at full speed at once");
        RegisterMember(NAMEOF(turnSpeed), turnSpeed).Range(0.0, 100000.0)
            .Tooltip("Degrees a second towards where it goes, +Z in front; 0: it does not turn");
        RegisterMember(NAMEOF(stoppingDistance), stoppingDistance).Range(0.0, 1000.0).Tooltip("It has arrived this far from its goal");
        RegisterMember(NAMEOF(heightOffset), heightOffset).Range(-1000.0, 1000.0)
            .Tooltip("How high the object's origin is above the ground, such as half its height. Not used with a CharacterController.");

        RegisterMember("navMoving", _moving).Replicated().Hidden().ReadOnly();
        RegisterMember("navFrom", _from).Replicated().Hidden().ReadOnly();
        RegisterMember("navGoal", _goal).Replicated().Hidden().ReadOnly();
        RegisterMember("navCorner", _corner).Replicated().Hidden().ReadOnly();
        RegisterMember("navPace", _pace).Replicated().Hidden().ReadOnly();
    }

    float NavAgent::Offset() const
    {
        const auto *const controller = GetGameObject().GetComponent<Physics::CharacterController>();
        return controller != nullptr ? controller->height * 0.5f : heightOffset;
    }

    bool NavAgent::FindPath()
    {
        if (_mesh && Same(_foundFrom, _from) && Same(_foundGoal, _goal))
        {
            return _status != NavPathStatus::None;
        }
        const Scene *const scene = GetGameObject().GetScene();
        _mesh = scene != nullptr ? MeshAt(*scene, _from) : nullptr;
        _status = NavPathStatus::None;
        _corners.clear();
        if (_mesh)
        {
            _status = _mesh->FindPath(_from, _goal, _corners);
        }
        _foundFrom = _from;
        _foundGoal = _goal;
        return _status != NavPathStatus::None;
    }

    bool NavAgent::SetDestination(const Vector3 &goal)
    {
        const Positionable *const place = GetGameObject().GetPositionable();
        if (place == nullptr)
        {
            return false;
        }
        const Vector3 from = _from;
        const Vector3 before = _goal;
        const Vector3 at = place->GetPosition();
        _from = Vector3(at.x, at.y - Offset(), at.z);
        _goal = goal;
        _mesh = nullptr; // a new search, on what the mesh is now
        if (!FindPath())
        {
            _from = from;
            _goal = before;
            _mesh = nullptr;
            return false;
        }
        _corner = 1;
        _moving = true;
        return true;
    }

    void NavAgent::Stop()
    {
        if (_moving)
        {
            if (auto *const controller = GetGameObject().GetComponent<Physics::CharacterController>())
            {
                (void)controller->SetInput({});
            }
        }
        _moving = false;
        _pace = 0;
        _velocity = Vector3(0, 0, 0);
    }

    NavPathStatus NavAgent::GetPathStatus()
    {
        return _moving && FindPath() ? _status : NavPathStatus::None;
    }

    float NavAgent::RemainingFrom(const Vector3 &foot) const
    {
        const auto next = static_cast<std::size_t>(std::max(_corner, 1));
        if (next >= _corners.size())
        {
            return _corners.empty() ? 0.0f : Flat(foot, _corners.back());
        }
        float distance = Flat(foot, _corners[next]);
        for (std::size_t i = next + 1; i < _corners.size(); ++i)
        {
            distance += Flat(_corners[i - 1], _corners[i]);
        }
        return distance;
    }

    float NavAgent::GetRemainingDistance()
    {
        const Positionable *const place = GetGameObject().GetPositionable();
        return _moving && place != nullptr && FindPath() ? RemainingFrom(place->GetPosition()) : 0.0f;
    }

    std::vector<Vector3> NavAgent::GetCorners()
    {
        if (!_moving || !FindPath())
        {
            return {};
        }
        const auto next = std::min(static_cast<std::size_t>(std::max(_corner, 1)), _corners.size() - 1);
        return {_corners.begin() + static_cast<std::ptrdiff_t>(next), _corners.end()};
    }

    void NavAgent::OnFixedUpdate()
    {
        if (!IsTheServersToMove(GetGameObject()))
        {
            Step(Time::GetFixedDeltaTime());
        }
    }

    void NavAgent::Step(const float dt)
    {
        Positionable *const place = GetGameObject().GetPositionable();
        if (!_moving || place == nullptr || !(dt > 0) || !std::isfinite(dt))
        {
            return;
        }
        if (!FindPath())
        {
            Stop();
            return;
        }
        auto *const controller = GetGameObject().GetComponent<Physics::CharacterController>();
        const float offset = Offset();
        const Vector3 at = place->GetPosition();
        Vector3 foot(at.x, at.y - offset, at.z);

        // Pushed or put aside: from there it is another path
        const auto corner = [&] { return std::clamp<std::size_t>(static_cast<std::size_t>(std::max(_corner, 1)), 1, _corners.size() - 1); };
        const float width = std::max(_mesh->GetSettings().agentRadius, 0.25f);
        if (_corners.size() > 1 && FlatFromLine(foot, _corners[corner() - 1], _corners[corner()]) > width)
        {
            _from = foot;
            _corner = 1;
            if (!FindPath())
            {
                Stop();
                return;
            }
        }

        const float remaining = RemainingFrom(foot);
        // A controller gets no nearer than its own steps are long
        const float near = std::max(stoppingDistance, controller != nullptr ? 0.02f : 1.0e-4f);
        if (_corners.size() < 2 || remaining <= near)
        {
            Stop();
            return;
        }
        const float most = std::max(speed, 0.0f);
        _pace = acceleration > 0 ? std::min({most, _pace + acceleration * dt, std::sqrt(2 * acceleration * remaining)}) : most;
        float left = std::min(_pace * dt, remaining);
        const float step = left;

        // Along the corners for as far as a tick goes
        Vector3 target = foot;
        while (true)
        {
            const Vector3 &next = _corners[corner()];
            const float distance = Flat(target, next);
            const float reached = controller != nullptr ? std::max(step, 0.05f) : 0.0f;
            const bool last = corner() + 1 == _corners.size();
            if (!last && distance <= std::max(left, reached))
            {
                left = std::max(left - distance, 0.0f);
                target = next;
                _corner = static_cast<int>(corner()) + 1;
                continue;
            }
            target = distance > left ? Towards(target, next, left / distance) : next;
            break;
        }

        const float x = target.x - foot.x;
        const float z = target.z - foot.z;
        const float length = std::sqrt(x * x + z * z);
        if (controller != nullptr)
        {
            const float pace = length > 0 ? step / dt / length : 0.0f;
            (void)controller->SetInput({.move = Vector3(x * pace, 0, z * pace)});
            _velocity = Vector3(x * pace, 0, z * pace);
        }
        else
        {
            const Vector3 to = _mesh->Walk(foot, target).value_or(target);
            _velocity = Vector3((to.x - foot.x) / dt, (to.y - foot.y) / dt, (to.z - foot.z) / dt);
            foot = to;
        }

        if (turnSpeed > 0 && length > 1.0e-5f)
        {
            const Math::Quaternion turned = Turned(place->GetRotation(), x, z, turnSpeed * 0.017453292f * dt);
            if (controller != nullptr)
            {
                place->SetRotation(turned);
            }
            else
            {
                place->SetPositionAndRotation(Vector3(foot.x, foot.y + offset, foot.z), turned);
            }
        }
        else if (controller == nullptr)
        {
            place->SetPosition(Vector3(foot.x, foot.y + offset, foot.z));
        }
    }
}
