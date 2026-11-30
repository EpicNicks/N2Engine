#pragma once

// The stateful test plugin (fixtures/stateful.c) as the tests use it: one instance of its state per simulated peer. A
// process has one plugin registry and a loaded plugin stays in it, where every later rollback test would pick it up, so
// each peer takes a copy of the registered plugin, points it at its own state, and takes the plugin out of the registry
// again (PluginRegistry::ForgetForTesting).

#include <array>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include <n2plugin.h>

#include "engine/plugins/PluginRegistry.hpp"
#include "fixtures/stateful.h"

extern "C" int n2_plugin_init_n2stateful(const n2_host *host, n2_plugin_info *info, char *error, uint32_t error_capacity);

namespace N2Engine::Plugins::Testing
{
    /**
     * Takes the plugins of these names out of the registry when the scope ends, however it ends: a failed ASSERT returns
     * from the test early, and a stateful plugin left registered would be covered by every later RollbackWorld of the
     * process (every rollback test after it would fail for nothing it did). A name that is not registered then is skipped.
     */
    class ForgetOnExit
    {
    public:
        ForgetOnExit() = default;
        ForgetOnExit(const std::initializer_list<std::string_view> names)
        {
            for (const std::string_view name : names)
            {
                _names.emplace_back(name);
            }
        }
        ~ForgetOnExit()
        {
            for (const std::string &name : _names)
            {
                PluginRegistry::Instance().ForgetForTesting(name);
            }
        }
        ForgetOnExit(const ForgetOnExit &) = delete;
        ForgetOnExit &operator=(const ForgetOnExit &) = delete;

        void Add(std::string name) { _names.push_back(std::move(name)); }

    private:
        std::vector<std::string> _names;
    };

    struct StatefulPeer
    {
        n2_stateful_instance instance{};
        /// A copy of the linked-in plugin whose functions and callbacks work on `instance`
        Plugin plugin;

        StatefulPeer()
        {
            PluginRegistry &registry = PluginRegistry::Instance();
            const auto loaded = registry.Register(&n2_plugin_init_n2stateful, "n2stateful");
            EXPECT_TRUE(loaded.has_value()) << (loaded ? std::string() : loaded.error());
            if (!loaded)
            {
                return;
            }
            plugin = **loaded;
            registry.ForgetForTesting("n2stateful");
            for (PluginFunction &function : plugin.functions)
            {
                function.user = &instance;
            }
            if (plugin.state)
            {
                plugin.state->user = &instance;
            }
        }
        StatefulPeer(const StatefulPeer &) = delete;
        StatefulPeer &operator=(const StatefulPeer &) = delete;

        /// The plugin's step(amount), called as the engine calls a plugin function
        void Step(const std::int64_t amount)
        {
            n2_value argument{};
            argument.type = N2_TYPE_INT;
            argument.as.integer = amount;
            n2_value result{};
            std::array<char, N2_PLUGIN_ERROR_CAPACITY> error{};
            for (const PluginFunction &function : plugin.functions)
            {
                if (function.name == "step")
                {
                    EXPECT_EQ(function.function(function.user, &argument, 1, &result, error.data(),
                                                static_cast<std::uint32_t>(error.size())),
                              0)
                        << error.data();
                    return;
                }
            }
            ADD_FAILURE() << "the plugin has no step function";
        }
    };
}
