// Issue #563 (docs/entities.html#objects): objects with an EntityObject become entities when their scene runs, with what is
// under them, before anything of theirs attaches. And the JSON form of an entity component's values.

#include <gtest/gtest.h>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include <math/Quaternion.hpp>
#include <math/Vector3.hpp>

#include "../rendering/MeshTestSupport.hpp"
#include "engine/GameObjectScene.hpp"
#include "engine/Positionable.hpp"
#include "engine/ecs/BuiltIn.hpp"
#include "engine/ecs/Entities.hpp"
#include "engine/ecs/EntityJson.hpp"
#include "engine/ecs/EntityObject.hpp"
#include "engine/network/NetworkObject.hpp"
#include "engine/rendering/MeshRenderer.hpp"
#include "engine/rendering/Sprite2D.hpp"
#include "engine/serialization/ComponentSerializer.hpp"

using namespace N2Engine;
using namespace N2Engine::ECS;
using Math::Quaternion;
using Math::Vector3;
using MeshTestSupport::WarningCapture;
using Json = nlohmann::json;

namespace
{
    struct Kiln
    {
        float degrees = 20.0f;
        std::int32_t steps = 1;
        std::uint8_t on = 0;
        Entity friendOfIt{};
        float push[3]{};
        static ComponentDesc Describe()
        {
            return {.name = "Kiln",
                    .fields = {{"degrees", ECS::FieldKind::Float, offsetof(Kiln, degrees)},
                               {"steps", ECS::FieldKind::Int, offsetof(Kiln, steps)},
                               {"on", ECS::FieldKind::Bool, offsetof(Kiln, on)},
                               {"friendOfIt", ECS::FieldKind::Entity, offsetof(Kiln, friendOfIt)},
                               {"push", ECS::FieldKind::Vector3, offsetof(Kiln, push)}}};
        }
    };

    /// Counts its callbacks, and can do something when it attaches
    class Probe final : public SerializableComponent
    {
    public:
        explicit Probe(GameObject &object) : SerializableComponent(object)
        {
            RegisterGameObjectRef("other", other);
            RegisterComponentRef("probe", probe);
        }
        [[nodiscard]] std::string GetTypeName() const override { return "EntityObjectProbe"; }
        void OnAttach() override
        {
            ++attached;
            if (onAttach)
            {
                std::exchange(onAttach, {})();
            }
        }
        void OnDestroy() override { ++destroyed; }

        GameObject *other = nullptr;
        Probe *probe = nullptr;
        std::function<void()> onAttach;
        static inline int attached = 0;
        static inline int destroyed = 0;
    };

    class EntityObjectTest : public ::testing::Test
    {
    protected:
        void SetUp() override
        {
            Probe::attached = 0;
            Probe::destroyed = 0;
            static_cast<void>(IdOf<Kiln>()); // a scene knows it by name, so it has to be registered before one uses it
        }
        static GameObject::Ptr NewObject(const std::string &name, const Vector3 &at = Vector3::Zero)
        {
            const auto object = GameObject::Create(name);
            object->CreatePositionable();
            object->GetPositionable()->SetPosition(at);
            return object;
        }
        static GameObject::Ptr NewEntityObject(const std::string &name, const Vector3 &at = Vector3::Zero,
                                               Json components = Json::object())
        {
            const auto object = NewObject(name, at);
            object->AddComponent<EntityObject>()->SetComponents(std::move(components));
            return object;
        }
        /// The one entity with a Kiln of that many degrees
        [[nodiscard]] Entity With(const float degrees) const
        {
            for (const Entity entity : scene->GetEntities()->With(std::vector{IdOf<Kiln>()}))
            {
                if (scene->GetEntities()->Get<Kiln>(entity)->degrees == degrees)
                {
                    return entity;
                }
            }
            ADD_FAILURE() << "no Kiln of " << degrees;
            return {};
        }

        std::unique_ptr<Scene> scene = Scene::Create("EntityObjects");
    };

    std::vector<std::byte> BytesOf(const ComponentDesc &desc) { return desc.defaults; }
}

