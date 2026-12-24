// Issue #563 (docs/entities.html#editor): what the editor protocol says of a store's entities, and setting a value from there.

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "engine/ecs/BuiltIn.hpp"
#include "engine/ecs/Entities.hpp"
#include "engine/ecs/EntityInspection.hpp"

using namespace N2Engine::ECS;
using Json = nlohmann::json;

namespace
{
    struct Boiler
    {
        float degrees = 20.0f;
        std::int32_t steps = 1;
        Entity feeds{};
        static ComponentDesc Describe()
        {
            return {.name = "Boiler",
                    .fields = {{"degrees", FieldKind::Float, offsetof(Boiler, degrees)},
                               {"steps", FieldKind::Int, offsetof(Boiler, steps)},
                               {"feeds", FieldKind::Entity, offsetof(Boiler, feeds)}}};
        }
    };

    Json TypeCalled(const Json &types, const std::string &name)
    {
        for (const Json &type : types.at("types"))
        {
            if (type.at("typeName") == name)
            {
                return type;
            }
        }
        return nullptr;
    }
}

TEST(EntityInspectionTest, AHandleIsATextAndBack)
{
    const Entity entity{.slot = 12, .generation = 3};
    EXPECT_EQ(EntityToText(entity), "12:3");
    EXPECT_EQ(EntityFromText("12:3"), entity);
    for (const char *bad : {"", ":", "12", "12:", ":3", "12:0", "12:3 ", " 12:3", "-1:3", "1:2:3", "99999999999:1", "a:b"})
    {
        EXPECT_FALSE(EntityFromText(bad).has_value()) << bad;
    }
}

TEST(EntityInspectionTest, ATypeIsDescribedAsAnInspectorShowsIt)
{
    (void)IdOf<Boiler>();
    const Json types = DescribeTypes();

    const Json position = TypeCalled(types, "Position");
    ASSERT_TRUE(position.is_object());
    EXPECT_EQ(position.at("whole"), true);
    EXPECT_EQ(position.at("defaults"), (Json{{"x", 0.0}, {"y", 0.0}, {"z", 0.0}}));
    ASSERT_EQ(position.at("fields").size(), 1u);
    EXPECT_EQ(position.at("fields")[0].at("kind"), "Vector3");

    const Json look = TypeCalled(types, "Look");
    ASSERT_TRUE(look.is_object());
    EXPECT_EQ(look.at("fields")[0].at("kind"), "AssetRef");
    EXPECT_EQ(look.at("fields")[0].at("assetType"), "Mesh");
    EXPECT_EQ(look.at("fields")[1].at("assetType"), "Material");

    const Json sprite = TypeCalled(types, "Sprite");
    ASSERT_TRUE(sprite.is_object());
    EXPECT_EQ(sprite.at("fields")[0].at("assetType"), "Texture");
    EXPECT_EQ(sprite.at("defaults").at("size"), (Json{{"x", 1.0}, {"y", 1.0}}));

    const Json boiler = TypeCalled(types, "Boiler");
    ASSERT_TRUE(boiler.is_object());
    EXPECT_EQ(boiler.at("whole"), false);
    EXPECT_EQ(boiler.at("defaults"), (Json{{"degrees", 20.0}, {"steps", 1}})) << "a handle is in no file";
    EXPECT_EQ(boiler.at("fields")[2].at("readOnly"), true);
    EXPECT_EQ(boiler.at("fields")[2].at("typeName"), "entity");
}

TEST(EntityInspectionTest, AListHasTheSetsAndTheFirstHandles)
{
    const auto none = ListEntities(nullptr, {"Position"}, 10);
    ASSERT_TRUE(none.has_value());
    EXPECT_EQ(none->at("total"), 0);
    EXPECT_TRUE(none->at("sets").empty());

    Entities store;
    AddBuiltInSystems(store);
    store.Create(EntityTemplate().With<Position>(), 3);
    std::vector<Entity> hot;
    store.Create(EntityTemplate().With<Position>().With<Boiler>(), 5, &hot);
    const auto all = ListEntities(&store, {}, 100);
    ASSERT_TRUE(all.has_value());
    EXPECT_EQ(all->at("total"), 8);
    EXPECT_EQ(all->at("matching"), 8);
    EXPECT_EQ(all->at("open"), true);
    EXPECT_EQ(all->at("entities").size(), 8u);
    EXPECT_FALSE(all->at("systems").empty());
    ASSERT_EQ(all->at("sets").size(), 2u);
    EXPECT_EQ(all->at("sets")[0], (Json{{"components", {"Boiler", "Position"}}, {"count", 5}}));

    const auto some = ListEntities(&store, {"Boiler"}, 2);
    ASSERT_TRUE(some.has_value());
    EXPECT_EQ(some->at("total"), 8);
    EXPECT_EQ(some->at("matching"), 5);
    EXPECT_EQ(some->at("sets").size(), 1u);
    ASSERT_EQ(some->at("entities").size(), 2u);
    EXPECT_EQ(some->at("entities")[0], EntityToText(hot[0]));

    const auto wrong = ListEntities(&store, {"Boyler"}, 2);
    ASSERT_FALSE(wrong.has_value());
    EXPECT_EQ(wrong.error(), "There is no entity component 'Boyler'");
}

TEST(EntityInspectionTest, AnEntityIsDescribedAndAValueIsSetAllOrNothing)
{
    Entities store;
    const Entity other = store.Create(EntityTemplate().With<Position>());
    const Entity entity = store.Create(EntityTemplate().With<Position>().With(Boiler{.feeds = other}));

    const Json before = DescribeEntity(store, entity);
    EXPECT_EQ(before.at("entity"), EntityToText(entity));
    EXPECT_EQ(before.at("components").at("Boiler"),
              (Json{{"degrees", 20.0}, {"steps", 1}, {"feeds", EntityToText(other)}}));

    ASSERT_TRUE(SetEntityValue(store, entity, "Boiler", {{"degrees", 80}}).has_value());
    EXPECT_EQ(store.Get<Boiler>(entity)->degrees, 80.0f);
    EXPECT_EQ(store.Get<Boiler>(entity)->feeds, other) << "what is not named stays";
    ASSERT_TRUE(SetEntityValue(store, entity, "Position", {{"y", 4}}).has_value());
    EXPECT_EQ(store.Get<Position>(entity)->y, 4.0f);

    const auto wrong = SetEntityValue(store, entity, "Boiler", {{"degrees", 5}, {"steps", "many"}, {"nope", 1}});
    ASSERT_FALSE(wrong.has_value());
    EXPECT_NE(wrong.error().find("steps"), std::string::npos) << wrong.error();
    EXPECT_NE(wrong.error().find("nope"), std::string::npos) << wrong.error();
    EXPECT_EQ(store.Get<Boiler>(entity)->degrees, 80.0f) << "nothing of it is set";

    // One that is not there is added, with its defaults
    ASSERT_TRUE(SetEntityValue(store, other, "Boiler", true).has_value());
    EXPECT_EQ(store.Get<Boiler>(other)->degrees, 20.0f);

    EXPECT_FALSE(SetEntityValue(store, entity, "Boyler", true).has_value());
    store.SetOpen(false);
    EXPECT_FALSE(SetEntityValue(store, entity, "Boiler", {{"degrees", 1}}).has_value()) << "a session decides";
    store.SetOpen(true);
    store.Destroy(entity);
    EXPECT_FALSE(SetEntityValue(store, entity, "Boiler", {{"degrees", 1}}).has_value());
}
