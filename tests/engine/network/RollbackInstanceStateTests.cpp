// A native plugin component's instance state under rollback (issue #546; docs/netcode.html#component-state): the
// save_instance, load_instance and hash_instance callbacks put what create_instance made in rollback snapshots (format
// 5), the state hash and the bytes a late joiner receives. The plugin is defined here, linked in, so this runs on every
// leg (web included). The game is RollbackTestSupport.hpp's Arena, whose avatars and shots carry a Counter whose
// number stream is only in its instance; each tick folds it into a replicated score, so an instance a rollback did not
// put back runs another game.

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <n2plugin.h>

#include "../plugins/StatefulPluginSupport.hpp"
#include "RollbackTestSupport.hpp"
#include "engine/Logger.hpp"
#include "engine/ecs/BuiltIn.hpp"
#include "engine/ecs/Entities.hpp"
#include "engine/network/LockstepProtocol.hpp"
#include "engine/network/RollbackRuntime.hpp"
#include "engine/network/StateHash.hpp"
#include "engine/network/n2net/HashTree.hpp"
#include "engine/plugins/PluginComponent.hpp"
#include "engine/plugins/PluginComponentType.hpp"
#include "engine/plugins/PluginRegistry.hpp"
#include "engine/plugins/PluginState.hpp"
#include "engine/prefabs/PrefabManager.hpp"
#include "engine/serialization/ComponentRegistry.hpp"

using namespace N2Engine;
using namespace N2Engine::Network;
using namespace N2Engine::Network::Testing;
using namespace N2Engine::Network::Testing::Rollback;
using Plugins::PluginComponent;
using Plugins::PluginRegistry;
using Plugins::Testing::ForgetOnExit;

namespace
{
    // ----- the test plugin "n2inst" -----

    constexpr const char *kPluginName = "n2inst";
    constexpr const char *kCounterType = "n2inst.Counter";

    /// What a Counter keeps between calls: a number stream (an LCG) and how often it stepped
    struct Counter
    {
        std::uint64_t value = 0;
        std::uint64_t steps = 0;
    };

    constexpr std::uint64_t kCounterBytes = 16;

    /// Switches a test sets: the next callbacks of the kind fail, write more, or the instance is not made
    bool g_failSave = false;
    bool g_failLoad = false;
    bool g_failHash = false;
    bool g_noInstance = false;
    std::uint64_t g_extraBytes = 0;

    void ResetSwitches()
    {
        g_failSave = g_failLoad = g_failHash = g_noInstance = false;
        g_extraBytes = 0;
    }

    int Fail(char *error, const std::uint32_t capacity, const char *message)
    {
        std::snprintf(error, capacity, "%s", message);
        return 1;
    }

    void *CounterCreate(void *)
    {
        if (g_noInstance)
        {
            return nullptr;
        }
        return new Counter{0x2545F4914F6CDD1Dull, 0};
    }

    void CounterFree(void *instance, void *) { delete static_cast<Counter *>(instance); }

    int CounterStep(void *instance, const n2_component_call *, char *, std::uint32_t)
    {
        Counter &counter = *static_cast<Counter *>(instance);
        counter.value = counter.value * 6364136223846793005ull + 1442695040888963407ull;
        ++counter.steps;
        return 0;
    }

    void Put(unsigned char *out, const std::uint64_t value)
    {
        for (int i = 0; i < 8; ++i)
        {
            out[i] = static_cast<unsigned char>((value >> (8 * i)) & 0xFFu);
        }
    }

    std::uint64_t Get(const unsigned char *bytes)
    {
        std::uint64_t value = 0;
        for (int i = 0; i < 8; ++i)
        {
            value |= static_cast<std::uint64_t>(bytes[i]) << (8 * i);
        }
        return value;
    }

    int CounterSave(void *instance, void *, const n2_state_write_function write, void *writer, char *error,
                    const std::uint32_t capacity)
    {
        if (g_failSave)
        {
            return Fail(error, capacity, "asked to fail the save");
        }
        const Counter &counter = *static_cast<const Counter *>(instance);
        unsigned char bytes[kCounterBytes];
        Put(bytes, counter.value);
        Put(bytes + 8, counter.steps);
        if (write(writer, bytes, sizeof(bytes)) != 0)
        {
            return Fail(error, capacity, "the engine refused the state");
        }
        if (g_extraBytes > 0)
        {
            static std::vector<unsigned char> zeros;
            zeros.resize(static_cast<std::size_t>(g_extraBytes));
            if (write(writer, zeros.data(), g_extraBytes) != 0)
            {
                return Fail(error, capacity, "the engine refused the extra bytes");
            }
        }
        return 0;
    }