TEST_F(EntityObjectTest, AnObjectAndWhatIsUnderItBecomeEntities)
{
    const auto body = NewEntityObject("Body", {10, 0, 0}, {{"Kiln", {{"degrees", 50}}}});
    body->GetPositionable()->SetRotation(Quaternion::FromAxisAngle({0, 0, 1}, Math::Constants::HALF_PI));
    body->GetPositionable()->SetScale({2, 2, 2});
    auto *mesh = body->AddComponent<Rendering::MeshRenderer>();
    mesh->SetMesh(Rendering::Mesh::GetBuiltin(Rendering::BuiltinMesh::Cube));
    const auto arm = NewObject("Arm");
    body->AddChild(arm, false);
    arm->GetPositionable()->SetLocalPosition({1, 0, 0});
    const auto hand = NewEntityObject("Hand", {}, {{"Kiln", {{"degrees", 7}}}, {"Velocity", {0, 1, 0}}});
    arm->AddChild(hand, false);
    hand->GetPositionable()->SetLocalPosition({0, 3, 0});
    scene->AddRootGameObject(body);
    const Vector3 handAt = hand->GetPositionable()->GetPosition();
    scene->ProcessAttachQueue();

    EXPECT_TRUE(scene->GetRootGameObjects().empty());
    ASSERT_NE(scene->GetEntities(), nullptr);
    Entities &store = *scene->GetEntities();
    EXPECT_EQ(store.Count(), 3u);
    const Entity bodyEntity = With(50);
    EXPECT_FLOAT_EQ(store.Get<Position>(bodyEntity)->x, 10.0f);
    EXPECT_FLOAT_EQ(store.Get<Scale>(bodyEntity)->y, 2.0f);
    EXPECT_NEAR(store.Get<Rotation>(bodyEntity)->z, std::sqrt(0.5f), 1e-5f);
    EXPECT_EQ(store.Get<Look>(bodyEntity)->mesh, Rendering::Mesh::GetBuiltinUUID(Rendering::BuiltinMesh::Cube));
    EXPECT_FALSE(store.Has<Parent>(bodyEntity));
    EXPECT_EQ(store.Get<Kiln>(bodyEntity)->steps, 1) << "its default";

    const Entity handEntity = With(7);
    ASSERT_TRUE(store.Has<Parent>(handEntity));
    const Entity armEntity = store.Get<Parent>(handEntity)->entity;
    EXPECT_EQ(store.Get<Parent>(armEntity)->entity, bodyEntity);
    EXPECT_FLOAT_EQ(store.Get<Parent>(handEntity)->position.y, 3.0f);
    EXPECT_FALSE(store.Has<Look>(handEntity));
    EXPECT_NEAR(store.Get<Position>(handEntity)->x, handAt.x, 1e-4f);
    EXPECT_NEAR(store.Get<Position>(handEntity)->y, handAt.y, 1e-4f);

    // It follows, and goes with it
    store.Get<Position>(bodyEntity)->z = 5.0f;
    scene->RunEntitySystems(SystemStage::Fixed, 0.0f);
    EXPECT_FLOAT_EQ(store.Get<Position>(handEntity)->z, 5.0f);
    store.Destroy(bodyEntity);
    scene->RunEntitySystems(SystemStage::Fixed, 0.0f);
    EXPECT_EQ(store.Count(), 0u);
}

