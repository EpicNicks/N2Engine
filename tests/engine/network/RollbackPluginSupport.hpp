#pragma once

// The rollback tests' Arena game (RollbackTestSupport.hpp) with the stateful test plugin in its simulation: each tick
// feeds the inputs to the plugin and adds something of the plugin's total to a replicated score, so a peer whose plugin
// state is not put back, or not received, runs another game.

#include <cstddef>
#include <cstdint>

#include "../plugins/StatefulPluginSupport.hpp"
#include "RollbackTestSupport.hpp"
#include "engine/plugins/PluginState.hpp"

namespace N2Engine::Network::Testing::Rollback
{
    /// Makes `peer` the arena's one plugin with state (the arena's own copy of the state, as another process would have)
    inline void GiveStatefulPlugin(Arena &arena, const Plugins::Testing::StatefulPeer &peer)
    {
        const Plugins::Plugin *const plugins[] = {&peer.plugin};
        arena.rollback.SetStatePlugins(plugins);
    }

    /// One tick of the game and its plugin
    inline bool StepWithPlugin(Arena &arena, Plugins::Testing::StatefulPeer &peer, const N2Net::TickInputs &inputs)
    {
        std::int64_t amount = inputs.tick;
        for (std::uint32_t slot = 0; slot < arena.slots; ++slot)
        {
            for (const std::uint8_t byte : inputs.inputs[slot].Bytes())
            {
                amount = amount * 7 + byte;
            }
        }
        peer.Step(amount);
        if (!arena.Step(inputs))
        {
            return false;
        }
        NetworkObject *const first = arena.world.Find(NetworkId{1});
        if (first == nullptr)
        {
            return false;
        }
        first->GetGameObject().GetComponent<Avatar>()->score +=
            static_cast<int>(static_cast<std::uint64_t>(peer.instance.total) % 7u);
        return true;
    }
}
