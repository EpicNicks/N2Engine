// Issue #563: NavMeshSurface, which bakes what stands in a scene, and NavAgent, which walks on it (docs/navigation.html).

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

#include <math/DeterministicMath.hpp>
#include <math/Vector3.hpp>

#include "../physics/PhysicsTestFixture.hpp"
#include "engine/Application.hpp"
#include "engine/GameObjectScene.hpp"
#include "engine/Positionable.hpp"
#include "engine/Time.hpp"
#include "engine/ecs/BuiltIn.hpp"
#include "engine/ecs/Entities.hpp"
#include "engine/ecs/Steering.hpp"
#include "engine/jobs/WorkerPool.hpp"
#include "engine/navigation/NavAgent.hpp"
#include "engine/navigation/NavMesh.hpp"
#include "engine/navigation/NavMeshSurface.hpp"
#include "engine/physics/BoxCollider.hpp"
#include "engine/physics/CharacterController.hpp"
#include "engine/physics/Rigidbody.hpp"
#include "engine/rendering/Mesh.hpp"
#include "engine/rendering/MeshRenderer.hpp"
#include "engine/sceneManagement/SceneManager.hpp"
#include "engine/serialization/ComponentRegistry.hpp"
#ifdef N2ENGINE_SCRIPTING_ENABLED
#include "engine/scripting/LuaRuntime.hpp"
#endif

using namespace N2Engine;
using namespace N2Engine::AI;
using Math::Vector3;

namespace
{
    /// A floor of 40 by 40 at height 0 and a wall across it that is open at its +X end
    struct Level
    {
        std::unique_ptr<Scene> scene = Scene::Create("NavScene");
        NavMeshSurface *surface = Add("Ground", {0, 0, 0})->AddComponent<NavMeshSurface>();

        Level()
        {
            Box("Floor", {0, -0.5f, 0}, {40, 1, 40});
            Box("Wall", {-2, 1.5f, 0}, {36, 3, 1});
        }

        GameObject::Ptr Add(const std::string &name, const Vector3 &at)
        {
            const GameObject::Ptr object = GameObject::Create(name);
            object->CreatePositionable();
            object->GetPositionable()->SetPosition(at);
            scene->AddRootGameObject(object);
            return object;
        }
        GameObject::Ptr Box(const std::string &name, const Vector3 &at, const Vector3 &size)
        {
            const GameObject::Ptr box = Add(name, at);
            box->AddComponent<Physics::BoxCollider>()->SetSize(size);
            return box;
        }
        GameObject::Ptr Cube(const std::string &name, const Vector3 &at, const Vector3 &scale)
        {
            const GameObject::Ptr cube = Add(name, at);
            cube->GetPositionable()->SetScale(scale);
            cube->AddComponent<Rendering::MeshRenderer>()->SetMesh(Rendering::Mesh::GetBuiltin(Rendering::BuiltinMesh::Cube));
            return cube;
        }
        NavAgent *Agent(const Vector3 &at)
        {
            auto *const agent = Add("Agent", at)->AddComponent<NavAgent>();
            scene->ProcessAttachQueue();
            return agent;
        }
        [[nodiscard]] bool HasGroundAt(const Vector3 &at) const
        {
            const auto mesh = surface->GetMesh();
            return mesh && mesh->NearestPoint(at, 0.5f).has_value();
        }
    };

    Vector3 At(const NavAgent &agent) { return agent.GetGameObject().GetPositionable()->GetPosition(); }

    class NavComponentTest : public ::testing::Test
    {
    protected:
        void SetUp() override
        {
            if (!NavMesh::IsInBuild())
            {
                GTEST_SKIP() << "this build has no navigation module";
            }
        }
    };
}

