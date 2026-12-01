#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <format>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <n2plugin.h>

#include "StatefulPluginSupport.hpp"
#include "engine/plugins/PluginRegistry.hpp"
#include "engine/plugins/PluginState.hpp"

// The simulation state of native plugins (issue #480, rollback hooks): registering the save, load and hash callbacks, and
// the engine's calls of them with their limits and failures. What rollback does with them is in
// network/RollbackPluginTests.cpp.

using namespace N2Engine;
using Plugins::Plugin;
using Plugins::PluginRegistry;
using Plugins::Testing::StatefulPeer;

namespace
{
    int SaveNothing(void *, n2_state_write_function, void *, char *, std::uint32_t) { return 0; }
    int LoadNothing(void *, const void *, std::uint64_t, char *, std::uint32_t) { return 0; }
    int HashNothing(void *, std::uint64_t *hash, char *, std::uint32_t)
    {
        *hash = 7;
        return 0;
    }

    n2_state_hooks Hooks()
    {
        n2_state_hooks hooks{};
        hooks.struct_size = static_cast<std::uint32_t>(sizeof(hooks));
        hooks.save = &SaveNothing;
        hooks.load = &LoadNothing;
        hooks.hash = &HashNothing;
        return hooks;
    }

    /// What the next ConfiguredEntry does
    struct EntryPlan
    {
        std::string name = "state-plan";
        const char *version = "1.0";
        /// How many times it registers `hooks`
        int registrations = 1;
        n2_state_hooks hooks = Hooks();
        bool nullHooks = false;
        /// The host table the entry got
        const n2_host *host = nullptr;
        /// What the first registration returned
        int result = -1;
    };

    EntryPlan g_plan;

    int ConfiguredEntry(N2_PLUGIN_ENTRY_PARAMETERS)
    {
        (void)error;
        (void)error_capacity;
        g_plan.host = host;
        info->abi = N2_PLUGIN_ABI;
        info->name = g_plan.name.c_str();
        info->version = g_plan.version;
        for (int i = 0; i < g_plan.registrations; ++i)
        {
            const int result = host->register_state(host->context, g_plan.nullHooks ? nullptr : &g_plan.hooks);
            if (i == 0)
            {
                g_plan.result = result;
            }
        }
        // A refusal is ignored here: the host fails the load by itself
        return 0;
    }

    /// The names of the plugins LoadPlan registered in this test, which TearDown takes out of the registry
    std::vector<std::string> g_registered;

    std::string LoadPlan()
    {
        const auto loaded = PluginRegistry::Instance().Register(&ConfiguredEntry);
        if (loaded.has_value())
        {
            g_registered.push_back((*loaded)->name);
        }
        return loaded.has_value() ? std::string("(loaded)") : loaded.error();
    }

    bool Contains(const std::string &text, const std::string_view part) { return text.find(part) != std::string::npos; }

    /// Every plugin a test registered is taken out again at its end, even when an ASSERT stopped it early: one left in
    /// the registry would be covered by every later RollbackWorld of the process.
    class PluginStateTest : public ::testing::Test
    {
    protected:
        void SetUp() override
        {
            g_plan = EntryPlan{};
            g_registered.clear();
        }
        void TearDown() override
        {
            for (const std::string &name : g_registered)
            {
                PluginRegistry::Instance().ForgetForTesting(name);
            }
            g_registered.clear();
        }
    };

    /// A plugin with these callbacks, not in the registry
    Plugin Handmade(const n2_state_save_function save, const n2_state_load_function load = &LoadNothing,
                    const n2_state_hash_function hash = &HashNothing)
    {
        Plugin plugin;
        plugin.name = "handmade";
        n2_state_hooks hooks = Hooks();
        hooks.save = save;
        hooks.load = load;
        hooks.hash = hash;
        plugin.state = hooks;
        return plugin;
    }