    int CounterLoad(void *instance, void *, const void *data, const std::uint64_t size, char *error,
                    const std::uint32_t capacity)
    {
        if (g_failLoad)
        {
            return Fail(error, capacity, "asked to fail the load");
        }
        if (data == nullptr || size < kCounterBytes)
        {
            return Fail(error, capacity, "the state is shorter than 16 bytes");
        }
        Counter &counter = *static_cast<Counter *>(instance);
        counter.value = Get(static_cast<const unsigned char *>(data));
        counter.steps = Get(static_cast<const unsigned char *>(data) + 8);
        return 0;
    }

    int CounterHash(void *instance, void *, std::uint64_t *hash, char *error, const std::uint32_t capacity)
    {
        if (g_failHash)
        {
            return Fail(error, capacity, "asked to fail the hash");
        }
        const Counter &counter = *static_cast<const Counter *>(instance);
        *hash = counter.value ^ (counter.steps * 0x9E3779B97F4A7C15ull);
        return 0;
    }

    n2_component Describe(const char *name)
    {
        n2_component component{};
        component.struct_size = static_cast<std::uint32_t>(sizeof(component));
        component.field_size = static_cast<std::uint32_t>(sizeof(n2_field));
        component.name = name;
        component.create_instance = &CounterCreate;
        component.free_instance = &CounterFree;
        component.on_fixed_update = &CounterStep;
        return component;
    }

    /// Counter (save, load and hash), Bare (save and load: the engine hashes the bytes) and Plain (an instance with no
    /// callbacks for its state). Needs N2_FEATURE_COMPONENT_STATE, as a plugin that cannot do without it should.
    int InstanceEntry(N2_PLUGIN_ENTRY_PARAMETERS)
    {
        if (host->struct_size < offsetof(n2_host, engine_features) + sizeof(host->engine_features) ||
            (host->engine_features & N2_FEATURE_COMPONENT_STATE) == 0)
        {
            return Fail(error, error_capacity, "needs an engine that snapshots component instances");
        }
        info->abi = N2_PLUGIN_ABI;
        info->name = kPluginName;
        info->version = "1.0";
        n2_component counter = Describe("Counter");
        counter.save_instance = &CounterSave;
        counter.load_instance = &CounterLoad;
        counter.hash_instance = &CounterHash;
        n2_component bare = Describe("Bare");
        bare.save_instance = &CounterSave;
        bare.load_instance = &CounterLoad;
        const n2_component plain = Describe("Plain");
        if (host->register_component(host->context, &counter) != 0 ||
            host->register_component(host->context, &bare) != 0 || host->register_component(host->context, &plain) != 0)
        {
            return Fail(error, error_capacity, "a component could not be registered");
        }
        return 0;
    }

    // ----- the game -----

    constexpr std::uint32_t kDelay = 2;

    N2Net::TickInputs InputsFor(const InputLayout &layout, const std::uint32_t slots, const std::uint32_t tick)
    {
        N2Net::TickInputs inputs;
        inputs.tick = tick;
        for (std::uint32_t slot = 0; slot < slots; ++slot)
        {
            inputs.inputs[slot] = tick < kDelay ? N2Net::LockstepInput::FromBytes(layout.NeutralPayload()).value()
                                                : ScriptedInput(layout, slot, tick);
        }
        return inputs;
    }

    PluginComponent *AddPlugin(GameObject &object, const std::string &typeName)
    {
        return dynamic_cast<PluginComponent *>(object.AddComponent(ComponentRegistry::Instance().Create(typeName, object)));
    }

    /// The Counter on an object's root, or null
    PluginComponent *CounterOf(GameObject &object, const std::string_view typeName = kCounterType)
    {
        for (const std::unique_ptr<Component> &component : object.GetAllComponents())
        {
            auto *const plugin = dynamic_cast<PluginComponent *>(component.get());
            if (plugin != nullptr && plugin->GetTypeName() == typeName)
            {
                return plugin;
            }
        }
        return nullptr;
    }

    Counter *InstanceOf(GameObject &object)
    {
        PluginComponent *const plugin = CounterOf(object);
        return plugin != nullptr ? static_cast<Counter *>(plugin->GetInstance()) : nullptr;
    }

    /// The prefab the Arena spawns (kShotPrefab) with a Counter beside its Shot, for this object's life
    class CounterShotPrefab
    {
    public:
        CounterShotPrefab()
        {
            RegisterTestComponents();
            const GameObject::Ptr root = GameObject::Create("CounterShotPrefab");
            root->AddComponent<NetworkObject>();
            root->AddComponent<Shot>();
            EXPECT_NE(AddPlugin(*root, kCounterType), nullptr);
            EXPECT_TRUE(PrefabManager::RegisterPrefab(kShotPrefab, root));
        }
        ~CounterShotPrefab() { PrefabManager::UnregisterPrefab(kShotPrefab); }
        CounterShotPrefab(const CounterShotPrefab &) = delete;
        CounterShotPrefab &operator=(const CounterShotPrefab &) = delete;
    };