TEST_F(NavComponentTest, ASurfaceTakesWhatStandsStillAndNothingElse)
{
    Level level;
    level.Cube("Crate", {5, 1, 10}, {3, 2, 3});
    level.Cube("Mirrored", {-5, 1, 10}, {-3, 2, 3});
    level.Box("Trigger", {5, 1, -10}, {3, 2, 3})->GetComponent<Physics::BoxCollider>()->SetIsTrigger(true);
    level.Box("Lift", {-5, 1, -10}, {3, 2, 3})->AddComponent<Physics::Rigidbody>()->SetBodyType(Physics::BodyType::Kinematic);
    level.Box("Off", {0, 1, -10}, {3, 2, 3})->SetActive(false);
    const GameObject::Ptr walker = level.Cube("Walker", {10, 1, -10}, {3, 2, 3});
    walker->AddComponent<NavAgent>();
    level.Box("OtherLayer", {-10, 1, -10}, {3, 2, 3})->SetLayer(9);
    level.surface->layerMask = ~(1 << 9);
    level.scene->ProcessAttachQueue();
    EXPECT_FALSE(level.HasGroundAt({5, 0, 10}));
    EXPECT_FALSE(level.HasGroundAt({-5, 0, 10}));
    EXPECT_FALSE(level.HasGroundAt({0, 0, 0}));
    for (const float x : {5.0f, -5.0f, 0.0f, 10.0f, -10.0f})
    {
        EXPECT_TRUE(level.HasGroundAt({x, 0, -10})) << x;
    }
    level.surface->source = NavMeshSource::Colliders;
    ASSERT_TRUE(level.surface->Bake().has_value());
    EXPECT_TRUE(level.HasGroundAt({5, 0, 10}));
}

TEST_F(NavComponentTest, AnAreaCutsTheGroundAndASecondSurfaceAnswersForItsOwn)
{
    Level level;
    level.surface->area = Vector3(8, 0, 8);
    level.surface->GetGameObject().GetPositionable()->SetPosition({-8, 0, -11});
    auto *const other = level.Add("Second", {10, 0, -11})->AddComponent<NavMeshSurface>();
    other->area = Vector3(4, 0, 4);
    level.scene->ProcessAttachQueue();
    EXPECT_TRUE(level.HasGroundAt({-14, 0, -11}));
    EXPECT_FALSE(level.HasGroundAt({3, 0, -11}));
    EXPECT_EQ(MeshAt(*level.scene, {-10, 0, -11}), level.surface->GetMesh());
    EXPECT_EQ(MeshAt(*level.scene, {11, 0, -11}), other->GetMesh());
    EXPECT_EQ(MeshAt(*level.scene, {3, 0, -11}, 1), nullptr);
    other->SetActive(false);
    EXPECT_EQ(MeshAt(*level.scene, {11, 0, -11}), nullptr);
}

TEST_F(NavComponentTest, AnAgentWalksAroundTheWallAndStopsAtItsGoal)
{
    Level level;
    NavAgent *const agent = level.Agent({0, 1, -5});
    agent->heightOffset = 1;
    EXPECT_FALSE(agent->IsMoving());
    EXPECT_FALSE(agent->SetDestination({0, 50, 0}));
    ASSERT_TRUE(agent->SetDestination({0, 0, 5}));
    EXPECT_EQ(agent->GetPathStatus(), NavPathStatus::Complete);
    const float all = agent->GetRemainingDistance();
    EXPECT_GT(all, 30);
    float furthest = 0;
    float fastest = 0;
    int ticks = 0;
    for (Vector3 before = At(*agent); agent->IsMoving() && ticks < 2000; ++ticks)
    {
        agent->Step(0.02f);
        const Vector3 at = At(*agent);
        EXPECT_NEAR(at.y, 1, 0.15f);
        furthest = std::max(furthest, at.x);
        fastest = std::max(fastest, std::hypot(at.x - before.x, at.z - before.z) / 0.02f);
        before = at;
    }
    EXPECT_NEAR(At(*agent).x, 0, 0.11f);
    EXPECT_NEAR(At(*agent).z, 5, 0.11f);
    EXPECT_GT(furthest, 16.3f);
    EXPECT_NEAR(fastest, 3.5f, 0.1f);
    EXPECT_NEAR(static_cast<float>(ticks) * 0.02f, all / 3.5f, 1);
    // It looks where it went: along -X at the end
    const Vector3 front = agent->GetGameObject().GetPositionable()->GetRotation() * Vector3(0, 0, 1);
    EXPECT_LT(front.x, -0.8f);
    EXPECT_FLOAT_EQ(agent->GetVelocity().x, 0);
}

