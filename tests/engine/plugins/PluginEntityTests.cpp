// Entity components and systems of native plugins (issue #563 stage E2; docs/entities.html#plugins): through n2plugin.hpp
// where it has a function for it, and the C table for what it refuses to say.

#define N2_PLUGIN_STATIC 1
#include <n2plugin.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <limits>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "engine/GameObjectScene.hpp"
#include "engine/Logger.hpp"
#include "engine/ecs/BuiltIn.hpp"
#include "engine/ecs/Entities.hpp"
#include "engine/jobs/WorkerPool.hpp"
#include "engine/network/NetworkFingerprint.hpp"
#include "engine/network/NetworkHash.hpp"
#include "engine/plugins/PluginRegistry.hpp"
#include "engine/rendering/Crowd.hpp"
#include "engine/serialization/ComponentRegistry.hpp"

using namespace N2Engine;
using Plugins::PluginRegistry;

namespace n2ents
{
    std::function<void(const n2::Object &)> g_script;
    std::atomic<bool> g_fail{false};

    struct Heat
    {
        static constexpr const char *Name = "Heat";
        float degrees = 20.0f;
        bool hot = false;
        std::int32_t ticks = 7;
        n2::Float4 glow{1.0f, 2.0f, 3.0f, 4.0f};
        n2::Entity source;
        std::int32_t undescribed = 5;

        static void Describe(n2::EntityFields<Heat> &fields)
        {
            fields.Add("degrees", &Heat::degrees);
            fields.Add("hot", &Heat::hot);
            fields.Add("ticks", &Heat::ticks);
            fields.Add("glow", &Heat::glow, N2_FIELD_COLOR);
            fields.Add("source", &Heat::source);
        }
    };

    struct Frozen
    {
        static constexpr const char *Name = "Frozen";
        char unused = 0;
    };

    struct Probe final : n2::Component
    {
        static constexpr const char *Name = "Probe";
        static void Describe(n2::Fields<Probe> &) {}
        void OnUpdate(double)
        {
            if (g_script)
            {
                g_script(Self());
            }
        }
    };
}

N2_PLUGIN_ENTRY(n2ents)
{
    return n2::RegisterPlugin(
        host, info, error, error_capacity, "n2ents", "1",
        [](n2::Plugin &plugin)
        {
            using namespace n2ents;
            plugin.Add<Probe>();
            plugin.AddEntityComponent<Heat>();
            plugin.AddEntityComponent<Frozen>();
            // Warms what moves, by its speed; the arrays are in another order than the engine's (writes first)
            plugin.AddSystem("Warm",
                             [](n2::Chunk &chunk, std::span<const n2::Velocity> velocity, std::span<Heat> heat,
                                std::span<const n2::Position> position)
                             {
                                 for (std::size_t i = 0; i < chunk.Count(); ++i)
                                 {
                                     heat[i].degrees += velocity[i].x * chunk.DeltaTime();
                                     heat[i].glow.x = position[i].y;
                                 }
                             },
                             {.without = {"Frozen"}});
            // Over 100 degrees: gone, with a spark in its place
            plugin.AddSystem("Burst",
                             [](n2::Chunk &chunk, std::span<const Heat> heat)
                             {
                                 for (std::size_t i = 0; i < chunk.Count(); ++i)
                                 {
                                     const n2::Entity entity = chunk.Entities()[i];
                                     if (heat[i].degrees > 100.0f)
                                     {
                                         chunk.Destroy(entity);
                                         chunk.CreateMany(2, n2::Position{1.0f, 2.0f, 3.0f}, n2::Tint{});
                                     }
                                     else if (heat[i].degrees < 0.0f)
                                     {
                                         chunk.Set(entity, Frozen{});
                                         chunk.Remove<n2::Velocity>(entity);
                                     }
                                 }
                             },
                             {.order = 1});
            plugin.AddSystem("Fail",
                             [](n2::Chunk &chunk, std::span<const Heat>)
                             {
                                 if (g_fail)
                                 {
                                     chunk.CreateMany(100, n2::Position{});
                                     throw n2::Error(-1, "too hot to handle");
                                 }
                             },
                             {.order = 2});
        });
}