    /// Writes `*user` bytes in pieces of at most 1 MiB, and says it succeeded whatever the host answered
    int SaveMany(void *user, const n2_state_write_function write, void *writer, char *, std::uint32_t)
    {
        const std::vector<std::uint8_t> piece(1024 * 1024, 0x5A);
        std::uint64_t left = *static_cast<const std::uint64_t *>(user);
        while (left > 0)
        {
            const std::uint64_t count = left < piece.size() ? left : piece.size();
            (void)write(writer, piece.data(), count);
            left -= count;
        }
        return 0;
    }

    int SaveFromNull(void *, const n2_state_write_function write, void *writer, char *, std::uint32_t)
    {
        EXPECT_EQ(write(writer, nullptr, 0), 0) << "nothing to write is allowed";
        EXPECT_NE(write(writer, nullptr, 4), 0);
        const std::uint8_t byte = 1;
        EXPECT_NE(write(writer, &byte, 1), 0) << "the save has failed already";
        return 0;
    }

    int SaveHuge(void *, const n2_state_write_function write, void *writer, char *error, const std::uint32_t capacity)
    {
        const std::uint8_t byte = 1;
        EXPECT_EQ(write(writer, &byte, 1), 0);
        EXPECT_NE(write(writer, &byte, ~std::uint64_t{0}), 0) << "a size past the limit is not read";
        std::snprintf(error, capacity, "%s", "gave up");
        return 1;
    }

    int SaveFails(void *, n2_state_write_function, void *, char *error, const std::uint32_t capacity)
    {
        std::snprintf(error, capacity, "%s", "the disk is on fire");
        return 1;
    }

    int LoadFillsTheMessage(void *, const void *, std::uint64_t, char *error, const std::uint32_t capacity)
    {
        std::memset(error, 'x', capacity); // no terminating zero
        return 3;
    }

    int HashFails(void *, std::uint64_t *hash, char *, std::uint32_t)
    {
        *hash = 99;
        return 1;
    }
}

TEST_F(PluginStateTest, TheCallbacksAreCopiedAndRegisteringEndsWithTheEntry)
{
    int marker = 0;
    g_plan.hooks.user = &marker;
    ASSERT_EQ(LoadPlan(), "(loaded)");
    EXPECT_EQ(g_plan.result, 0);
    const Plugin *const plugin = PluginRegistry::Instance().Find("state-plan");
    ASSERT_NE(plugin, nullptr);
    g_plan.hooks = n2_state_hooks{}; // the plugin's own copy is no longer read
    ASSERT_TRUE(plugin->state.has_value());
    EXPECT_EQ(plugin->state->user, &marker);
    EXPECT_TRUE(plugin->state->save == &SaveNothing);
    EXPECT_TRUE(plugin->state->hash == &HashNothing);

    const n2_state_hooks late = Hooks();
    EXPECT_NE(g_plan.host->register_state(g_plan.host->context, &late), 0);
    EXPECT_GE(g_plan.host->struct_size, offsetof(n2_host, register_state) + sizeof(g_plan.host->register_state));
}

TEST_F(PluginStateTest, BadCallbacksFailTheLoadAndSayWhy)
{
    const auto refused = [](const std::string_view part)
    {
        const std::string error = LoadPlan();
        EXPECT_TRUE(Contains(error, part)) << error;
        EXPECT_NE(g_plan.result, 0);
        EXPECT_EQ(PluginRegistry::Instance().Find("state-plan"), nullptr);
        g_plan = EntryPlan{};
    };
    g_plan.nullHooks = true;
    refused("null or their struct_size is too small");
    g_plan.hooks.struct_size = static_cast<std::uint32_t>(offsetof(n2_state_hooks, hash));
    refused("null or their struct_size is too small");
    g_plan.hooks.save = nullptr;
    refused("need all of save, load and hash");
    g_plan.hooks.load = nullptr;
    refused("need all of save, load and hash");
    g_plan.hooks.hash = nullptr;
    refused("need all of save, load and hash");

    g_plan.registrations = 2;
    const std::string twice = LoadPlan();
    EXPECT_TRUE(Contains(twice, "registered twice")) << twice;
    EXPECT_EQ(g_plan.result, 0) << "the first one was taken";
    EXPECT_EQ(PluginRegistry::Instance().Find("state-plan"), nullptr);
}