TEST_F(NavComponentTest, AnAgentThatIsPushedAsideFindsItsWayAgain)
{
    Level level;
    NavAgent *const agent = level.Agent({0, 0, -5});
    ASSERT_TRUE(agent->SetDestination({0, 0, 5}));
    for (int i = 0; i < 100; ++i)
    {
        agent->Step(0.02f);
    }
    agent->GetGameObject().GetPositionable()->SetPosition({-15, 0, -15});
    for (int i = 0; i < 3000 && agent->IsMoving(); ++i)
    {
        agent->Step(0.02f);
    }
    EXPECT_NEAR(At(*agent).x, 0, 0.11f);
    EXPECT_NEAR(At(*agent).z, 5, 0.11f);

    // A goal on the other side of a closed wall: as near as it gets
    level.Box("Plug", {18, 1.5f, 0}, {4, 3, 1});
    level.scene->ProcessAttachQueue();
    ASSERT_TRUE(level.surface->Bake().has_value());
    ASSERT_TRUE(agent->SetDestination({0, 0, -5}));
    EXPECT_EQ(agent->GetPathStatus(), NavPathStatus::Partial);
    for (int i = 0; i < 3000 && agent->IsMoving(); ++i)
    {
        agent->Step(0.02f);
    }
    EXPECT_GT(At(*agent).z, 0.8f);
}

// What a rollback does: the replicated fields and the place come back, and the rest follows from them
TEST_F(NavComponentTest, WhatIsReplicatedIsAllThereIsToAWalk)
{
    Level level;
    NavAgent *const agent = level.Agent({0, 0, -5});
    ASSERT_TRUE(agent->SetDestination({0, 0, 5}));
    const auto stepUntil = [&](NavAgent &walking, const int ticks)
    {
        for (int i = 0; i < ticks; ++i)
        {
            walking.Step(0.02f);
        }
    };
    stepUntil(*agent, 150);
    const nlohmann::json saved = agent->Serialize();
    const Vector3 at = At(*agent);
    const Math::Quaternion turned = agent->GetGameObject().GetPositionable()->GetRotation();
    stepUntil(*agent, 200);

    NavAgent *const twin = level.Agent(at);
    twin->GetGameObject().GetPositionable()->SetRotation(turned);
    twin->Deserialize(saved, nullptr);
    EXPECT_TRUE(twin->IsMoving());
    stepUntil(*twin, 200);
    EXPECT_EQ(At(*twin).x, At(*agent).x);
    EXPECT_EQ(At(*twin).y, At(*agent).y);
    EXPECT_EQ(At(*twin).z, At(*agent).z);
}

namespace
{
    /// The tick of a scene, as the application's
    void Tick(const Level &level, const int ticks, const std::function<void()> &after = {})
    {
        for (int i = 0; i < ticks; ++i)
        {
            level.scene->FixedUpdate();
            level.scene->RunEntitySystems(ECS::SystemStage::Fixed, Time::GetFixedDeltaTime());
            if (after)
            {
                after();
            }
        }
    }

    float FlatBetween(const Vector3 &a, const Vector3 &b)
    {
        return std::sqrt((a.x - b.x) * (a.x - b.x) + (a.z - b.z) * (a.z - b.z));
    }
}