    /// An Arena whose avatars carry a Counter (of `type`). Each tick every Counter steps, and the first avatar's score
    /// takes something of every Counter's value.
    struct Game
    {
        explicit Game(const InputLayout &layout, const std::uint32_t slots = 2, const char *type = kCounterType)
            : arena(slots, layout)
        {
            arena.events = &events;
            arena.rollback.SetStatePlugins({});
            for (const auto &entry : arena.world.Objects())
            {
                EXPECT_NE(AddPlugin(entry.second->GetGameObject(), type), nullptr);
            }
            arena.scene->ProcessAttachQueue();
        }

        [[nodiscard]] bool Run(const std::uint32_t from, const std::uint32_t to)
        {
            for (std::uint32_t tick = from; tick < to; ++tick)
            {
                if (!Step(tick))
                {
                    return false;
                }
            }
            return true;
        }

        [[nodiscard]] bool Step(const std::uint32_t tick)
        {
            if (!arena.Step(InputsFor(arena.layout, arena.slots, tick)))
            {
                return false;
            }
            std::uint64_t mixed = 0;
            for (const auto &entry : arena.world.Objects())
            {
                for (const std::unique_ptr<Component> &component : entry.second->GetGameObject().GetAllComponents())
                {
                    auto *const plugin = dynamic_cast<PluginComponent *>(component.get());
                    if (plugin != nullptr && plugin->GetInstance() != nullptr)
                    {
                        plugin->OnFixedUpdate();
                        mixed = mixed * 31 + static_cast<Counter *>(plugin->GetInstance())->value % 1000;
                    }
                }
            }
            NetworkObject *const first = arena.world.Find(NetworkId{1});
            if (first == nullptr)
            {
                return false;
            }
            first->GetGameObject().GetComponent<Avatar>()->score += static_cast<int>(mixed % 7u);
            return true;
        }

        /// Every object's Counter as "id:value/steps", ascending by id
        [[nodiscard]] std::string Counters()
        {
            std::string text;
            for (const auto &entry : arena.world.Objects())
            {
                if (const Counter *const counter = InstanceOf(entry.second->GetGameObject()); counter != nullptr)
                {
                    text += std::to_string(entry.first) + ":" + std::to_string(counter->value) + "/" +
                            std::to_string(counter->steps) + " ";
                }
            }
            return text;
        }

        [[nodiscard]] N2Net::HashTree Tree(const std::uint32_t tick = 0)
        {
            auto tree = BuildStateHashTree(arena.world, arena.rollback.Layouts(), tick, nullptr, arena.rollback.StatePlugins());
            EXPECT_TRUE(tree.has_value());
            return tree.value_or(N2Net::HashTree());
        }

        Arena arena;
        RollbackEventQueue events;
    };

    struct LogLines
    {
        LogLines()
        {
            id = Logger::logEvent += [this](const std::string_view message, Logger::LogLevel)
            { lines.emplace_back(message); };
        }
        ~LogLines() { Logger::logEvent -= id; }
        LogLines(const LogLines &) = delete;
        LogLines &operator=(const LogLines &) = delete;

        [[nodiscard]] std::size_t Count(const std::string_view part) const
        {
            return static_cast<std::size_t>(std::ranges::count_if(
                lines, [part](const std::string &line) { return line.find(part) != std::string::npos; }));
        }

        std::vector<std::string> lines;
        std::size_t id = 0;
    };

    bool Contains(const std::string &text, const std::string_view part) { return text.find(part) != std::string::npos; }

    /// The plugin registered for the test and taken out again at its end (a plugin with component state left registered
    /// would make every later session list it)
    class RollbackInstanceStateTest : public ::testing::Test
    {
    protected:
        void SetUp() override
        {
            ResetSwitches();
            const auto loaded = PluginRegistry::Instance().Register(&InstanceEntry, kPluginName);
            ASSERT_TRUE(loaded.has_value()) << loaded.error();
            plugin = *loaded;
        }

        void TearDown() override { ResetSwitches(); }

        ForgetOnExit forget{kPluginName};
        const Plugins::Plugin *plugin = nullptr;
    };

    // ----- a fake host table, as an older engine would offer -----

    std::vector<std::string> g_registered;

    n2_host FakeHost(const std::uint32_t structSize, const std::uint64_t features)
    {
        n2_host host{};
        host.struct_size = structSize;
        host.abi = N2_PLUGIN_ABI;
        host.log = [](void *, std::int32_t, const char *) {};
        host.register_function = [](void *, const char *, n2_function, void *) { return 0; };
        host.register_component = [](void *, const n2_component *component)
        {
            g_registered.emplace_back(component->name);
            return 0;
        };
        host.register_state = [](void *, const n2_state_hooks *) { return 0; };
        host.engine_features = features;
        return host;
    }
}

// ===== Registration =====