TEST_F(PluginStateTest, APluginWithCallbacksNeedsABoundedVersion)
{
    const std::string longest(PluginRegistry::MaxVersionLength, 'v');
    const std::string tooLong = longest + 'v';
    g_plan.version = tooLong.c_str();
    const std::string error = LoadPlan();
    EXPECT_TRUE(Contains(error, "its version must be printable ASCII of at most 64 characters")) << error;

    g_plan.version = longest.c_str();
    ASSERT_EQ(LoadPlan(), "(loaded)");
    EXPECT_EQ(PluginRegistry::Instance().Find("state-plan")->version, longest);
    ASSERT_TRUE(PluginRegistry::Instance().ForgetForTesting("state-plan"));

    g_plan.version = nullptr;
    ASSERT_EQ(LoadPlan(), "(loaded)");
    EXPECT_EQ(PluginRegistry::Instance().Find("state-plan")->version, "");
}

TEST_F(PluginStateTest, OnlySoManyPluginsMayHaveCallbacks)
{
    PluginRegistry &registry = PluginRegistry::Instance();
    const std::size_t before = Plugins::LoadedStatefulPlugins().size();
    ASSERT_LT(before, PluginRegistry::MaxStatePlugins);
    std::vector<std::string> names;
    for (std::size_t i = before; i < PluginRegistry::MaxStatePlugins; ++i)
    {
        g_plan.name = std::format("state-many-{}", i);
        ASSERT_EQ(LoadPlan(), "(loaded)") << i;
        names.push_back(g_plan.name);
    }
    g_plan.name = "state-one-too-many";
    const std::string error = LoadPlan();
    EXPECT_TRUE(Contains(error, "the most there may be")) << error;
    EXPECT_EQ(Plugins::LoadedStatefulPlugins().size(), PluginRegistry::MaxStatePlugins);
    for (const std::string &name : names)
    {
        EXPECT_TRUE(registry.ForgetForTesting(name));
    }
    EXPECT_EQ(Plugins::LoadedStatefulPlugins().size(), before);
    EXPECT_FALSE(registry.ForgetForTesting("state-many-never"));
}

TEST_F(PluginStateTest, ForgettingTakesAPluginOutOfTheListAndLeavesItUsable)
{
    ASSERT_EQ(LoadPlan(), "(loaded)");
    PluginRegistry &registry = PluginRegistry::Instance();
    const Plugin *const plugin = registry.Find("state-plan");
    ASSERT_NE(plugin, nullptr);
    const std::size_t count = registry.Loaded().size();
    EXPECT_EQ(registry.Loaded().back(), plugin) << "in the order they were loaded";
    ASSERT_TRUE(registry.ForgetForTesting("state-plan"));
    EXPECT_EQ(registry.Find("state-plan"), nullptr);
    EXPECT_EQ(registry.Loaded().size(), count - 1);
    EXPECT_EQ(plugin->name, "state-plan") << "nothing is freed";
    EXPECT_FALSE(registry.ForgetForTesting("state-plan"));
}

TEST_F(PluginStateTest, TheStatefulOnesAreOrderedByName)
{
    Plugin b = Handmade(&SaveNothing);
    b.name = "b";
    Plugin a = Handmade(&SaveNothing);
    a.name = "a";
    Plugin without;
    without.name = "c";
    const std::vector<const Plugin *> all{&b, nullptr, &without, &a, &b};
    const std::vector<const Plugin *> stateful = Plugins::StatefulPlugins(all);
    EXPECT_EQ(stateful, (std::vector<const Plugin *>{&a, &b}));

    const std::vector<std::string> warnings = Plugins::MissingStateWarnings(all);
    ASSERT_EQ(warnings.size(), 1u);
    EXPECT_TRUE(Contains(warnings[0], "native plugin 'c' registers no state callbacks")) << warnings[0];
}