TEST_F(EntityObjectTest, ASprite2DBecomesASprite)
{
    const auto bird = NewEntityObject("Bird", {}, {{"Kiln", {{"degrees", 1}}}, {"Sprite", {{"circle", true}}}});
    auto *const flat = bird->AddComponent<Rendering::Sprite2D>();
    flat->SetSize({2, 3});
    flat->SetPivot({0, 1});
    flat->SetRegion({0.5f, 0}, {0.25f, 1});
    flat->SetColor(Common::Color{1.0f, 0.5f, 0.0f, 1.0f});
    flat->SetSortingOrder(-4);
    flat->SetFlipY(true);
    flat->SetBlendMode(Rendering::SpriteBlend::Additive);
    const auto star = NewEntityObject("Star", {}, {{"Kiln", {{"degrees", 2}}}});
    auto *const other = star->AddComponent<Rendering::Sprite2D>();
    other->SetShape(Rendering::Shape2D::Triangle);
    other->SetSaturation(0.0f);
    scene->AddRootGameObjects({bird, star});
    const WarningCapture warnings;
    scene->ProcessAttachQueue();

    const Entities &store = *scene->GetEntities();
    const auto *const sprite = store.Get<Sprite>(With(1));
    ASSERT_NE(sprite, nullptr);
    EXPECT_FLOAT_EQ(sprite->size.y, 3.0f);
    EXPECT_FLOAT_EQ(sprite->pivot.y, 1.0f);
    EXPECT_FLOAT_EQ(sprite->regionOffset.x, 0.5f);
    EXPECT_FLOAT_EQ(sprite->regionSize.x, 0.25f);
    EXPECT_EQ(sprite->sortingOrder, -4);
    EXPECT_FALSE(sprite->flipX);
    EXPECT_TRUE(sprite->flipY);
    EXPECT_TRUE(sprite->additive);
    EXPECT_TRUE(sprite->circle) << "from the EntityObject, field by field";
    EXPECT_FLOAT_EQ(store.Get<Tint>(With(1))->g, 0.5f);
    EXPECT_TRUE(store.Has<Sprite>(With(2)));
    EXPECT_EQ(warnings.messages.size(), 2u);
    EXPECT_TRUE(warnings.Mentions("'Star' became an entity without its Sprite2D's shape"));
    EXPECT_TRUE(warnings.Mentions("without its Sprite2D's saturation and flash"));
}

TEST_F(EntityObjectTest, WhatIsLostIsSaidOnceForEachKind)
{
    const auto folder = NewObject("Folder", {0, 5, 0});
    for (int i = 0; i < 3; ++i)
    {
        const auto rock = NewEntityObject("Rock" + std::to_string(i));
        rock->AddComponent<Probe>();
        rock->AddComponent<Probe>()->SetActive(false);
        folder->AddChild(rock, false);
    }
    scene->AddRootGameObject(folder);
    const WarningCapture warnings;
    scene->ProcessAttachQueue();
    ASSERT_EQ(warnings.messages.size(), 1u);
    EXPECT_TRUE(warnings.Mentions("'Rock0' became an entity without its EntityObjectProbe"));
    EXPECT_EQ(scene->GetEntities()->Count(), 3u);
    EXPECT_EQ(scene->GetRootGameObjectCount(), 1u) << "the folder is an ordinary object";
    EXPECT_TRUE(folder->GetChildren().empty());
    const Entity rock = scene->GetEntities()->With(std::vector{IdOf<Position>()}).front();
    EXPECT_FLOAT_EQ(scene->GetEntities()->Get<Position>(rock)->y, 5.0f) << "where it is in the world";
    EXPECT_FALSE(scene->GetEntities()->Has<Parent>(rock));
    EXPECT_EQ(Probe::attached, 0);
    EXPECT_EQ(Probe::destroyed, 0) << "nothing began, so nothing ends";
}

TEST_F(EntityObjectTest, OneThatWasAnObjectAlreadyIsTornDown)
{
    const auto object = NewObject("Late");
    object->AddComponent<Probe>();
    scene->AddRootGameObject(object);
    scene->ProcessAttachQueue();
    EXPECT_EQ(Probe::attached, 1);
    object->AddComponent<EntityObject>();
    scene->ProcessAttachQueue();
    EXPECT_EQ(Probe::destroyed, 1);
    EXPECT_TRUE(scene->GetRootGameObjects().empty());
    EXPECT_EQ(scene->GetEntities()->Count(), 1u);
    EXPECT_EQ(scene->CountAuthoredEntities(), 0u) << "the scene began without it";
}

TEST_F(EntityObjectTest, OneMadeByAnOnAttachBecomesAnEntityBeforeItsOwn)
{
    const auto maker = NewObject("Maker");
    maker->AddComponent<Probe>()->onAttach = [this]
    {
        const auto made = NewEntityObject("Made");
        made->AddComponent<Probe>();
        scene->AddRootGameObject(made);
    };
    maker->AddComponent<Probe>();
    scene->AddRootGameObject(maker);
    scene->ProcessAttachQueue();
    EXPECT_EQ(Probe::attached, 2) << "the maker's two";
    EXPECT_EQ(scene->GetEntities()->Count(), 1u);
    EXPECT_EQ(scene->GetRootGameObjectCount(), 1u);
}