namespace
{
    using Pool = Jobs::WorkerPool;

    class PluginEntityTest : public ::testing::Test
    {
    protected:
        std::unique_ptr<Scene> _scene = Scene::Create("PluginEntities");
        GameObject::Ptr _object = GameObject::Create("Probe");
        Component *_probe = nullptr;

        static void SetUpTestSuite()
        {
            if (PluginRegistry::Instance().Find("n2ents") == nullptr)
            {
                const auto loaded = PluginRegistry::Instance().Register(&n2_plugin_init_n2ents, "n2ents");
                ASSERT_TRUE(loaded.has_value()) << loaded.error();
            }
        }

        static void TearDownTestSuite() { PluginRegistry::Instance().ForgetForTesting("n2ents"); }

        void SetUp() override
        {
            _scene->AddRootGameObject(_object);
            _probe = _object->AddComponent(ComponentRegistry::Instance().Create("n2ents.Probe", *_object));
            ASSERT_NE(_probe, nullptr);
            _scene->ProcessAttachQueue();
        }
        void TearDown() override
        {
            n2ents::g_script = nullptr;
            n2ents::g_fail = false;
        }

        /// Runs `script` in the probe's update. A refusal it does not expect fails the test.
        void Run(const std::function<void(const n2::Object &)> &script) const
        {
            bool ran = false;
            n2ents::g_script = [&](const n2::Object &self)
            {
                try
                {
                    script(self);
                }
                catch (const n2::Error &error)
                {
                    ADD_FAILURE() << "refused: " << error.what();
                }
                ran = true;
            };
            _probe->OnUpdate();
            n2ents::g_script = nullptr;
            EXPECT_TRUE(ran);
        }

        [[nodiscard]] ECS::Entities &Store() const { return _scene->GetOrCreateEntities(); }
        void Tick(Pool &pool, const float seconds = 1.0f) const { Store().Run(ECS::SystemStage::Fixed, seconds, pool); }
    };

    template <typename Work>
    int CodeOf(const Work &work)
    {
        try
        {
            work();
        }
        catch (const n2::Error &error)
        {
            return error.Code();
        }
        return N2_OK;
    }

    // ----- plugins written on the C table, each registered under a name of its own -----

    n2_entity_component g_component;
    n2_system g_system;
    bool g_useSystem = false;
    std::string g_name;

    int Raw(N2_PLUGIN_ENTRY_PARAMETERS)
    {
        (void)error;
        (void)error_capacity;
        info->abi = N2_PLUGIN_ABI;
        info->name = g_name.c_str();
        return g_useSystem ? host->register_system(host->context, &g_system)
                           : host->register_entity_component(host->context, &g_component);
    }

    /// The registry's answer to a plugin that registers g_component or g_system: empty when it loaded
    std::string Load(const bool system)
    {
        static int number = 0;
        g_useSystem = system;
        g_name = "n2raw" + std::to_string(++number);
        const auto loaded = PluginRegistry::Instance().Register(&Raw, g_name);
        return loaded ? std::string() : loaded.error();
    }
}

TEST_F(PluginEntityTest, ATypeHasItsFieldsAndDefaults)
{
    const ECS::ComponentId id = ECS::ComponentTypes::Find("n2ents.Heat");
    ASSERT_TRUE(id.IsValid());
    EXPECT_EQ(n2::detail::entityType<n2ents::Heat>, id.index);
    const ECS::ComponentDesc &desc = ECS::ComponentTypes::Get(id);
    EXPECT_EQ(desc.size, sizeof(n2ents::Heat));
    ASSERT_EQ(desc.fields.size(), 5u);
    EXPECT_EQ(desc.fields[2].name, "ticks");
    EXPECT_EQ(desc.fields[2].kind, ECS::FieldKind::Int);
    EXPECT_EQ(desc.fields[2].offset, offsetof(n2ents::Heat, ticks));
    EXPECT_EQ(desc.fields[3].kind, ECS::FieldKind::Color);
    EXPECT_EQ(desc.fields[4].kind, ECS::FieldKind::Entity);
    n2ents::Heat defaults;
    std::memcpy(static_cast<void *>(&defaults), desc.defaults.data(), sizeof(defaults));
    EXPECT_EQ(defaults.degrees, 20.0f);
    EXPECT_EQ(defaults.ticks, 7);
    EXPECT_EQ(defaults.glow.w, 4.0f);
    EXPECT_EQ(defaults.undescribed, 0) << "what is no field starts as zero";
    // The engine's own, by number
    EXPECT_EQ(n2::detail::entityType<n2::Tint>, ECS::IdOf<ECS::Tint>().index);
}

