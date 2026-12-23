// A sample native plugin in C++ (docs/scripting-lua.html#native-cpp, issue #563): two component types written as classes
// with n2plugin.hpp. samples/native-plugin does the same in C, and has functions for Lua too.
#include <n2plugin.hpp>

#include <cmath>
#include <cstdint>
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
}

N2_PLUGIN_ENTRY(n2samplecpp)
{
    return n2::RegisterPlugin(host, info, error, error_capacity, N2_SAMPLE_CPP_PLUGIN_NAME, "1.0",
                              [](n2::Plugin &plugin)
                              {
                                  plugin.Add<n2samplecpp::Follower>();
                                  plugin.Add<n2samplecpp::Dice>();
                              });
}