TEST_F(EntityObjectTest, ReferencesToItAreCleared)
{
    const auto gone = NewEntityObject("Gone");
    const auto stays = NewObject("Stays");
    auto *holder = stays->AddComponent<Probe>();
    holder->other = gone.get();
    holder->probe = gone->AddComponent<Probe>();
    const auto second = NewObject("Second");
    auto *other = second->AddComponent<Probe>();
    other->other = stays.get();
    other->probe = holder;
    scene->AddRootGameObjects({gone, stays, second});
    scene->ProcessAttachQueue();
    EXPECT_EQ(holder->other, nullptr);
    EXPECT_EQ(holder->probe, nullptr);
    EXPECT_EQ(other->other, stays.get());
    EXPECT_EQ(other->probe, holder);
}

TEST_F(EntityObjectTest, WhatIsSwitchedOffMakesNone)
{
    const auto hidden = NewEntityObject("Hidden");
    hidden->SetActive(false);
    const auto parent = NewEntityObject("Parent");
    const auto child = NewObject("Child");
    parent->AddChild(child, false);
    child->AddChild(NewObject("Grandchild"), false);
    child->SetActive(false);
    const auto plain = NewEntityObject("Plain");
    plain->GetComponent<EntityObject>()->SetActive(false);
    scene->AddRootGameObjects({hidden, parent, plain});
    scene->ProcessAttachQueue();
    EXPECT_EQ(scene->GetEntities()->Count(), 1u);
    ASSERT_EQ(scene->GetRootGameObjectCount(), 1u);
    EXPECT_EQ(scene->GetRootGameObjects().front(), plain) << "its component is off, so it is an object";
}

TEST_F(EntityObjectTest, ANetworkObjectOrAnEditedSceneStays)
{
    const auto object = NewEntityObject("Tank");
    const auto turret = NewObject("Turret");
    turret->AddComponent<Network::NetworkObject>();
    object->AddChild(turret, false);
    scene->AddRootGameObject(object);
    {
        const WarningCapture warnings;
        scene->ProcessAttachQueue();
        EXPECT_TRUE(warnings.Mentions("'Tank': 'Turret' has a NetworkObject"));
    }
    EXPECT_EQ(scene->GetRootGameObjectCount(), 1u);
    EXPECT_EQ(scene->GetEntities(), nullptr);

    const auto edited = Scene::Create("Edited");
    edited->SetEditMode(true);
    edited->AddRootGameObject(NewEntityObject("Shown"));
    edited->ProcessAttachQueue();
    EXPECT_EQ(edited->GetRootGameObjectCount(), 1u);
}

TEST_F(EntityObjectTest, WrongComponentsAreSaidAndTheRestIsMade)
{
    scene->AddRootGameObject(NewEntityObject("Odd", {1, 0, 0}, {{"Kiln", {{"degrees", "hot"}, {"steps", 4}, {"colour", 1}}},
                                                                {"Nobody.Has", true},
                                                                {"Position", {5, 5, 5}},
                                                                {"Tint", true}}));
    scene->AddRootGameObject(NewEntityObject("List", {}, Json::array({"Kiln"})));
    const WarningCapture warnings;
    scene->ProcessAttachQueue();
    EXPECT_EQ(warnings.messages.size(), 5u);
    EXPECT_TRUE(warnings.Mentions("'Odd': Kiln.degrees takes a number"));
    EXPECT_TRUE(warnings.Mentions("'Odd': Kiln has no field 'colour'"));
    EXPECT_TRUE(warnings.Mentions("'Odd': there is no entity component Nobody.Has"));
    EXPECT_TRUE(warnings.Mentions("'Odd': Position comes from the object's transform"));
    EXPECT_TRUE(warnings.Mentions("'List': components must be an object"));
    const Entities &store = *scene->GetEntities();
    EXPECT_EQ(store.Count(), 2u);
    const Entity odd = With(20);
    EXPECT_EQ(store.Get<Kiln>(odd)->steps, 4);
    EXPECT_FLOAT_EQ(store.Get<Position>(odd)->x, 1.0f);
    EXPECT_TRUE(store.Has<Tint>(odd));
}