TEST_F(PluginEntityTest, AComponentMakesReadsAndCountsEntities)
{
    Run([](const n2::Object &self)
    {
        const n2::EntityStore store(self);
        EXPECT_EQ(store.Count<>(), 0u);
        n2ents::Heat warm;
        warm.degrees = 50.0f;
        const n2::Entity one = store.Create(n2::Position{1.0f, 2.0f, 3.0f}, warm);
        const std::vector<n2::Entity> many = store.CreateMany(5, n2::Position{});
        EXPECT_EQ(many.size(), 5u);
        EXPECT_EQ(store.Count<>(), 6u);
        EXPECT_EQ((store.Count<n2::Position, n2ents::Heat>()), 1u);
        EXPECT_EQ(store.Get<n2ents::Heat>(one)->degrees, 50.0f);
        EXPECT_FALSE(store.Get<n2ents::Heat>(many[0]).has_value());
        EXPECT_TRUE(store.Set(many[0], warm));
        EXPECT_TRUE(store.Get<n2ents::Heat>(many[0]).has_value());
        EXPECT_TRUE(store.Remove<n2ents::Heat>(many[0]));
        EXPECT_FALSE(store.Remove<n2ents::Heat>(many[0]));

        // Assets by name
        const std::optional<n2::AssetId> cube = n2::FindAsset("Cube");
        ASSERT_TRUE(cube.has_value());
        const n2::Entity seen = store.Create(n2::Position{}, n2::Look{.mesh = *cube});
        EXPECT_EQ(store.Get<n2::Look>(seen)->mesh, *cube);
        EXPECT_EQ(store.Get<n2::Look>(seen)->material, n2::AssetId{});
        EXPECT_FALSE(n2::FindAsset("res://nobody.obj").has_value());
        EXPECT_EQ(n2::FindAsset(""), n2::AssetId{});
        EXPECT_TRUE(store.Destroy(seen));

        const n2::Entity flat = store.Create(n2::Position{}, n2::Sprite{.sortingOrder = 3});
        EXPECT_EQ(store.Get<n2::Sprite>(flat)->sortingOrder, 3);
        EXPECT_TRUE(store.Destroy(flat));
        const n2::Entity shared = store.Create(n2::Networked{});
        EXPECT_TRUE(store.Get<n2::Networked>(shared).has_value());
        EXPECT_TRUE(store.Destroy(shared));

        const n2::Entity round = store.Create(n2::Position{100, 0, 0}, n2::Body{2.0f});
        const n2::Entity walker = store.Create(n2::Position{105, 0, 0}, n2::Steering{.plane = n2::SteerPlane::Picture},
                                               n2::Seek{.entity = round}, n2::Flee{.distance = 3.0f});
        EXPECT_EQ(store.Get<n2::Steering>(walker)->speed, 3.5f);
        EXPECT_EQ(store.Get<n2::Seek>(walker)->entity, round);
        EXPECT_EQ(store.Get<n2::Flee>(walker)->distance, 3.0f);
        const auto found = store.Near({104, 0, 0}, 2.5);
        ASSERT_EQ(found.size(), 2u);
        EXPECT_EQ(found[0].entity, walker);
        EXPECT_EQ(found[1].entity, round);
        EXPECT_FLOAT_EQ(found[1].distance, 2.0f);
        EXPECT_EQ(store.Near<n2::Body>({104, 0, 0}, 2.5).size(), 1u);
        EXPECT_EQ(store.Near({104, 0, 0}, 2.5, 1).size(), 1u);
        const auto hit = store.Raycast({110, 0, 0}, {-1, 0, 0}, 50.0);
        ASSERT_TRUE(hit.has_value());
        EXPECT_EQ(hit->entity, round);
        EXPECT_NEAR(hit->distance, 8.0, 1e-4);
        EXPECT_NEAR(hit->point.x, 102.0, 1e-4);
        EXPECT_FALSE(store.Raycast({110, 0, 0}, {1, 0, 0}, 50.0).has_value());
        EXPECT_TRUE(store.Destroy(round) && store.Destroy(walker));

        const n2::Entity wall = store.Create(n2::Position{200, 0, 0}, n2::BodyShape{.halfExtents = {4.0f, 1.0f, 0.5f}});
        const auto face = store.Raycast({210, 0, 0}, {-1, 0, 0}, 50.0);
        ASSERT_TRUE(face.has_value());
        EXPECT_EQ(face->entity, wall);
        EXPECT_NEAR(face->distance, 6.0, 1e-4);
        EXPECT_TRUE(store.Destroy(wall));

        // Found by what they have
        EXPECT_FALSE(store.FindFirst<n2::Tint>().has_value());
        const n2::Entity red = store.Create(n2::Position{}, n2::Tint{.r = 1.0f, .g = 0.0f});
        const n2::Entity green = store.Create(n2::Tint{.r = 0.0f});
        EXPECT_EQ((store.All<n2::Tint>()), (std::vector<n2::Entity>{red, green}));
        EXPECT_EQ((store.All<n2::Position, n2::Tint>()), (std::vector<n2::Entity>{red}));
        EXPECT_EQ(store.FindFirst<n2::Tint>(), red);
        EXPECT_TRUE(store.Destroy(red) && store.Destroy(green));

        // With a Parent an entity is placed at once
        const n2::Entity follower = store.Create(n2::Parent{.entity = one, .position = {1.0f, 0.0f, 0.0f}});
        EXPECT_EQ(store.Get<n2::Position>(follower)->x, 2.0f);
        EXPECT_TRUE(store.Set(follower, n2::Parent{.entity = one, .position = {0.0f, 1.0f, 0.0f}}));
        EXPECT_EQ(store.Get<n2::Position>(follower)->y, 3.0f);
        EXPECT_TRUE(store.Destroy(follower));

        EXPECT_TRUE(store.Destroy(one));
        EXPECT_FALSE(store.Destroy(one));
        EXPECT_FALSE(store.Set(one, warm));
        EXPECT_FALSE(store.Get<n2::Position>(one).has_value());
        EXPECT_FALSE(store.Get<n2::Position>(n2::Entity{}).has_value());

        // What the C table refuses
        const n2_world &world = *n2::detail::world;
        const n2_entity_value unknown{123456u, 0, nullptr};
        std::uint64_t count = 0;
        EXPECT_EQ(world.create_entities(world.context, self.Handle(), &unknown, 1, 1, nullptr), N2_BAD_VALUE);
        EXPECT_EQ(world.create_entities(world.context, self.Handle(), nullptr, 1, 1, nullptr), N2_BAD_VALUE);
        EXPECT_EQ(world.create_entities(world.context, 0, nullptr, 0, 1, nullptr), N2_GONE);
        EXPECT_EQ(world.count_entities(world.context, self.Handle(), &unknown.type, 1, &count), N2_BAD_VALUE);
        EXPECT_EQ(world.count_entities(world.context, self.Handle(), nullptr, 0, nullptr), N2_BAD_VALUE);
    });
    EXPECT_EQ(Store().Count(), 5u);
    // Outside a callback
    EXPECT_EQ(CodeOf([&] { static_cast<void>(n2::EntityStore(n2::Object(1)).Count<>()); }), N2_NOT_NOW);
}

