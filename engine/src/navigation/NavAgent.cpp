#include "engine/navigation/NavAgent.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include <math/DeterministicMath.hpp>
#include <math/Quaternion.hpp>

#include "engine/GameObjectScene.hpp"
#include "engine/Positionable.hpp"
#include "engine/Time.hpp"
#include "engine/common/ScriptUtils.hpp"
#include "engine/navigation/NavMeshSurface.hpp"
#include "engine/navigation/Walkers.hpp"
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

        /// Never destroyed, as NavMeshSurface.cpp's list: agents may be freed during static destruction
        std::vector<NavAgent *> &Agents()
        {
            static auto *const agents = new std::vector<NavAgent *>;
            return *agents;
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

        RegisterMember(NAMEOF(radius), radius).Range(0.0, 1000.0)
            .Tooltip("How much room it takes up for others that walk, and for entities that steer; 0: they do not see it");
        RegisterMember(NAMEOF(lookAhead), lookAhead).Range(0.0, 10.0)
            .Tooltip("It goes round whom it would run into within so many seconds; 0: it walks through them");

        RegisterMember("navMoving", _moving).Replicated().Hidden().ReadOnly();
        RegisterMember("navFrom", _from).Replicated().Hidden().ReadOnly();
        RegisterMember("navGoal", _goal).Replicated().Hidden().ReadOnly();
        RegisterMember("navCorner", _corner).Replicated().Hidden().ReadOnly();
        RegisterMember("navPace", _pace).Replicated().Hidden().ReadOnly();
        RegisterMember("navVelocity", _velocity).Replicated().Hidden().ReadOnly();
        RegisterMember("navNearest", _nearest).Replicated().Hidden().ReadOnly();
        RegisterMember("navHeld", _held).Replicated().Hidden().ReadOnly();
    }

    NavAgent::~NavAgent() { std::erase(Agents(), this); }

    void NavAgent::OnAttach()
    {
        if (!_listed)
        {
            _listed = true;
            Agents().push_back(this);
        }
    }

    void NavAgent::OnDestroy()
    {
        _listed = false;
        std::erase(Agents(), this);
    }

    std::vector<NavAgent *> NavAgent::In(const Scene &scene)
    {
        std::vector<NavAgent *> found;
        std::ranges::copy_if(Agents(), std::back_inserter(found), [&](const NavAgent *const agent)
        {
            return agent->GetGameObject().GetScene() == &scene && agent->IsActive() && agent->GetGameObject().IsActiveInHierarchy();
        });
        return found;
    }

    Vector3 NavAgent::Foot(const Positionable &place) const
    {
        const Vector3 at = place.GetPosition();
        return {at.x, at.y - Offset(), at.z};
    }

    bool NavAgent::IsPlaceTaken(const Vector3 &foot, const float remaining, const float dt)
    {
        // Held up for so long, it asks; and for so long, it also settles for the edge of the crowd
        constexpr float kTouching = 0.1f;
        constexpr float kWaiting = 1.0f;

        const Scene *const scene = GetGameObject().GetScene();
        const ECS::SteerField *const field = scene != nullptr ? scene->GetWalkers().Field() : nullptr;
        if (field == nullptr || !(lookAhead > 0))
        {
            return false;
        }
        if (_nearest <= 0 || remaining < _nearest - 0.05f * radius)
        {
            _nearest = remaining;
            _held = 0;
            return false;
        }
        _held += dt;
        if (_held < kTouching)
        {
            return false;
        }

        const float own = Flat(foot, _corners.back());
        // Those who stand and are nearer to the goal
        const auto isBefore = [&](const ECS::SteerNeighbour &other)
        {
            return !other.yields && std::fabs(other.velocity.x) + std::fabs(other.velocity.z) < 0.01f &&
                   std::fabs(other.position.y - foot.y) <= radius + other.radius &&
                   Flat(Vector3(other.position.x, other.position.y, other.position.z), _corners.back()) < own;
        };
        std::array<std::uint32_t, ECS::SteerField::kMost> near{};
        const std::size_t count = field->Nearest({foot.x, foot.y, foot.z}, radius * 1.3f, near, _walker);
        float widest = radius;
        bool isTouching = false;
        for (const std::uint32_t index : std::span(near).first(count))
        {
            widest = std::max(widest, field->Get(index).radius);
            isTouching = isTouching || isBefore(field->Get(index));
        }
        const bool isWaiting = _held > kWaiting;
        if (!isTouching && !isWaiting)
        {
            return false;
        }
        // Agents only: things that lie about are no crowd. So many have about this much room round the goal.
        const std::vector<ECS::SteerNeighbour> &agents = *scene->GetWalkers().Guests();
        const float crowd = 2 * radius * std::sqrt(static_cast<float>(std::ranges::count_if(agents, isBefore)));
        if (isWaiting)
        {
            _held = kTouching; // it asks again after another wait
            return remaining <= stoppingDistance + radius + widest + 2 * crowd;
        }
        return remaining <= stoppingDistance + crowd;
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
        _nearest = 0;
        _held = 0;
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
        _nearest = 0;
        _held = 0;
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
        Vector3 foot = Foot(*place);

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
        if (_corners.size() < 2 || remaining <= near || IsPlaceTaken(foot, remaining, dt))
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

        float x = target.x - foot.x;
        float z = target.z - foot.z;
        const Scene *const scene = GetGameObject().GetScene();
        const ECS::SteerField *const field = scene != nullptr ? scene->GetWalkers().Field() : nullptr;
        bool isAside = false;
        if (field != nullptr && lookAhead > 0)
        {
            const ECS::SteerPoint before{_velocity.x, 0, _velocity.z};
            const ECS::SteerPoint wanted{x / dt, 0, z / dt};
            const ECS::SteerPoint steered = field->Steer({.position = {foot.x, foot.y, foot.z},
                                                          .velocity = before,
                                                          .wanted = wanted,
                                                          .speed = most,
                                                          .radius = radius,
                                                          .lookAhead = std::min(lookAhead, Walkers::kMostReach / std::max(most, 1.0f)),
                                                          .entity = _walker},
                                                         dt);
            isAside = Flat(Vector3(wanted.x, 0, wanted.z), Vector3(steered.x, 0, steered.z)) > 1.0e-3f * most;
            if (isAside)
            {
                const ECS::SteerPoint next = acceleration > 0 ? ECS::TowardsVelocity(before, steered, 2 * acceleration * dt) : steered;
                x = next.x * dt;
                z = next.z * dt;
                target = Vector3(foot.x + x, foot.y, foot.z + z);
                // It gets up to speed again from what it has now
                _pace = std::min(_pace, std::sqrt(next.x * next.x + next.z * next.z));
                // Many at one corner would wait for each other to pass through that very point: from here, maybe it is past it
                if (corner() + 1 < _corners.size() && Flat(foot, _corners[corner()]) < 4 * radius)
                {
                    _from = foot;
                    _corner = 1;
                }
            }
        }
        const float length = std::sqrt(x * x + z * z);
        if (controller != nullptr)
        {
            // Round a corner the way is longer than what it gets forward
            const float pace = isAside ? 1.0f / dt : length > 0 ? step / dt / length : 0.0f;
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