TEST_F(RollbackInstanceStateTest, TheEngineOffersTheFeatureAndTheTypesSayWhichHaveInstanceState)
{
    ASSERT_NE(plugin, nullptr);
    EXPECT_TRUE(plugin->HasComponentState());
    EXPECT_FALSE(plugin->state.has_value()) << "no state of its own";
    EXPECT_TRUE(plugin->IsStateful());
    ASSERT_EQ(plugin->components.size(), 3u);
    EXPECT_TRUE(plugin->components[0].HasInstanceState());
    EXPECT_TRUE(plugin->components[1].HasInstanceState());
    EXPECT_FALSE(plugin->components[2].HasInstanceState());
    EXPECT_TRUE(PluginRegistry::Instance().HasComponentState());
    // Its own state is not in snapshots (it has none), but peers must run it alike
    const Plugins::Plugin *const listed[] = {plugin};
    EXPECT_TRUE(Plugins::StatefulPlugins(listed).empty());
    EXPECT_EQ(ToPluginVersions(listed), (std::vector<PluginVersion>{{"n2inst", "1.0"}}));
}

TEST_F(RollbackInstanceStateTest, APluginThatNeedsTheFeatureRefusesAnEngineWithoutIt)
{
    char error[N2_PLUGIN_ERROR_CAPACITY] = {};
    n2_plugin_info info{};
    info.struct_size = sizeof(n2_plugin_info);
    g_registered.clear();
    // The bit is past the table: not read
    n2_host older = FakeHost(static_cast<std::uint32_t>(offsetof(n2_host, engine_features)), N2_FEATURE_COMPONENT_STATE);
    EXPECT_NE(InstanceEntry(&older, &info, error, sizeof(error)), 0);
    EXPECT_STREQ(error, "needs an engine that snapshots component instances");
    n2_host without = FakeHost(sizeof(n2_host), N2_FEATURE_WORLD | N2_FEATURE_EVENTS | N2_FEATURE_FIELDS);
    EXPECT_NE(InstanceEntry(&without, &info, error, sizeof(error)), 0);
    EXPECT_TRUE(g_registered.empty());
}

TEST(RollbackInstanceStateRegistrationTest, SaveAndLoadComeTogetherHashOnlyWithThemAndAllNeedAnInstance)
{
    const auto read = [](const n2_component &component)
    {
        const auto type = Plugins::ReadPluginComponentType(&component);
        return type.has_value() ? std::string("(read)") : type.error();
    };
    n2_component all = Describe("All");
    all.save_instance = &CounterSave;
    all.load_instance = &CounterLoad;
    all.hash_instance = &CounterHash;
    EXPECT_EQ(read(all), "(read)");
    n2_component noHash = all;
    noHash.hash_instance = nullptr;
    EXPECT_EQ(read(noHash), "(read)") << "the hash is optional";
    EXPECT_EQ(read(Describe("None")), "(read)");

    n2_component saveOnly = Describe("SaveOnly");
    saveOnly.save_instance = &CounterSave;
    EXPECT_TRUE(Contains(read(saveOnly), "save_instance and load_instance come together"));
    n2_component loadOnly = Describe("LoadOnly");
    loadOnly.load_instance = &CounterLoad;
    EXPECT_TRUE(Contains(read(loadOnly), "save_instance and load_instance come together"));
    n2_component hashOnly = Describe("HashOnly");
    hashOnly.hash_instance = &CounterHash;
    EXPECT_TRUE(Contains(read(hashOnly), "hash_instance needs save_instance and load_instance"));
    n2_component noInstance = all;
    noInstance.name = "NoInstance";
    noInstance.create_instance = nullptr;
    noInstance.free_instance = nullptr;
    EXPECT_TRUE(Contains(read(noInstance), "need create_instance"));
}

TEST(RollbackInstanceStateRegistrationTest, AStructSizeThatCoversTheCallbacksOnlyInPartIsRefused)
{
    n2_component all = Describe("Part");
    all.save_instance = &CounterSave;
    all.load_instance = &CounterLoad;
    all.hash_instance = &CounterHash;
    // An older header's description ends before them: read as a type without them
    n2_component older = all;
    older.struct_size = static_cast<std::uint32_t>(offsetof(n2_component, save_instance));
    const auto type = Plugins::ReadPluginComponentType(&older);
    ASSERT_TRUE(type.has_value()) << type.error();
    EXPECT_FALSE(type->HasInstanceState());
    for (const std::size_t size : {offsetof(n2_component, save_instance) + 4, offsetof(n2_component, load_instance),
                                   offsetof(n2_component, hash_instance),
                                   offsetof(n2_component, hash_instance) + sizeof(void *) - 1})
    {
        n2_component part = all;
        part.struct_size = static_cast<std::uint32_t>(size);
        const auto refused = Plugins::ReadPluginComponentType(&part);
        ASSERT_FALSE(refused.has_value()) << size;
        EXPECT_TRUE(Contains(refused.error(), "only in part")) << refused.error();
    }
}