TEST_F(NavComponentTest, AgentsGoRoundEachOtherAndRoundEntities)
{
    Level level;
    level.surface->agentRadius = 0.3f;
    NavAgent *const one = level.Agent({-6, 0, -8});
    NavAgent *const two = level.Agent({6, 0, -8});
    NavAgent *const blind = level.Agent({-6, 0, -14});
    blind->lookAhead = 0;
    ECS::Entities &store = level.scene->GetOrCreateEntities();
    const auto body = [&](const float x, const float z)
    { return store.Create(ECS::EntityTemplate().With(ECS::Position{x, 0, z}).With(ECS::Body{0.8f})); };
    body(2.5f, -8);
    body(0, -14);
    const ECS::Entity walker = store.Create(ECS::EntityTemplate()
                                                .With(ECS::Position{-6, 0, 12})
                                                .With<ECS::Velocity>()
                                                .With<ECS::Body>()
                                                .With<ECS::Steering>()
                                                .With(ECS::Seek{.target = {6, 0, 12}}));
    level.Agent({0, 0, 12}); // it stands in the walker's way
    ASSERT_TRUE(one->SetDestination({6, 0, -8}) && two->SetDestination({-6, 0, -8}) && blind->SetDestination({6, 0, -14}));

    float apart = 99, fromBody = 99, fromBlind = 99, fromAgent = 99;
    Tick(level, 900, [&]
    {
        apart = std::min(apart, FlatBetween(At(*one), At(*two)));
        fromBody = std::min({fromBody, FlatBetween(At(*one), {2.5f, 0, -8}), FlatBetween(At(*two), {2.5f, 0, -8})});
        fromBlind = std::min(fromBlind, FlatBetween(At(*blind), {0, 0, -14}));
        const ECS::Position &at = *store.Get<ECS::Position>(walker);
        fromAgent = std::min(fromAgent, FlatBetween({at.x, at.y, at.z}, {0, 0, 12}));
    });
    EXPECT_GT(apart, 0.9f);
    EXPECT_GT(fromBody, 1.2f);
    EXPECT_LT(fromBlind, 0.2f) << "looking 0 seconds ahead it walks through";
    EXPECT_GT(fromAgent, 0.9f);
    for (const NavAgent *const agent : {one, two, blind})
    {
        EXPECT_FALSE(agent->IsMoving());
        EXPECT_LT(FlatBetween(At(*agent), agent->GetDestination()), 0.2f);
    }
    EXPECT_NEAR(store.Get<ECS::Position>(walker)->x, 6, 0.2f);
}

TEST_F(NavComponentTest, ManyAtOneGoalStandAroundIt)
{
    Level level;
    std::vector<NavAgent *> all;
    for (int i = 0; i < 6; ++i)
    {
        all.push_back(level.Agent({-10 + 1.5f * static_cast<float>(i), 0, -12}));
        ASSERT_TRUE(all.back()->SetDestination({5, 0, -6}));
    }
    Tick(level, 1500);
    for (const NavAgent *const agent : all)
    {
        EXPECT_FALSE(agent->IsMoving());
        EXPECT_LT(FlatBetween(At(*agent), {5, 0, -6}), 3.0f);
    }
}

TEST_F(NavComponentTest, AgentsThatSetOutPackedWalkAllTheWay)
{
    // Nobody has a speed in the first tick: that is not a crowd which has arrived
    Level level;
    std::vector<NavAgent *> all;
    for (int i = 0; i < 16; ++i)
    {
        all.push_back(level.Agent({-12 + 1.02f * static_cast<float>(i % 4), 0, -14 + 1.02f * static_cast<float>(i / 4)}));
        ASSERT_TRUE(all.back()->SetDestination({-2, 0, -8}));
    }
    Tick(level, 1500);
    for (const NavAgent *const agent : all)
    {
        EXPECT_FALSE(agent->IsMoving());
        EXPECT_LT(FlatBetween(At(*agent), {-2, 0, -8}), 5.0f);
    }
}

// Each looks at where the others were when the tick began
TEST_F(NavComponentTest, TheOrderTheyAttachedInMakesNoDifference)
{
    const auto run = [](const bool turned)
    {
        Level level;
        std::vector<NavAgent *> all(5);
        for (int n = 0; n < 5; ++n)
        {
            const int i = turned ? 4 - n : n;
            const float angle = 1.2566f * static_cast<float>(i);
            const Vector3 from(5 * static_cast<float>(Math::Cos(angle)), 0, -10 + 5 * static_cast<float>(Math::Sin(angle)));
            all[static_cast<std::size_t>(i)] = level.Agent(from);
            EXPECT_TRUE(all[static_cast<std::size_t>(i)]->SetDestination({-from.x, 0, -20 - from.z}));
        }
        Tick(level, 200);
        std::vector<Vector3> places;
        std::ranges::transform(all, std::back_inserter(places), [](const NavAgent *const agent) { return At(*agent); });
        return places;
    };
    const auto one = run(false);
    const auto other = run(true);
    for (std::size_t i = 0; i < one.size(); ++i)
    {
        EXPECT_EQ(one[i].x, other[i].x) << i;
        EXPECT_EQ(one[i].z, other[i].z) << i;
    }
}