TEST_F(EntityObjectTest, ASceneFileKeepsTheObjectAndItsComponents)
{
    scene->AddRootGameObject(NewEntityObject("Saved", {1, 2, 3}, {{"Kiln", {{"degrees", 50}}}}));
    const auto loaded = Scene::FromJSON(scene->Serialize());
    ASSERT_NE(loaded, nullptr);
    ASSERT_EQ(loaded->GetRootGameObjectCount(), 1u);
    EXPECT_EQ(loaded->GetRootGameObjects().front()->GetComponent<EntityObject>()->GetComponents()["Kiln"]["degrees"], 50);
    loaded->ProcessAttachQueue();
    EXPECT_EQ(loaded->GetEntities()->CountWith(std::vector{IdOf<Kiln>()}), 1u);
    EXPECT_EQ(loaded->CountAuthoredEntities(), 1u);
}

TEST(EntityJsonTest, EveryKindGoesThereAndBack)
{
    const ComponentDesc &kiln = ComponentTypes::Get(IdOf<Kiln>());
    std::vector<std::byte> bytes = BytesOf(kiln);
    EXPECT_TRUE(SetFromJson(kiln, true, bytes).empty());
    EXPECT_EQ(ToJson(kiln, bytes), Json({{"degrees", 20}, {"steps", 1}, {"on", false}, {"push", {{"x", 0}, {"y", 0}, {"z", 0}}}}))
        << "an entity is not in it";
    const Json value{{"degrees", 0.5}, {"steps", -3}, {"on", true}, {"push", {{"x", 1}, {"y", 2}, {"z", 3}}}};
    EXPECT_TRUE(SetFromJson(kiln, value, bytes).empty());
    EXPECT_EQ(ToJson(kiln, bytes), value);
    EXPECT_TRUE(SetFromJson(kiln, {{"push", {{"y", 9}}}}, bytes).empty());
    EXPECT_EQ(ToJson(kiln, bytes)["push"], Json({{"x", 1}, {"y", 9}, {"z", 3}})) << "what is not named stays";

    const ComponentDesc &tint = ComponentTypes::Get(IdOf<Tint>());
    bytes = BytesOf(tint);
    EXPECT_TRUE(SetFromJson(tint, {1, 0.5, 0, 1}, bytes).empty());
    EXPECT_EQ(ToJson(tint, bytes), Json({{"r", 1}, {"g", 0.5}, {"b", 0}, {"a", 1}}));

    const ComponentDesc &look = ComponentTypes::Get(IdOf<Look>());
    bytes = BytesOf(look);
    EXPECT_TRUE(SetFromJson(look, {{"mesh", "Cube"}}, bytes).empty());
    EXPECT_EQ(ToJson(look, bytes)["mesh"], "Cube");
    EXPECT_EQ(ToJson(look, bytes)["material"], "");
}

TEST(EntityJsonTest, WhatIsWrongIsNamed)
{
    const ComponentDesc &kiln = ComponentTypes::Get(IdOf<Kiln>());
    const auto wrong = [](const ComponentDesc &desc, const Json &value)
    {
        std::vector<std::byte> bytes = BytesOf(desc);
        const std::vector<std::string> all = SetFromJson(desc, value, bytes);
        EXPECT_EQ(bytes, BytesOf(desc)) << value;
        return all.size() == 1 ? all.front() : std::to_string(all.size()) + " problems";
    };
    EXPECT_EQ(wrong(kiln, 5), "Kiln takes an object with its fields, or true");
    EXPECT_EQ(wrong(kiln, {{"on", 1}}), "Kiln.on takes true or false");
    EXPECT_EQ(wrong(kiln, {{"degrees", 1e60}}), "Kiln.degrees takes numbers that are finite");
    EXPECT_EQ(wrong(kiln, {{"push", Json::array({1, 2})}}), "Kiln.push takes 3 numbers");
    EXPECT_EQ(wrong(kiln, {{"push", {{"w", 2}}}}), "Kiln.push takes a number for each of the letters xyz");
    EXPECT_EQ(wrong(kiln, {{"friendOfIt", 3}}), "Kiln.friendOfIt is an entity, which a file cannot name");
    const ComponentDesc &look = ComponentTypes::Get(IdOf<Look>());
    EXPECT_EQ(wrong(look, {{"mesh", "res://nobody.obj"}}), "Look.mesh names an asset that is not there, 'res://nobody.obj'");
    EXPECT_EQ(wrong(look, {{"mesh", 4}}), "Look.mesh takes a text, the path of an asset");
}
