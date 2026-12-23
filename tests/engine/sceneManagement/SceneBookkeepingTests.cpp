// Issue #563: Scene finds components by the slot they hold instead of searching for them, and calls a component only in
// the per-frame passes its type has a callback for. These pin what that must not change: which components are called, in
// which order, and that a removed one never is.

#include <gtest/gtest.h>

#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "engine/Component.hpp"
#include "engine/GameObjectScene.hpp"
#include "engine/IRenderable.hpp"
#include "engine/rendering/Light.hpp"

using namespace N2Engine;

namespace
{
    using Log = std::vector<std::string>;

    // Overrides everything, and writes what it was asked to a log
    class LoggingComponent : public Component
    {
    public:
        explicit LoggingComponent(GameObject &gameObject) : Component(gameObject) {}
        [[nodiscard]] std::string GetTypeName() const override { return "SceneBookkeeping_Logging"; }

        void OnAttach() override
        {
            Write("attach");
            if (onAttach)
            {
                onAttach();
            }
        }
        void OnUpdate() override
        {
            Write("update");
            if (onUpdate)
            {
                onUpdate();
            }
        }
        void OnFixedUpdate() override { Write("fixed"); }
        void OnLateUpdate() override { Write("late"); }
        void OnDestroy() override { Write("destroy"); }
        void OnApplicationQuit() override { Write("quit"); }

        Log *log = nullptr;
        std::function<void()> onAttach;
        std::function<void()> onUpdate;

    private:
        void Write(const char *what) const
        {
            if (log)
            {
                log->push_back(GetGameObject().GetName() + ":" + what);
            }
        }
    };

    class SilentComponent : public Component
    {
    public:
        explicit SilentComponent(GameObject &gameObject) : Component(gameObject) {}
        [[nodiscard]] std::string GetTypeName() const override { return "SceneBookkeeping_Silent"; }
        void OnApplicationQuit() override { ++quits; }

        int quits = 0;
    };

    class LateOnlyComponent final : public SilentComponent
    {
    public:
        using SilentComponent::SilentComponent;
        void OnLateUpdate() override { ++lates; }

        int lates = 0;
    };

    // Inherits an override, and declares none itself
    class InheritingComponent final : public LoggingComponent
    {
    public:
        using LoggingComponent::LoggingComponent;
    };

    // An override nobody outside can name
    class PrivateOverrideComponent final : public Component
    {
    public:
        explicit PrivateOverrideComponent(GameObject &gameObject) : Component(gameObject) {}
        [[nodiscard]] std::string GetTypeName() const override { return "SceneBookkeeping_Private"; }

        int updates = 0;

    private:
        void OnUpdate() override { ++updates; }
    };

    LoggingComponent *AddLogging(Scene &scene, const std::string &name, Log &log)
    {
        const auto object = GameObject::Create(name);
        auto *component = object->AddComponent<LoggingComponent>();
        component->log = &log;
        scene.AddRootGameObject(object);
        return component;
    }

    Log UpdateOnce(const Scene &scene, Log &log)
    {
        log.clear();
        scene.Update();
        return log;
    }
}

TEST(SceneBookkeepingTest, ATypesOverriddenFrameCallbacksAreKnown)
{
    static_assert(Component::FrameCallbacksOf<LoggingComponent>() == kAllFrameCallbacks);
    static_assert(Component::FrameCallbacksOf<InheritingComponent>() == kAllFrameCallbacks);
    static_assert(Component::FrameCallbacksOf<SilentComponent>() == kQuitCallback);
    static_assert(Component::FrameCallbacksOf<LateOnlyComponent>() == (kLateUpdateCallback | kQuitCallback));
    static_assert(Component::FrameCallbacksOf<Rendering::Light>() == kQuitCallback);
}

