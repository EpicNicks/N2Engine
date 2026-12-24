// The Crowd component from Lua (issue #563, docs/entities.html#crowd).

#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <vector>

#include "engine/GameObjectScene.hpp"
#include "engine/ecs/BuiltIn.hpp"
#include "engine/ecs/Entities.hpp"
#include "engine/rendering/Crowd.hpp"
#include "engine/scripting/LuaHandles.hpp"
#include "engine/scripting/LuaRuntime.hpp"

using namespace N2Engine;
using namespace N2Engine::Scripting;

namespace
{
    std::string ErrorOf(const std::string &code)
    {
        EXPECT_TRUE(LuaRuntime::Instance().Initialize());
        const sol::protected_function_result result =
            LuaRuntime::Instance().GetState().safe_script(code, sol::script_pass_on_error);
        if (result.valid())
        {
            return {};
        }
        const sol::error error = result;
        return error.what();
    }
}

TEST(LuaCrowdTest, AScriptCanSetEveryField)
{
    EXPECT_EQ(ErrorOf(R"(
        local crowd = GameObject.Create('LuaCrowd'):AddComponent('Crowd')
        for name, value in pairs({
            StartCount = 3, MaxCount = 50, Lifetime = 2.5, Components = 'Tint', Seed = 9, SortingOrder = 4,
            Facing = 'Upright', BlendMode = 'Additive' }) do
            crowd['Set' .. name](crowd, value)
            assert(crowd['Get' .. name](crowd) == value, name)
        end
        crowd:SetArea(Vector3(1, 2, 3))
        assert(crowd:GetArea().z == 3)
        crowd:SetVelocity(Vector3(4, 5, 6))
        assert(crowd:GetVelocity().x == 4)
        crowd:SetVelocitySpread(Vector3(7, 8, 9))
        assert(crowd:GetVelocitySpread().y == 8)
        crowd:SetSize(Vector2(2, 3))
        assert(crowd:GetSize().y == 3)
        crowd:SetColor(Color.Red)
        assert(crowd:GetColor().r == 1 and crowd:GetColor().g == 0)
        crowd:SetTexture(nil)
        assert(crowd:GetMesh() == nil and crowd:GetFaceVelocity() == false)
        crowd:SetMesh('Cube')
        crowd:SetFaceVelocity(true)
        assert(crowd:GetMesh() == 'Cube' and crowd:GetFaceVelocity())
        crowd:SetMaterial(1, nil)
        assert(crowd:GetMaterial(1) == nil and crowd:GetMaterial(9) == nil)
        assert(not pcall(crowd.SetMesh, crowd, 'Cub') and crowd:GetMesh() == 'Cube')
        assert(not pcall(crowd.SetMaterial, crowd, 0, nil))
        crowd:SetMesh(nil)
        assert(crowd:GetMesh() == nil)
        assert(crowd:Spawn(5) == 0 and crowd:GetCount() == 0, 'in no scene')
    )"), "");
    EXPECT_NE(ErrorOf("GameObject.Create('c'):AddComponent('Crowd'):SetFacing('Sideways')").find("Camera, Upright, Ground"),
              std::string::npos);
}

TEST(LuaCrowdTest, SpawnsWithWhatSetComponentSays)
{
    const auto scene = Scene::Create("LuaCrowdScene");
    const auto object = GameObject::Create("LuaCrowd");
    auto *crowd = object->AddComponent<Rendering::Crowd>();
    crowd->SetStartCount(0);
    scene->AddRootGameObject(object);
    scene->ProcessAttachQueue();
    ASSERT_TRUE(LuaRuntime::Instance().Initialize());
    LuaRuntime::Instance().GetState()["crowdObject"] = GameObjectRef(*object);
    EXPECT_EQ(ErrorOf(R"(
        local crowd = crowdObject:GetComponent('Crowd')
        crowd:SetComponent('Tint', { value = Color(1, 0.5, 0, 1) })
        crowd:SetComponent('Scale')
        assert(crowd:Spawn(4, Vector3(0, 10, 0)) == 4 and crowd:GetCount() == 4)
    )"), "");
    ECS::Entities &store = scene->GetOrCreateEntities();
    const std::vector types{ECS::IdOf<ECS::Tint>(), ECS::IdOf<ECS::Scale>(), ECS::IdOf<ECS::Position>()};
    ASSERT_EQ(store.CountWith(types), 4u);
    const auto chunks = store.Chunks(types);
    EXPECT_EQ(chunks.at(0).Read<ECS::Tint>()[0].g, 0.5f);
    EXPECT_EQ(chunks.at(0).Read<ECS::Position>()[0].y, 10.0f);

    const auto error = [](const std::string &call)
    { return ErrorOf("crowdObject:GetComponent('Crowd'):SetComponent(" + call + ")"); };
    EXPECT_NE(error("'Nobody'").find("no entity component 'Nobody'"), std::string::npos);
    EXPECT_NE(error("'Tint', { hue = 1 }").find("it takes a Color"), std::string::npos);
    EXPECT_NE(error("'Tint', { value = 1 }").find("Tint.value"), std::string::npos);
    EXPECT_NE(error("'Position', {}").find("own settings"), std::string::npos);
    EXPECT_EQ(ErrorOf("crowdObject:GetComponent('Crowd'):Clear() crowdObject = nil"), "");
    EXPECT_EQ(store.Count(), 0u);
}