TEST_F(PluginEntityTest, SystemsRunOverTheEntitiesAndTheirChangesAreMade)
{
    const ECS::ComponentId heat = ECS::ComponentTypes::Find("n2ents.Heat");
    std::vector<n2::Entity> made;
    Run([&](const n2::Object &self)
    {
        const n2::EntityStore store(self);
        const auto with = [&](const float degrees, const float speed)
        {
            n2ents::Heat value;
            value.degrees = degrees;
            made.push_back(store.Create(n2::Position{0.0f, 9.0f, 0.0f}, n2::Velocity{speed, 0.0f, 0.0f}, value));
        };
        with(10.0f, 5.0f);   // warms
        with(99.0f, 5.0f);   // bursts
        with(-10.0f, 5.0f);  // freezes
    });
    Pool pool(2, std::chrono::nanoseconds(0));
    Tick(pool);
    const auto entity = [&](const std::size_t i) { return ECS::Entity{made[i].slot, made[i].generation}; };
    const auto *warm = static_cast<const n2ents::Heat *>(Store().Get(entity(0), heat));
    ASSERT_NE(warm, nullptr);
    EXPECT_EQ(warm->degrees, 15.0f);
    EXPECT_EQ(warm->glow.x, 9.0f) << "each span has its own component's data";
    EXPECT_FALSE(Store().IsAlive(entity(1)));
    EXPECT_EQ(Store().CountWith(std::array{ECS::IdOf<ECS::Tint>()}), 2u);
    ASSERT_TRUE(Store().IsAlive(entity(2)));
    EXPECT_EQ(Store().Get<ECS::Velocity>(entity(2)), nullptr);
    Store().Set<ECS::Velocity>(entity(2), {5.0f, 0.0f, 0.0f});
    Tick(pool);
    EXPECT_EQ(static_cast<const n2ents::Heat *>(Store().Get(entity(2), heat))->degrees, -5.0f) << "a frozen one is left out";
}