TEST_F(NavComponentTest, TheComponentsKeepTheirSettingsAndAreKnownByName)
{
    Level level;
    level.surface->agentRadius = 0.8f;
    level.surface->source = NavMeshSource::Meshes;
    const nlohmann::json saved = level.surface->Serialize();
    const GameObject::Ptr other = level.Add("Other", {0, 0, 0});
    const auto added = ComponentRegistry::Instance().AddTo(*other, "NavMeshSurface");
    ASSERT_TRUE(added.has_value());
    (*added)->Deserialize(saved, nullptr);
    EXPECT_FLOAT_EQ(dynamic_cast<NavMeshSurface &>(**added).agentRadius, 0.8f);
    EXPECT_EQ(dynamic_cast<NavMeshSurface &>(**added).source, NavMeshSource::Meshes);
    ASSERT_TRUE(ComponentRegistry::Instance().AddTo(*other, "NavAgent").has_value());
    EXPECT_FALSE(ComponentRegistry::Instance().AddTo(*other, "NavAgent").has_value()) << "one an object";
}

TEST_F(NavComponentTest, ABakedFileIsUsedInsteadOfBaking)
{
    Level level;
    level.scene->ProcessAttachQueue();
    ASSERT_TRUE(level.surface->Bake().has_value());
    auto file = NavMesh::FromBytes(level.surface->GetMesh()->ToBytes());
    ASSERT_TRUE(file.has_value());
    level.Box("New", {5, 1, 10}, {3, 2, 3});
    level.surface->SetNavMesh(*file);
    EXPECT_EQ(level.surface->GetMesh(), *file);
    EXPECT_TRUE(level.HasGroundAt({5, 0, 10}));
    level.surface->SetNavMesh(nullptr);
    EXPECT_FALSE(level.HasGroundAt({5, 0, 10}));
}

