#include <gtest/gtest.h>

#include <string>
#include <tuple>

#include "engine/GameObjectScene.hpp"
#include "engine/Positionable.hpp"
#include "engine/physics/BoxCollider.hpp"
#include "engine/physics/Rigidbody.hpp"
#include "engine/physics2d/Collider2D.hpp"
#include "engine/physics2d/Rigidbody2D.hpp"
#include "engine/scripting/LuaRuntime.hpp"

// Issue #478: a collider or a rigidbody gives its object a positionable when AddComponent makes it, not only when it
// attaches, so GetPositionable() is there for the next line of a script. These hold in every build: no physics backend,
// world or scene is involved.

using namespace N2Engine;
using Scripting::LuaRuntime;

class PositionableOnAddTest : public ::testing::TestWithParam<const char *>
{
protected:
    static void SetUpTestSuite() { ASSERT_TRUE(LuaRuntime::Instance().Initialize()); }
};

TEST_P(PositionableOnAddTest, GetPositionableWorksRightAfterAddComponentInAScript)
{
    auto &lua = LuaRuntime::Instance().GetState();
    lua["positionable_type"] = std::string(GetParam());
    const sol::protected_function_result result = lua.safe_script(R"(
        local go = GameObject.Create('PositionableOnAdd')
        local before = go:GetPositionable()
        go:AddComponent(positionable_type)
        local positionable = go:GetPositionable()
        if positionable == nil then
            return before == nil, false, 0
        end
        positionable:SetPosition(Vector3(1, 2, 3))
        return before == nil, true, go:GetPositionable():GetPosition().y
    )", sol::script_pass_on_error);
    lua["positionable_type"] = sol::lua_nil;
    if (!result.valid())
    {
        // Copy-initialised: MSVC finds sol::error(result) ambiguous
        const sol::error error = result;
        FAIL() << error.what();
    }
    const auto [noneBefore, there, y] = result.get<std::tuple<bool, bool, float>>();
    EXPECT_TRUE(noneBefore) << "GameObject.Create itself makes no positionable";
    ASSERT_TRUE(there);
    EXPECT_FLOAT_EQ(y, 2.0f);
}

INSTANTIATE_TEST_SUITE_P(PhysicsComponents, PositionableOnAddTest,
                         ::testing::Values("Rigidbody", "BoxCollider", "SphereCollider", "CapsuleCollider", "Rigidbody2D",
                                           "BoxCollider2D", "CircleCollider2D", "PolygonCollider2D"),
                         [](const ::testing::TestParamInfo<const char *> &info) { return std::string(info.param); });

TEST(PositionableOnAddLoadTest, LoadingAnObjectKeepsItsSavedPose)
{
    const auto saved = GameObject::Create("SavedPose");
    saved->AddComponent<Physics::Rigidbody>();
    saved->AddComponent<Physics::BoxCollider>();
    saved->AddComponent<Physics2D::Rigidbody2D>();
    saved->AddComponent<Physics2D::BoxCollider2D>();
    ASSERT_NE(saved->GetPositionable(), nullptr);
    saved->GetPositionable()->SetPosition(Math::Vector3(4.0f, -5.0f, 6.0f));

    const auto loaded = GameObject::Deserialize(saved->Serialize());
    ASSERT_NE(loaded, nullptr);
    ASSERT_NE(loaded->GetComponent<Physics2D::BoxCollider2D>(), nullptr);
    ASSERT_NE(loaded->GetPositionable(), nullptr);
    const Math::Vector3 position = loaded->GetPositionable()->GetPosition();
    EXPECT_FLOAT_EQ(position.x, 4.0f);
    EXPECT_FLOAT_EQ(position.y, -5.0f);
    EXPECT_FLOAT_EQ(position.z, 6.0f);
}
