// A sample native plugin in C++ (docs/scripting-lua.html#native-cpp, issue #563): three component types written as classes
// with n2plugin.hpp. samples/native-plugin does the same in C, and has functions for Lua too.
#include <n2plugin.hpp>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>

// The engine's tests build this file twice, under two names, to load both
#ifndef N2_SAMPLE_CPP_PLUGIN_NAME
#define N2_SAMPLE_CPP_PLUGIN_NAME "n2samplecpp"
#endif

namespace n2samplecpp
{
    /// Moves its object towards the one named `target`, at `speed` units a second
    struct Follower final : n2::Component
    {
        static constexpr const char *Name = "Follower";

        enum class State
        {
            Searching,
            Following,
            Arrived,
        };

        std::string target = "Player";
        double speed = 3.0;
        double stopDistance = 1.0;
        n2::Vector3 offset;
        State state = State::Searching;
        std::int64_t touches = 0;

        static void Describe(n2::Fields<Follower> &fields)
        {
            fields.Add("target", &Follower::target).Capacity(64).Tooltip("The name of the object to follow");
            fields.Add("speed", &Follower::speed).Range(0.0, 100.0).Tooltip("Units a second");
            fields.Add("stopDistance", &Follower::stopDistance).Range(0.0, 100.0);
            fields.Add("offset", &Follower::offset).Tooltip("Added to the target's position");
            fields.Add("state", &Follower::state).Options({"Searching", "Following", "Arrived"}).ReadOnly();
            fields.Add("touches", &Follower::touches).ReadOnly().Tooltip("Collisions begun");
        }

        void OnUpdate(const double deltaTime)
        {
            // A handle stays good until its object is destroyed; then the name is looked for again
            if (!_found || !_found.IsAlive())
            {
                _found = Self().FindInScene(target);
            }
            if (!_found || _found == Self() || !_found.HasTransform())
            {
                state = State::Searching;
                return;
            }
            const n2::Vector3 position = Self().Position();
            const n2::Vector3 way = _found.Position() + offset - position;
            const double distance = std::sqrt(way.x * way.x + way.y * way.y + way.z * way.z);
            const double left = distance - stopDistance;
            if (!(left > 1e-6))
            {
                state = State::Arrived;
                return;
            }
            const double step = speed * deltaTime < left ? speed * deltaTime : left;
            Self().SetPosition(position + way * (step / distance));
            state = State::Following;
        }

        void OnCollisionEnter(const n2::Contact &) { ++touches; }

    private:
        n2::Object _found;
    };

    /// Fires a copy of `prefab`, or a ball it puts together itself, along `direction` when the input action `action` begins
    struct Launcher final : n2::Component
    {
        static constexpr const char *Name = "Launcher";

        std::string action = "Fire";
        std::string prefab;
        n2::Vector3 direction{0.0, 0.0, 1.0};
        double speed = 15.0;
        double clearance = 1.0;
        std::int64_t fired = 0;

        static void Describe(n2::Fields<Launcher> &fields)
        {
            fields.Add("action", &Launcher::action).Capacity(64).Tooltip("An action of the current action map");
            fields.Add("prefab", &Launcher::prefab).Capacity(256).Tooltip("res:// path; empty for a plain ball");
            fields.Add("direction", &Launcher::direction).Tooltip("In world space");
            fields.Add("speed", &Launcher::speed).Range(0.0, 500.0).Tooltip("Units a second");
            fields.Add("clearance", &Launcher::clearance).Range(0.0, 100.0).Tooltip("Does not fire at anything nearer");
            fields.Add("fired", &Launcher::fired).ReadOnly();
        }

        void OnUpdate(double)
        {
            const double length = std::sqrt(direction.x * direction.x + direction.y * direction.y + direction.z * direction.z);
            if (!n2::Input(action.c_str()).started || !(length > 0.0))
            {
                return;
            }
            const n2::Vector3 along = direction * (1.0 / length);
            const n2::Vector3 muzzle = Self().Position() + along * 0.5;
            if (clearance > 0.0 && n2::Raycast(muzzle, along, {.maxDistance = clearance, .ignoreTriggers = true}))
            {
                return;
            }
            // Its body is made with the next attach pass, and starts with the velocity set here
            Load(muzzle).SetVelocity(along * speed);
            ++fired;
        }