// ===== Save, restore, resimulate =====

TEST_F(RollbackInstanceStateTest, ARestorePutsTheInstancesBackOnSceneAndSpawnedObjectsAndTheRunRepeats)
{
    CounterShotPrefab prefab;
    const InputLayout layout = MakeLayout();
    Game game(layout);
    ASSERT_TRUE(game.Run(0, 38));
    WorldSnapshot snapshot;
    ASSERT_TRUE(game.arena.rollback.Save(38, snapshot)) << game.arena.rollback.LastError();
    const std::string countersAt38 = game.Counters();
    const std::uint64_t rootAt38 = game.Tree().Root();
    ASSERT_GT(game.arena.world.Count(), 2u) << "shots are alive at the snapshot (one fired at tick 36)";
    std::size_t states = 0;
    for (const WorldSnapshot::Object &object : snapshot.objects)
    {
        ASSERT_EQ(object.instanceStates.size(), 1u) << "net object " << object.id;
        EXPECT_EQ(object.instanceStates[0].size, kCounterBytes);
        states += object.instanceStates.size();
    }
    EXPECT_EQ(snapshot.instanceBytes.size(), states * kCounterBytes) << "one buffer for all of them";

    ASSERT_TRUE(game.Run(38, 70));
    const std::string dumpAt70 = game.arena.Dump();
    const std::string countersAt70 = game.Counters();
    const std::uint64_t rootAt70 = game.Tree(70).Root();
    ASSERT_NE(game.Counters(), countersAt38);

    const auto restored = game.arena.rollback.Restore(snapshot);
    ASSERT_TRUE(restored.has_value()) << restored.error();
    EXPECT_EQ(game.Counters(), countersAt38);
    EXPECT_EQ(game.Tree().Root(), rootAt38);

    // The resimulation spawns the same shots again: from the pool, each Counter back to how a fresh one starts
    ASSERT_TRUE(game.Run(38, 70));
    EXPECT_GT(game.arena.rollback.Stats().spawnsPooled, 0u);
    EXPECT_EQ(game.Counters(), countersAt70);
    EXPECT_EQ(game.arena.Dump(), dumpAt70);
    EXPECT_EQ(game.Tree(70).Root(), rootAt70);

    // And a run that never rolled back is the same game
    Game straight(layout);
    ASSERT_TRUE(straight.Run(0, 70));
    EXPECT_EQ(straight.Counters(), countersAt70);
    EXPECT_EQ(straight.Tree(70).Root(), rootAt70);
}

TEST_F(RollbackInstanceStateTest, ASnapshotSavedBeforeAnInstanceExistedPutsItBackToItsFreshState)
{
    ShotPrefab prefab; // the shots carry no Counter
    const InputLayout layout = MakeLayout();
    Game game(layout);
    ASSERT_TRUE(game.Run(0, 5));
    // A Counter added after the snapshot: the snapshot holds nothing for it
    WorldSnapshot snapshot;
    ASSERT_TRUE(game.arena.rollback.Save(5, snapshot));
    GameObject &avatar = game.arena.world.Find(NetworkId{1})->GetGameObject();
    PluginComponent *const late = AddPlugin(avatar, "n2inst.Bare");
    ASSERT_NE(late, nullptr);
    game.arena.scene->ProcessAttachQueue();
    ASSERT_NE(late->GetInstance(), nullptr);
    auto *const counter = static_cast<Counter *>(late->GetInstance());
    const Counter fresh = *counter;
    counter->value = 99;
    counter->steps = 7;
    // Its object's layout did not change (it has no replicated field), so the restore is allowed
    const auto restored = game.arena.rollback.Restore(snapshot);
    ASSERT_TRUE(restored.has_value()) << restored.error();
    EXPECT_EQ(counter->value, fresh.value);
    EXPECT_EQ(counter->steps, fresh.steps);
}

// ===== The state hash =====

TEST_F(RollbackInstanceStateTest, TheHashHasALeafPerInstanceAndADifferenceInOneAloneIsNamed)
{
    CounterShotPrefab prefab;
    const InputLayout layout = MakeLayout();
    Game first(layout);
    Game second(layout);
    ASSERT_TRUE(first.Run(0, 20));
    ASSERT_TRUE(second.Run(0, 20));
    N2Net::HashTree local = first.Tree(20);
    ASSERT_EQ(local.Root(), second.Tree(20).Root());

    // Only the second avatar's instance changes: nothing replicated does
    static_cast<Counter *>(CounterOf(second.arena.world.Find(NetworkId{2})->GetGameObject())->GetInstance())->steps += 1;
    N2Net::HashTree remote = second.Tree(20);
    ASSERT_NE(local.Root(), remote.Root());
    const N2Net::Divergence divergence = N2Net::Bisect(local, remote);
    EXPECT_EQ(divergence.kind, N2Net::Divergence::Kind::FieldDiffers);
    EXPECT_EQ(divergence.objectId, 2u);
    EXPECT_EQ(divergence.fieldId, kInstanceStateFieldId);
    EXPECT_EQ(DescribeHashedField(first.arena.world, first.arena.rollback.Layouts(), divergence.objectId,
                                  divergence.fieldId, first.arena.rollback.StatePlugins()),
              "<instance n2inst.Counter>");
}