TEST(SceneBookkeepingTest, EveryKindOfComponentGetsTheCallbacksItHas)
{
    Log log; // before the scene, whose end still writes to it
    const auto scene = Scene::Create("Bookkeeping_Kinds");
    const auto object = GameObject::Create("Object");
    auto *silent = object->AddComponent<SilentComponent>();
    auto *late = object->AddComponent<LateOnlyComponent>();
    auto *hidden = object->AddComponent<PrivateOverrideComponent>();
    // Added as a component whose type the caller did not note: every callback is called, as before
    auto unnoted = std::make_unique<LoggingComponent>(*object);
    unnoted->log = &log;
    ASSERT_NE(object->AddComponent(std::move(unnoted)), nullptr);
    scene->AddRootGameObject(object);
    scene->ProcessAttachQueue();
    log.clear();

    scene->FixedUpdate();
    scene->Update();
    scene->LateUpdate();
    scene->OnApplicationQuit();

    EXPECT_EQ(silent->quits, 1) << "a component with no per-frame callback is still told the application quits";
    EXPECT_EQ(late->lates, 1);
    EXPECT_EQ(late->quits, 1);
    EXPECT_EQ(hidden->updates, 1);
    EXPECT_EQ(log, (Log{"Object:fixed", "Object:update", "Object:late", "Object:quit"}));
}

TEST(SceneBookkeepingTest, UpdatesRunInAttachOrderAcrossRemovals)
{
    Log log; // before the scene, whose end still writes to it
    const auto scene = Scene::Create("Bookkeeping_Order");
    std::vector<LoggingComponent *> components;
    for (const char *name : {"A", "B", "C", "D", "E"})
    {
        components.push_back(AddLogging(*scene, name, log));
    }
    scene->ProcessAttachQueue();
    ASSERT_EQ(UpdateOnce(*scene, log), (Log{"A:update", "B:update", "C:update", "D:update", "E:update"}));

    // Between frames: B and D go, F comes
    components[1]->GetGameObject().RemoveComponent(components[1]);
    components[3]->GetGameObject().RemoveComponent(components[3]);
    AddLogging(*scene, "F", log);
    scene->ProcessAttachQueue();
    EXPECT_EQ(UpdateOnce(*scene, log), (Log{"A:update", "C:update", "E:update", "F:update"}));
    EXPECT_EQ(UpdateOnce(*scene, log), (Log{"A:update", "C:update", "E:update", "F:update"}));
}

TEST(SceneBookkeepingTest, ARemovalDuringAPassIsNotCalledAndKeepsTheOrder)
{
    Log log; // before the scene, whose end still writes to it
    const auto scene = Scene::Create("Bookkeeping_DuringPass");
    auto *a = AddLogging(*scene, "A", log);
    auto *b = AddLogging(*scene, "B", log);
    AddLogging(*scene, "C", log);
    bool done = false;
    a->onUpdate = [b, &scene, &log, &done] {
        if (std::exchange(done, true))
        {
            return;
        }
        b->GetGameObject().RemoveComponent(b);
        // Attached during the pass: called in it, last
        AddLogging(*scene, "D", log);
        scene->ProcessAttachQueue();
    };
    scene->ProcessAttachQueue();
    EXPECT_EQ(UpdateOnce(*scene, log), (Log{"A:update", "B:destroy", "D:attach", "C:update", "D:update"}));
    EXPECT_EQ(UpdateOnce(*scene, log), (Log{"A:update", "C:update", "D:update"}));
}

TEST(SceneBookkeepingTest, AnOnAttachMayRemoveAPendingComponentAndDrainTheQueue)
{
    Log log; // before the scene, whose end still writes to it
    const auto scene = Scene::Create("Bookkeeping_Nested");
    auto *a = AddLogging(*scene, "A", log);
    auto *b = AddLogging(*scene, "B", log);
    AddLogging(*scene, "C", log);
    a->onAttach = [b, &scene, &log] {
        b->GetGameObject().RemoveComponent(b);
        AddLogging(*scene, "D", log);
        scene->ProcessAttachQueue();
        AddLogging(*scene, "E", log);
    };
    scene->ProcessAttachQueue();
    EXPECT_EQ(log, (Log{"A:attach", "B:destroy", "C:attach", "D:attach", "E:attach"}));
    // A registers when its OnAttach returns: after those attached inside it
    EXPECT_EQ(UpdateOnce(*scene, log), (Log{"C:update", "D:update", "A:update", "E:update"}));
}