    private:
        [[nodiscard]] n2::Object Load(const n2::Vector3 &at) const
        {
            if (!prefab.empty())
            {
                return Self().Spawn(prefab.c_str(), at); // its root has the Rigidbody
            }
            const n2::Object ball = Self().CreateInScene("Ball");
            ball.SetPosition(at);
            ball.SetScale({0.3, 0.3, 0.3});
            ball.AddComponent("SphereRenderer");
            ball.AddComponent("SphereCollider");
            ball.AddComponent("Rigidbody").Set("mass", 0.2);
            return ball;
        }
    };

    /// Rolls a die every fixed step. Its random stream is a plain member, and SaveState and LoadState put it in rollback
    /// snapshots (docs/netcode.html#component-state), so a rollback rolls the same numbers again.
    struct Dice final : n2::Component
    {
        static constexpr const char *Name = "Dice";

        std::int32_t sides = 6;
        std::int32_t last = 0;

        static void Describe(n2::Fields<Dice> &fields)
        {
            fields.Add("sides", &Dice::sides).Range(2.0, 100.0).Tooltip("Faces of the die");
            fields.Add("last", &Dice::last).Replicated().ReadOnly().Tooltip("The last roll");
        }

        void OnFixedUpdate(double)
        {
            if (sides < 2)
            {
                throw n2::Error(N2_BAD_VALUE, "a die has at least 2 sides"); // logged; nothing is written back
            }
            _stream ^= _stream << 13;
            _stream ^= _stream >> 17;
            _stream ^= _stream << 5;
            last = static_cast<std::int32_t>(_stream % static_cast<std::uint32_t>(sides)) + 1;
        }

        void SaveState(n2::StateWriter &writer) const { writer.Write(_stream); }

        void LoadState(n2::StateReader &reader)
        {
            const auto stream = reader.Read<std::uint32_t>();
            if (stream == 0)
            {
                throw n2::Error(N2_BAD_VALUE, "a xorshift stream is never 0"); // it may come from another player
            }
            _stream = stream;
        }

    private:
        std::uint32_t _stream = 0x9E3779B9u;
    };

    /// An entity component (docs/entities.html#plugins): what has it flies in circles. A Crowd whose `components` names
    /// "n2samplecpp.Circling" makes a flock.
    struct Circling
    {
        static constexpr const char *Name = "Circling";

        float turn = 1.0f; // radians a second

        static void Describe(n2::EntityFields<Circling> &fields) { fields.Add("turn", &Circling::turn); }
    };

    /// The system: turns each velocity about the up axis. The engine's own then moves the entity by it. Called for many
    /// entities at a time, on several threads at once: it touches its arrays and nothing else.
    constexpr auto Circle = [](n2::Chunk &chunk, std::span<n2::Velocity> velocity, std::span<const Circling> circling)
    {
        for (std::size_t i = 0; i < chunk.Count(); ++i)
        {
            const float angle = circling[i].turn * chunk.DeltaTime();
            const float sine = std::sin(angle);
            const float cosine = std::cos(angle);
            const n2::Velocity before = velocity[i];
            velocity[i].x = before.x * cosine + before.z * sine;
            velocity[i].z = before.z * cosine - before.x * sine;
        }
    };
}

N2_PLUGIN_ENTRY(n2samplecpp)
{
    return n2::RegisterPlugin(host, info, error, error_capacity, N2_SAMPLE_CPP_PLUGIN_NAME, "1.0",
                              [](n2::Plugin &plugin)
                              {
                                  plugin.Add<n2samplecpp::Follower>();
                                  plugin.Add<n2samplecpp::Dice>();
                                  // An older engine loads the plugin without it
                                  if (plugin.Offers(N2_FEATURE_ENGINE_COMPONENTS | N2_FEATURE_SPAWN | N2_FEATURE_PHYSICS |
                                                    N2_FEATURE_INPUT))
                                  {
                                      plugin.Add<n2samplecpp::Launcher>();
                                  }
                                  if (plugin.Offers(N2_FEATURE_ENTITIES))
                                  {
                                      plugin.AddEntityComponent<n2samplecpp::Circling>();
                                      plugin.AddSystem("Circle", n2samplecpp::Circle);
                                  }
                              });
}