TEST_F(RollbackInstanceStateTest, WithoutAHashCallbackTheEngineHashesTheSavedBytes)
{
    ShotPrefab prefab; // the shots carry no Counter
    const InputLayout layout = MakeLayout();
    Game game(layout, 2, "n2inst.Bare");
    ASSERT_TRUE(game.Run(0, 10));
    const std::uint64_t before = game.Tree().Root();
    PluginComponent *const bare = CounterOf(game.arena.world.Find(NetworkId{1})->GetGameObject(), "n2inst.Bare");
    ASSERT_NE(bare, nullptr);
    auto *const state = static_cast<Counter *>(bare->GetInstance());
    state->value += 1;
    EXPECT_NE(game.Tree().Root(), before);
    state->value -= 1;
    EXPECT_EQ(game.Tree().Root(), before);
}

TEST_F(RollbackInstanceStateTest, AFailedHashIsLoggedOnceAndTheTreeDiffersFromAWorkingPeers)
{
    ShotPrefab prefab; // the shots carry no Counter
    const InputLayout layout = MakeLayout();
    Game game(layout);
    ASSERT_TRUE(game.Run(0, 5));
    const std::uint64_t working = game.Tree().Root();
    const LogLines log;
    g_failHash = true;
    const std::uint64_t failing = game.Tree().Root();
    (void)game.Tree();
    EXPECT_NE(failing, working);
    EXPECT_EQ(log.Count("asked to fail the hash"), 1u) << "once per type, not per instance or per tree";
}

// ===== The serialised snapshot and a late joiner =====

TEST_F(RollbackInstanceStateTest, TheSerialisedSnapshotCarriesTheInstancesAndALateJoinerRunsOnInStep)
{
    CounterShotPrefab prefab;
    const InputLayout layout = MakeLayout();
    Game first(layout);
    ASSERT_TRUE(first.Run(0, 47));
    WorldSnapshot snapshot;
    ASSERT_TRUE(first.arena.rollback.Save(47, snapshot));
    const std::vector<std::uint8_t> bytes = SerializeWorldSnapshot(snapshot);
    EXPECT_EQ(bytes[4], 5u) << "the format";
    const auto decoded = DeserializeWorldSnapshot(bytes);
    ASSERT_TRUE(decoded.has_value()) << decoded.error();
    ASSERT_EQ(decoded->objects.size(), snapshot.objects.size());
    for (std::size_t i = 0; i < snapshot.objects.size(); ++i)
    {
        EXPECT_EQ(decoded->objects[i].instanceStates, snapshot.objects[i].instanceStates);
    }
    EXPECT_TRUE(decoded->instanceBytes == snapshot.instanceBytes);
    EXPECT_EQ(SerializeWorldSnapshot(*decoded), bytes) << "the form is canonical";

    Game joiner(layout);
    const auto joined = joiner.arena.rollback.RestoreForJoin(*decoded);
    ASSERT_TRUE(joined.has_value()) << joined.error();
    EXPECT_EQ(joiner.Counters(), first.Counters());
    EXPECT_EQ(joiner.Tree(47).Root(), first.Tree(47).Root());
    for (std::uint32_t tick = 47; tick < 90; ++tick)
    {
        ASSERT_TRUE(first.Step(tick));
        ASSERT_TRUE(joiner.Step(tick));
        ASSERT_EQ(joiner.Tree(tick + 1).Root(), first.Tree(tick + 1).Root()) << "tick " << tick;
    }
    EXPECT_EQ(joiner.arena.Dump(), first.arena.Dump());
    EXPECT_EQ(joiner.Counters(), first.Counters());
}