TEST_F(PluginStateTest, ASaveIsReadBackByTheLoad)
{
    StatefulPeer first;
    StatefulPeer second;
    first.Step(5);
    first.Step(-9);
    std::vector<std::byte> bytes{std::byte{1}};
    ASSERT_TRUE(Plugins::SaveState(first.plugin, bytes).has_value());
    EXPECT_EQ(bytes.size(), N2_STATEFUL_BYTES) << "the old content is replaced";
    ASSERT_TRUE(Plugins::LoadState(second.plugin, bytes).has_value());
    EXPECT_EQ(second.instance.total, 5 * 31 - 9);
    EXPECT_EQ(second.instance.steps, 2u);
    const auto firstHash = Plugins::HashState(first.plugin);
    const auto secondHash = Plugins::HashState(second.plugin);
    ASSERT_TRUE(firstHash.has_value() && secondHash.has_value());
    EXPECT_EQ(*firstHash, *secondHash);
    second.Step(1);
    EXPECT_NE(*Plugins::HashState(second.plugin), *firstHash);

    const auto shortLoad = Plugins::LoadState(second.plugin, std::span<const std::byte>(bytes).first(3));
    ASSERT_FALSE(shortLoad.has_value());
    EXPECT_EQ(shortLoad.error(), "native plugin 'n2stateful': its load callback failed: the state is not 16 bytes");
}

TEST_F(PluginStateTest, ASaveIsBoundedWhateverTheCallbackReturns)
{
    std::vector<std::byte> bytes;
    std::uint64_t size = Plugins::MaxStateBytes;
    Plugin plugin = Handmade(&SaveMany);
    plugin.state->user = &size;
    ASSERT_TRUE(Plugins::SaveState(plugin, bytes).has_value());
    EXPECT_EQ(bytes.size(), Plugins::MaxStateBytes) << "the limit itself fits";

    size = Plugins::MaxStateBytes + 1;
    const auto over = Plugins::SaveState(plugin, bytes);
    ASSERT_FALSE(over.has_value());
    EXPECT_TRUE(Contains(over.error(), "native plugin 'handmade': its save failed: it wrote more than")) << over.error();
    EXPECT_LE(bytes.size(), Plugins::MaxStateBytes);
    // A caller's smaller limit counts, a larger one does not
    size = 100;
    EXPECT_FALSE(Plugins::SaveState(plugin, bytes, 99).has_value());
    EXPECT_TRUE(Plugins::SaveState(plugin, bytes, 100).has_value());
    size = Plugins::MaxStateBytes + 1;
    EXPECT_FALSE(Plugins::SaveState(plugin, bytes, Plugins::MaxStateBytes * 4).has_value());

    const auto fromNull = Plugins::SaveState(Handmade(&SaveFromNull), bytes);
    ASSERT_FALSE(fromNull.has_value());
    EXPECT_TRUE(Contains(fromNull.error(), "null pointer")) << fromNull.error();

    const auto huge = Plugins::SaveState(Handmade(&SaveHuge), bytes);
    ASSERT_FALSE(huge.has_value());
    EXPECT_TRUE(Contains(huge.error(), "it wrote more than")) << "the refused write is the cause: " << huge.error();
}

TEST_F(PluginStateTest, FailuresNameThePluginAndHoldItsMessage)
{
    std::vector<std::byte> bytes;
    const auto save = Plugins::SaveState(Handmade(&SaveFails), bytes);
    ASSERT_FALSE(save.has_value());
    EXPECT_EQ(save.error(), "native plugin 'handmade': its save callback failed: the disk is on fire");

    const auto load = Plugins::LoadState(Handmade(&SaveNothing, &LoadFillsTheMessage), bytes);
    ASSERT_FALSE(load.has_value());
    EXPECT_EQ(load.error(), "native plugin 'handmade': its load callback failed: " +
                                std::string(N2_PLUGIN_ERROR_CAPACITY - 1, 'x'));

    const auto hash = Plugins::HashState(Handmade(&SaveNothing, &LoadNothing, &HashFails));
    ASSERT_FALSE(hash.has_value());
    EXPECT_EQ(hash.error(), "native plugin 'handmade': its hash callback failed: no reason given");

    Plugin without;
    without.name = "without";
    EXPECT_FALSE(Plugins::SaveState(without, bytes).has_value());
    EXPECT_FALSE(Plugins::LoadState(without, bytes).has_value());
    EXPECT_FALSE(Plugins::HashState(without).has_value());
}