TEST_F(PluginEntityTest, AnyNumberOfWorkersGivesTheSameEntities)
{
    const auto run = [](const unsigned workers)
    {
        const auto scene = Scene::Create("Workers");
        ECS::Entities &store = scene->GetOrCreateEntities();
        const ECS::ComponentId heat = ECS::ComponentTypes::Find("n2ents.Heat");
        std::vector<ECS::Entity> made;
        store.Create(ECS::EntityTemplate().With<ECS::Position>().With<ECS::Velocity>().With(heat), 5000, &made);
        for (std::size_t i = 0; i < made.size(); ++i)
        {
            store.Get<ECS::Velocity>(made[i])->x = static_cast<float>(i % 97) - 30.0f;
        }
        Pool pool(workers, std::chrono::nanoseconds(0));
        for (int tick = 0; tick < 5; ++tick)
        {
            store.Run(ECS::SystemStage::Fixed, 0.5f, pool);
        }
        std::vector<std::uint32_t> all;
        for (const ECS::ChunkView &chunk : store.Chunks(std::array{ECS::IdOf<ECS::Position>()}))
        {
            for (std::size_t i = 0; i < chunk.Count(); ++i)
            {
                const auto &position = chunk.Read<ECS::Position>()[i];
                all.insert(all.end(), {chunk.Handles()[i].slot, chunk.Handles()[i].generation,
                                       std::bit_cast<std::uint32_t>(position.x)});
            }
        }
        return all;
    };
    const auto alone = run(0);
    EXPECT_GT(alone.size(), 0u);
    EXPECT_EQ(run(1), alone);
    EXPECT_EQ(run(4), alone);
}