TEST_F(RollbackInstanceStateTest, TheDecoderBoundsEveryInstanceState)
{
    WorldSnapshot snapshot;
    WorldSnapshot::Object object;
    object.id = 1;
    snapshot.objects.push_back(object);
    const auto decode = [&snapshot]
    {
        const auto decoded = DeserializeWorldSnapshot(SerializeWorldSnapshot(snapshot));
        return decoded.has_value() ? std::string("(decoded)") : decoded.error();
    };
    snapshot.instanceBytes.assign(Plugins::MaxInstanceStateBytes, std::byte{1});
    snapshot.objects[0].instanceStates = {{0, 0, static_cast<std::uint32_t>(Plugins::MaxInstanceStateBytes)}};
    EXPECT_EQ(decode(), "(decoded)");

    snapshot.instanceBytes.assign(Plugins::MaxInstanceStateBytes + 1, std::byte{1});
    snapshot.objects[0].instanceStates = {{0, 0, static_cast<std::uint32_t>(Plugins::MaxInstanceStateBytes + 1)}};
    EXPECT_TRUE(Contains(decode(), "larger than one may be")) << decode();

    // Two of the most, and the plugins' own state on top: past the room for all of them
    snapshot.instanceBytes.assign(2 * Plugins::MaxInstanceStateBytes, std::byte{1});
    const auto most = static_cast<std::uint32_t>(Plugins::MaxInstanceStateBytes);
    snapshot.objects[0].instanceStates = {{0, 0, most}, {1, most, most}};
    EXPECT_EQ(decode(), "(decoded)");
    snapshot.plugins.push_back(WorldSnapshot::PluginState{"a", "1", std::vector<std::byte>(1, std::byte{2})});
    EXPECT_TRUE(Contains(decode(), "room left for all of them")) << decode();
    snapshot.plugins.clear();

    snapshot.objects[0].instanceStates = {{1, 0, 1}, {1, 1, 1}};
    EXPECT_TRUE(Contains(decode(), "not in component order")) << decode();
}

// ===== Limits and failures =====

TEST_F(RollbackInstanceStateTest, AnInstanceSaveOverItsLimitFailsTheSaveAndNamesTheComponent)
{
    ShotPrefab prefab; // the shots carry no Counter
    const InputLayout layout = MakeLayout();
    Game game(layout);
    ASSERT_TRUE(game.Run(0, 3));
    g_extraBytes = Plugins::MaxInstanceStateBytes - kCounterBytes;
    WorldSnapshot snapshot;
    ASSERT_TRUE(game.arena.rollback.Save(3, snapshot)) << "exactly the limit: " << game.arena.rollback.LastError();
    g_extraBytes += 1;
    const LogLines log;
    EXPECT_FALSE(game.arena.rollback.Save(3, snapshot));
    const std::string &error = game.arena.rollback.LastError();
    EXPECT_TRUE(Contains(error, "plugin component 'n2inst.Counter'")) << error;
    EXPECT_TRUE(Contains(error, "at most 4194304 for one component instance")) << error;
    EXPECT_EQ(log.Count("Rollback snapshot:"), 1u);
}

TEST_F(RollbackInstanceStateTest, InstancesOverTheSnapshotsTotalFailTheSave)
{
    ShotPrefab prefab; // the shots carry no Counter
    const InputLayout layout = MakeLayout();
    Game game(layout, 3);
    ASSERT_TRUE(game.Run(0, 3));
    g_extraBytes = 3u * 1024u * 1024u; // three of them: 9 MiB, over the 8 MiB of a snapshot
    WorldSnapshot snapshot;
    const LogLines log;
    EXPECT_FALSE(game.arena.rollback.Save(3, snapshot));
    const std::string &error = game.arena.rollback.LastError();
    EXPECT_TRUE(Contains(error, "net object 3")) << error;
    EXPECT_TRUE(Contains(error, "for all plugins and component instances together")) << error;
}

TEST_F(RollbackInstanceStateTest, ASnapshotWithLargeInstanceStatesIsWarnedAboutOnce)
{
    ShotPrefab prefab; // the shots carry no Counter
    const InputLayout layout = MakeLayout();
    Game game(layout);
    ASSERT_TRUE(game.Run(0, 3));
    g_extraBytes = Plugins::InstanceStateWarnBytes / 2;
    const LogLines log;
    WorldSnapshot snapshot;
    ASSERT_TRUE(game.arena.rollback.Save(3, snapshot));
    ASSERT_TRUE(game.arena.rollback.Save(3, snapshot));
    EXPECT_EQ(log.Count("instance states take"), 1u);
}

// Issue #563: entities are not in a snapshot yet, and the log says so when there are any
TEST_F(RollbackInstanceStateTest, ASceneWithEntitiesIsWarnedAboutOnce)
{
    ShotPrefab prefab;
    const InputLayout layout = MakeLayout();
    Game game(layout);
    WorldSnapshot snapshot;
    const LogLines log;
    ECS::Entities &entities = game.arena.scene->GetOrCreateEntities();
    ASSERT_TRUE(game.arena.rollback.Save(3, snapshot));
    EXPECT_EQ(log.Count("the scene has entities"), 0u) << "none in the store yet";
    entities.Create(ECS::EntityTemplate().With<ECS::Position>());
    ASSERT_TRUE(game.arena.rollback.Save(3, snapshot));
    ASSERT_TRUE(game.arena.rollback.Save(3, snapshot));
    EXPECT_EQ(log.Count("the scene has entities"), 1u);
}