#ifdef N2ENGINE_SCRIPTING_ENABLED
TEST_F(NavComponentTest, LuaAsksForPathsAndSendsAgents)
{
    auto &runtime = Scripting::LuaRuntime::Instance();
    ASSERT_TRUE(runtime.Initialize());
    Level level;
    Scene *const scene = level.scene.get();
    SceneManager::AddScene(std::move(level.scene), true);
    SceneManager::ProcessAnyPendingSceneChange();
    ASSERT_EQ(SceneManager::GetCurScene(), scene);
    scene->ProcessAttachQueue();
    const auto result = runtime.GetState().safe_script(R"(
        local corners, complete = NavMesh.FindPath(Vector3(0, 0, -5), Vector3(0, 0, 5))
        assert(complete and #corners >= 3 and corners[1].z < -4.9 and corners[#corners].z > 4.9)
        assert(NavMesh.FindPath(Vector3(0, 90, 0), Vector3(0, 0, 5)) == nil)
        assert(NavMesh.NearestPoint(Vector3(3, 1, -5)).y < 0.3 and NavMesh.NearestPoint(Vector3(3, 1, -5), 0.1) == nil)
        assert(NavMesh.Raycast(Vector3(0, 0, -5), Vector3(0, 0, 5)).z < 0)
        assert(NavMesh.Raycast(Vector3(0, 0, -5), Vector3(4, 0, -5)) == nil)
        assert(NavMesh.NearestPoint(NavMesh.RandomPoint(), 0.5))

        local walker = GameObject.Create("Walker")
        local agent = walker:AddComponent("NavAgent")
        walker:GetPositionable():SetPosition(Vector3(0, 0, -5))
        SceneManager.GetCurrentScene():AddRootGameObject(walker)
        agent:SetSpeed(6)
        agent:SetRadius(0.4)
        agent:SetLookAhead(2)
        assert(math.abs(agent:GetRadius() - 0.4) < 1e-6 and agent:GetLookAhead() == 2)
        assert(agent:SetDestination(Vector3(0, 0, 5)) and agent:IsMoving() and agent:GetPathStatus() == "Complete")
        assert(agent:GetRemainingDistance() > 30 and #agent:GetCorners() >= 2 and agent:GetDestination().z == 5)
        agent:Stop()
        assert(not agent:IsMoving() and agent:GetPathStatus() == "None" and #agent:GetCorners() == 0)
        assert(not pcall(agent.SetSpeed, agent, -1))

        local surface = SceneManager.GetCurrentScene():FindGameObject("Ground"):GetComponent("NavMeshSurface")
        assert(surface:HasMesh() and surface:Bake())
        surface:SetMaxSlope(30)
        surface:SetSource("Colliders")
        assert(surface:GetMaxSlope() == 30 and surface:GetSource() == "Colliders")
        assert(not pcall(surface.SetSource, surface, "Everything"))
        surface:SetArea(Vector3(0.1, 0, 0.1))
        local done, why = surface:Bake()
        assert(not done and #why > 0)
        assert(not pcall(surface.SetNavMesh, surface, "res://none.navmesh"))
    )", sol::script_pass_on_error);
    if (!result.valid())
    {
        const sol::error error = result;
        ADD_FAILURE() << error.what();
    }
    SceneManager::AddScene(Scene::Create("NavTeardown"), true);
    SceneManager::ProcessAnyPendingSceneChange();
}
#endif

TEST(NavWithoutModuleTest, TheComponentsStayAndNobodyWalks)
{
    if (NavMesh::IsInBuild())
    {
        GTEST_SKIP() << "for a build without the navigation module";
    }
    Level level;
    NavAgent *const agent = level.Agent({0, 0, -5});
    EXPECT_FALSE(agent->SetDestination({0, 0, 5}));
    agent->Step(0.02f);
    EXPECT_FLOAT_EQ(At(*agent).z, -5);
    const auto baked = level.surface->Bake();
    ASSERT_FALSE(baked.has_value());
    EXPECT_NE(baked.error().find("N2ENGINE_USE_NAVIGATION"), std::string::npos);
    EXPECT_EQ(level.surface->Serialize()["agentRadius"], 0.5f);
}

#ifdef N2_PHYSICS_TEST_BACKENDS
namespace N2PhysicsTests
{
    template <typename Tag>
    class NavAgentPhysicsTest : public PhysicsCoreFixture<Tag>
    {
    };
    TYPED_TEST_SUITE(NavAgentPhysicsTest, AllBackends, BackendNames);

    TYPED_TEST(NavAgentPhysicsTest, WithACharacterControllerTheAgentSteersIt)
    {
        if (!NavMesh::IsInBuild())
        {
            GTEST_SKIP() << "this build has no navigation module";
        }
        const auto box = [&](const std::string &name, const Vector3 &at, const Vector3 &size)
        { this->Spawn(name, at)->template AddComponent<BoxCollider>()->SetSize(size); };
        box("Floor", {0, -0.5f, 0}, {40, 1, 40});
        box("Wall", {-2, 1.5f, 0}, {36, 3, 1});
        this->Spawn("Ground", {0, 0, 0})->template AddComponent<NavMeshSurface>();
        const auto walker = this->Spawn("Walker", {12, 1.02f, -5});
        walker->template AddComponent<CharacterController>();
        NavAgent *const agent = walker->template AddComponent<NavAgent>();
        this->Step(10);
        ASSERT_TRUE(agent->SetDestination({12, 0, 5}));
        int ticks = 0;
        for (; ticks < 1500 && agent->IsMoving(); ++ticks)
        {
            this->Step(); // which runs the agent's tick too
        }
        const Vector3 at = walker->GetPositionable()->GetPosition();
        EXPECT_LT(ticks, 1500);
        EXPECT_NEAR(at.x, 12, 0.2f);
        EXPECT_NEAR(at.y, 1, 0.1f);
        EXPECT_NEAR(at.z, 5, 0.2f);
        this->Step(30);
        ExpectVectorNear(walker->GetPositionable()->GetPosition(), at, 0.05f);
    }
}
#endif