TEST_F(PluginEntityTest, AFailingSystemIsLoggedOnceAndTheRestGoesOn)
{
    Store().Create(ECS::EntityTemplate()
                       .With<ECS::Position>()
                       .With<ECS::Velocity>({1.0f, 0.0f, 0.0f})
                       .With(ECS::ComponentTypes::Find("n2ents.Heat")),
                   3000);
    std::vector<std::string> errors;
    const auto subscription = Logger::logEvent += [&errors](const std::string_view message, const Logger::LogLevel level)
    {
        if (level == Logger::LogLevel::Error)
        {
            errors.emplace_back(message);
        }
    };
    n2ents::g_fail = true;
    Pool pool(3, std::chrono::nanoseconds(0));
    Tick(pool);
    Tick(pool);
    Logger::logEvent -= subscription;
    ASSERT_EQ(errors.size(), 1u);
    EXPECT_NE(errors[0].find("n2ents.Fail"), std::string::npos) << errors[0];
    EXPECT_NE(errors[0].find("too hot to handle"), std::string::npos) << errors[0];
    EXPECT_EQ(Store().Count(), 3000u);
    // The engine's own systems, which come later, moved them both times
    EXPECT_EQ(Store().Chunks(std::array{ECS::IdOf<ECS::Position>()}).at(0).Read<ECS::Position>()[0].x, 2.0f);
}

TEST_F(PluginEntityTest, ACrowdFromAPlugin)
{
    auto *crowd = _object->AddComponent<Rendering::Crowd>();
    crowd->SetStartCount(0);
    crowd->SetMaxCount(10);
    crowd->SetArea({0.0f, 0.0f, 0.0f});
    _scene->ProcessAttachQueue();
    Run([](const n2::Object &self)
    {
        const n2::Crowd crowd(self.FindComponent("Crowd"));
        n2ents::Heat heat;
        heat.degrees = 42.0f;
        crowd.SetValue(heat);
        EXPECT_EQ(crowd.Spawn(4, n2::Vector3{0.0f, 6.0f, 0.0f}), 4u);
        EXPECT_EQ(crowd.Spawn(9), 6u);
        EXPECT_EQ(crowd.Count(), 10u);
        EXPECT_EQ(n2::EntityStore(self).Count<n2ents::Heat>(), 10u);
        EXPECT_EQ(CodeOf([&] { crowd.SetValue(n2::Position{}); }), N2_REFUSED) << "the crowd's own";
        EXPECT_EQ(CodeOf([&] { crowd.Spawn(1, n2::Vector3{1e300, 0.0, 0.0}); }), N2_BAD_VALUE);
        EXPECT_EQ(CodeOf([&] { n2::Crowd(self.FindComponent("n2ents.Probe")).Clear(); }), N2_BAD_VALUE);
        EXPECT_EQ(CodeOf([&] { n2::Crowd(n2::ComponentRef()).Clear(); }), N2_GONE);
    });
    const auto position = Store().Chunks(std::array{ECS::IdOf<ECS::Position>()}).at(0).Read<ECS::Position>()[0];
    EXPECT_EQ(position.y, 6.0f);
    Run([](const n2::Object &self) { n2::Crowd(self.FindComponent("Crowd")).Clear(); });
    EXPECT_EQ(crowd->GetCount(), 0u);
}

TEST_F(PluginEntityTest, AWrongEntityComponentRefusesThePlugin)
{
    const n2_entity_field field{"a", N2_FIELD_FLOAT, 0};
    const auto refused = [&field](const char *why, const auto &change)
    {
        std::memset(&g_component, 0, sizeof(g_component));
        g_component.struct_size = sizeof(g_component);
        g_component.field_size = sizeof(n2_entity_field);
        g_component.name = "Thing";
        g_component.size = 8;
        g_component.alignment = 4;
        g_component.fields = &field;
        g_component.field_count = 1;
        change(g_component);
        const std::string answer = Load(false);
        EXPECT_NE(answer.find(why), std::string::npos) << why << " / " << answer;
    };
    refused("struct_size", [](n2_entity_component &c) { c.struct_size = 8; });
    refused("name", [](n2_entity_component &c) { c.name = "no.dots"; });
    refused("name", [](n2_entity_component &c) { c.name = nullptr; });
    refused("size", [](n2_entity_component &c) { c.size = 0; });
    refused("size", [](n2_entity_component &c) { c.size = 4096; });
    refused("alignment", [](n2_entity_component &c) { c.alignment = 3; });
    refused("null", [](n2_entity_component &c) { c.fields = nullptr; });
    refused("more fields than bytes", [](n2_entity_component &c) { c.field_count = 4000000000u; });
    n2_entity_field wrong{"a", N2_FIELD_STRING, 0};
    refused("kind", [&](n2_entity_component &c) { c.fields = &wrong; });
    n2_entity_field outside{"a", N2_FIELD_FLOAT, 4294967292u};
    const std::array<unsigned char, 8> defaults{};
    refused("outside", [&](n2_entity_component &c) { c.fields = &outside; c.defaults = defaults.data(); });
    refused("", [](n2_entity_component &) {}); // as it is, it loads
    EXPECT_TRUE(ECS::ComponentTypes::Find(g_name + ".Thing").IsValid());
    PluginRegistry::Instance().ForgetForTesting(g_name);
}