TEST(SceneBookkeepingTest, AnObjectCanLeaveOneSceneForAnother)
{
    Log log; // before the scene, whose end still writes to it
    const auto first = Scene::Create("Bookkeeping_First");
    const auto second = Scene::Create("Bookkeeping_Second");
    AddLogging(*first, "Stays", log);
    auto *moves = AddLogging(*first, "Moves", log);
    first->ProcessAttachQueue();

    second->AddRootGameObject(moves->GetGameObject().shared_from_this());
    second->ProcessAttachQueue();
    EXPECT_EQ(UpdateOnce(*first, log), (Log{"Stays:update"}));
    EXPECT_EQ(UpdateOnce(*second, log), (Log{"Moves:update"}));
    EXPECT_EQ(first->GetRootGameObjectCount(), 1u);

    // And back, still queued in the second when it leaves
    const auto object = moves->GetGameObject().shared_from_this();
    first->AddRootGameObject(object);
    second->AddRootGameObject(object);
    first->AddRootGameObject(object);
    first->ProcessAttachQueue();
    second->ProcessAttachQueue();
    EXPECT_EQ(UpdateOnce(*first, log), (Log{"Stays:update", "Moves:update"}));
    EXPECT_TRUE(UpdateOnce(*second, log).empty());
}

TEST(SceneBookkeepingTest, AddingARootTwiceKeepsOne)
{
    const auto scene = Scene::Create("Bookkeeping_Twice");
    const auto object = GameObject::Create("Object");
    scene->AddRootGameObject(object);
    scene->AddRootGameObject(object);
    EXPECT_EQ(scene->GetRootGameObjectCount(), 1u);
}

TEST(SceneBookkeepingTest, DestroyingManyRootsKeepsTheOthersInOrder)
{
    Log log; // before the scene, whose end still writes to it
    const auto scene = Scene::Create("Bookkeeping_Destroy");
    std::vector<GameObject::Ptr> objects;
    for (int i = 0; i < 20; ++i)
    {
        objects.push_back(AddLogging(*scene, std::to_string(i), log)->GetGameObject().shared_from_this());
    }
    // A child goes with its parent, whichever of the two is destroyed first
    const auto child = GameObject::Create("Child");
    child->AddComponent<LoggingComponent>()->log = &log;
    objects[4]->AddChild(child);
    scene->ProcessAttachQueue();
    for (int i = 0; i < 20; ++i)
    {
        if (i % 5 != 0)
        {
            objects[static_cast<std::size_t>(i)]->Destroy();
        }
    }
    child->Destroy();
    scene->ProcessDestroyed();

    std::vector<std::string> names;
    for (const auto &root : scene->GetRootGameObjects())
    {
        names.push_back(root->GetName());
    }
    EXPECT_EQ(names, (std::vector<std::string>{"0", "5", "10", "15"}));
    EXPECT_EQ(UpdateOnce(*scene, log), (Log{"0:update", "5:update", "10:update", "15:update"}));
    EXPECT_TRUE(child->IsTornDown());
    EXPECT_EQ(child->GetScene(), nullptr);
}

TEST(SceneBookkeepingTest, AClearedSceneCanBeFilledAgain)
{
    Log log; // before the scene, whose end still writes to it
    const auto scene = Scene::Create("Bookkeeping_Clear");
    AddLogging(*scene, "Old", log);
    scene->ProcessAttachQueue();
    AddLogging(*scene, "Pending", log);
    scene->Clear();
    AddLogging(*scene, "New", log);
    scene->ProcessAttachQueue();
    EXPECT_EQ(UpdateOnce(*scene, log), (Log{"New:update"}));
}

TEST(SceneBookkeepingTest, FindingByNameReturnsTheFirstInTraversalOrder)
{
    const auto scene = Scene::Create("Bookkeeping_Find");
    const auto parent = GameObject::Create("Parent");
    const auto nested = GameObject::Create("Same");
    const auto root = GameObject::Create("Same");
    parent->AddChild(nested);
    scene->AddRootGameObjects({parent, root});
    EXPECT_EQ(scene->FindGameObject("Same"), nested);
    EXPECT_EQ(scene->FindGameObjectByUUID(root->GetUUID()), root);
    EXPECT_EQ(scene->FindGameObject("Nobody"), nullptr);
}