TEST_F(RollbackInstanceStateTest, AFailedSaveOrLoadFailsTheSnapshotOrTheRestore)
{
    ShotPrefab prefab; // the shots carry no Counter
    const InputLayout layout = MakeLayout();
    Game game(layout);
    ASSERT_TRUE(game.Run(0, 5));
    WorldSnapshot snapshot;
    g_failSave = true;
    EXPECT_FALSE(game.arena.rollback.Save(5, snapshot));
    EXPECT_TRUE(Contains(game.arena.rollback.LastError(), "asked to fail the save"));
    g_failSave = false;
    ASSERT_TRUE(game.arena.rollback.Save(5, snapshot));

    g_failLoad = true;
    const auto restored = game.arena.rollback.Restore(snapshot);
    ASSERT_FALSE(restored.has_value());
    EXPECT_TRUE(Contains(restored.error(), "plugin component 'n2inst.Counter': its load_instance callback failed: asked "
                                           "to fail the load"))
        << restored.error();
}

TEST_F(RollbackInstanceStateTest, BytesForAComponentWithNoInstanceAreRefusedBeforeAnythingChanges)
{
    ShotPrefab prefab; // the shots carry no Counter
    const InputLayout layout = MakeLayout();
    Game first(layout);
    ASSERT_TRUE(first.Run(0, 5));
    WorldSnapshot snapshot;
    ASSERT_TRUE(first.arena.rollback.Save(5, snapshot));

    g_noInstance = true; // this peer's create_instance makes none
    Game second(layout);
    g_noInstance = false;
    ASSERT_EQ(InstanceOf(second.arena.world.Find(NetworkId{1})->GetGameObject()), nullptr);
    const std::string before = second.arena.Dump();
    const auto restored = second.arena.rollback.Restore(snapshot);
    ASSERT_FALSE(restored.has_value());
    EXPECT_TRUE(Contains(restored.error(), "which has no instance here")) << restored.error();
    EXPECT_EQ(second.arena.Dump(), before);
    const auto joined = second.arena.rollback.RestoreForJoin(snapshot);
    ASSERT_FALSE(joined.has_value());
    EXPECT_TRUE(Contains(joined.error(), "which has no instance here")) << joined.error();
}

// ===== The handshake and the session warning =====

TEST_F(RollbackInstanceStateTest, APeerWhosePluginIsAnotherVersionIsAMismatchAtTheJoin)
{
    const InputLayout layout = MakeLayout();
    Game game(layout);
    const std::vector<PluginVersion> session = ToPluginVersions(game.arena.rollback.HandshakePlugins());
    ASSERT_NE(std::ranges::find(session, PluginVersion{"n2inst", "1.0"}), session.end());

    // The joiner runs another version of the plugin: listed by name and version, so the relay refuses it at the Join
    Plugins::Plugin other = *plugin;
    other.version = "2.0";
    const Plugins::Plugin *const joinerPlugins[] = {&other};
    const std::vector<PluginVersion> joiner = ToPluginVersions(joinerPlugins);
    const auto mismatch = FindPluginMismatch(session, joiner);
    ASSERT_TRUE(mismatch.has_value());
    EXPECT_EQ(mismatch->name, "n2inst");
    EXPECT_EQ(mismatch->sessionVersion, std::optional<std::string>("1.0"));
    EXPECT_EQ(mismatch->joinerVersion, std::optional<std::string>("2.0"));

    // A build of it whose types have no instance state callbacks is not listed at all: refused too
    Plugins::Plugin stateless = *plugin;
    for (Plugins::PluginComponentType &type : stateless.components)
    {
        type.functions.save_instance = nullptr;
        type.functions.load_instance = nullptr;
        type.functions.hash_instance = nullptr;
    }
    const Plugins::Plugin *const statelessPlugins[] = {&stateless};
    EXPECT_TRUE(ToPluginVersions(statelessPlugins).empty());
    EXPECT_TRUE(FindPluginMismatch(session, ToPluginVersions(statelessPlugins)).has_value());
}

TEST_F(RollbackInstanceStateTest, ASessionNamesEachTypeWhoseInstancesAreOutsideSnapshotsOnce)
{
    const InputLayout layout = MakeLayout();
    Game game(layout, 2, "n2inst.Plain");
    const std::vector<std::string> lines = RollbackRuntime::PluginInstanceWarnings(game.arena.world);
    ASSERT_EQ(lines.size(), 1u) << "two objects, one type";
    EXPECT_TRUE(Contains(lines[0], "plugin component 'n2inst.Plain'")) << lines[0];
    EXPECT_TRUE(Contains(lines[0], "docs/netcode.html#component-state")) << lines[0];

    Game covered(layout);
    EXPECT_TRUE(RollbackRuntime::PluginInstanceWarnings(covered.arena.world).empty());
}