TEST_F(PluginEntityTest, AWrongSystemRefusesThePluginAndOneWithoutItsComponentIsLeftOut)
{
    const char *const position[] = {"Position"};
    const char *const twice[] = {"Position", "Position"};
    const char *const nobody[] = {"Nobody"};
    const auto prepare = [&]
    {
        std::memset(&g_system, 0, sizeof(g_system));
        g_system.struct_size = sizeof(g_system);
        g_system.name = "Work";
        g_system.reads = position;
        g_system.read_count = 1;
        g_system.update = [](void *, const n2_chunk *, char *, std::uint32_t) { return 0; };
    };
    const auto refused = [&](const char *why, const auto &change)
    {
        prepare();
        change(g_system);
        const std::string answer = Load(true);
        EXPECT_NE(answer.find(why), std::string::npos) << why << " / " << answer;
    };
    refused("struct_size", [](n2_system &s) { s.struct_size = 8; });
    refused("name", [](n2_system &s) { s.name = ""; });
    refused("function is null", [](n2_system &s) { s.update = nullptr; });
    refused("stage", [](n2_system &s) { s.stage = 7; });
    refused("flag", [](n2_system &s) { s.flags = 2; });
    refused("names no component", [](n2_system &s) { s.read_count = 0; });
    refused("null", [](n2_system &s) { s.reads = nullptr; });
    refused("more than", [](n2_system &s) { s.read_count = 65; });
    refused("twice", [&](n2_system &s) { s.reads = twice; s.read_count = 2; });
    refused("twice", [&](n2_system &s) { s.without = position; s.without_count = 1; });

    prepare();
    g_system.reads = nobody;
    ASSERT_EQ(Load(true), "");
    std::vector<std::string> errors;
    const auto subscription = Logger::logEvent += [&errors](const std::string_view message, const Logger::LogLevel level)
    {
        if (level == Logger::LogLevel::Error)
        {
            errors.emplace_back(message);
        }
    };
    static_cast<void>(Store());
    Logger::logEvent -= subscription;
    PluginRegistry::Instance().ForgetForTesting(g_name); // or every later test's store would say so
    ASSERT_EQ(errors.size(), 1u);
    EXPECT_NE(errors[0].find("no entity component 'Nobody'"), std::string::npos) << errors[0];
}

TEST_F(PluginEntityTest, ThePeersOfAGameAgreeOnThem)
{
    const Plugins::Plugin *loaded = PluginRegistry::Instance().Find("n2ents");
    ASSERT_NE(loaded, nullptr);
    const auto hashOf = [](const Plugins::Plugin &plugin)
    {
        Network::Fnv1a64 hash;
        const std::array plugins{&plugin};
        Network::HashPluginComponents(hash, plugins);
        return hash.Value();
    };
    Plugins::Plugin other;
    other.name = loaded->name;
    other.version = loaded->version;
    other.entityTypes = loaded->entityTypes;
    other.systems = loaded->systems;
    const std::uint64_t same = hashOf(other);
    EXPECT_EQ(hashOf(other), same);
    other.systems[0].order += 1;
    EXPECT_NE(hashOf(other), same);
    other.systems = loaded->systems;
    other.entityTypes[0].desc.defaults[0] ^= std::byte{1};
    EXPECT_NE(hashOf(other), same);
}
