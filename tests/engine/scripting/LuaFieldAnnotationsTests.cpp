#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <math/UUID.hpp>
#include <nlohmann/json.hpp>

#include "engine/GameObjectScene.hpp"
#include "engine/io/ResourceLoader.hpp"
#include "engine/io/ResourcePath.hpp"
#include "engine/io/ResourceUUID.hpp"
#include "engine/scripting/DeclarationEvaluator.hpp"
#include "engine/scripting/LuaComponent.hpp"
#include "engine/scripting/LuaFieldAnnotations.hpp"
#include "engine/scripting/LuaRuntime.hpp"

using namespace N2Engine;
using namespace N2Engine::Scripting;
using nlohmann::json;
namespace fs = std::filesystem;

// A script's ---@field comments (editor protocol 1.45.0): what the inspector learns from them, and the vector and colour
// field types, which a running script gets as their own types

namespace
{
    std::vector<FieldInfo> Annotated(const std::string &source)
    {
        const DeclarationResult declaration = DeclarationEvaluator::Evaluate(source, "annotated.lua");
        EXPECT_TRUE(declaration.errors.empty());
        std::vector<FieldInfo> fields = declaration.ToFieldInfos();
        ApplyLuaFieldAnnotations(fields, declaration, source);
        return fields;
    }

    const FieldInfo &Field(const std::vector<FieldInfo> &fields, const std::string &name)
    {
        const auto found = std::ranges::find(fields, name, &FieldInfo::name);
        if (found == fields.end())
        {
            static const FieldInfo none;
            ADD_FAILURE() << "no field " << name;
            return none;
        }
        return *found;
    }
}

TEST(LuaFieldAnnotationsTest, ALineGivesTypeRangeAndTooltip)
{
    const auto annotations = ParseLuaFieldAnnotations(
        "---@field speed number [0..10.5] Metres a second  \r\n"
        "  ---@field public mode \"walk\" | 'run'|nil # How it moves\n"
        "---@field lives? integer|nil [-1..3]\n"
        "---@field odd number [3..1] a range backwards is only text\n"
        "---@field list number[] not read\n"
        "-- @field spaced number not an annotation\n"
        "---@field speed string the first line wins\n");

    ASSERT_EQ(annotations.size(), 4u);
    EXPECT_EQ(annotations.at("speed").type, "number");
    ASSERT_TRUE(annotations.at("speed").range.has_value());
    EXPECT_DOUBLE_EQ(annotations.at("speed").range->second, 10.5);
    EXPECT_EQ(annotations.at("speed").tooltip, "Metres a second");
    EXPECT_EQ(annotations.at("mode").options, (std::vector<std::string>{"walk", "run"}));
    EXPECT_EQ(annotations.at("mode").tooltip, "How it moves");
    EXPECT_EQ(annotations.at("lives").type, "integer");
    EXPECT_TRUE(annotations.at("lives").range.has_value());
    EXPECT_FALSE(annotations.at("odd").range.has_value());
    EXPECT_EQ(annotations.at("odd").tooltip, "[3..1] a range backwards is only text");
}

TEST(LuaFieldAnnotationsTest, ATooltipThatIsNotUtf8StillMakesJson)
{
    const auto annotations = ParseLuaFieldAnnotations("---@field a number caf\xE9\n");
    EXPECT_NO_THROW((void)json(annotations.at("a").tooltip).dump());
}

TEST(LuaFieldAnnotationsTest, AnAnnotationRefinesTheDeclarationAndNeverContradictsIt)
{
    const auto fields = Annotated(R"LUA(
        ---@field speed number [0..10] Fast
        ---@field count string not what the default is
        ---@field steps number the declared type stays
        ---@field mode "walk"|"run"
        ---@field glow Color
        ---@field tint Color
        ---@field offset Vector2
        ---@field target string the reference stays
        local C = {}
        C.__index = C
        C.SerializableFields = {
            speed = 5,
            count = 3,
            steps = { type = "int", default = 2 },
            mode = "walk",
            glow = { default = Vector3(1, 0, 0) },
            tint = { default = Color.White },
            offset = {},
            target = { type = "GameObject" },
        }
        return C
    )LUA");

    EXPECT_EQ(Field(fields, "speed").kind, FieldKind::Float);
    ASSERT_TRUE(Field(fields, "speed").range.has_value());
    EXPECT_EQ(Field(fields, "speed").tooltip, "Fast");
    EXPECT_EQ(Field(fields, "count").kind, FieldKind::Int);
    EXPECT_EQ(Field(fields, "steps").kind, FieldKind::Int);
    EXPECT_EQ(Field(fields, "mode").kind, FieldKind::Enum);
    EXPECT_EQ(Field(fields, "mode").enumOptions, (std::vector<std::string>{"walk", "run"}));
    EXPECT_EQ(Field(fields, "glow").kind, FieldKind::Color);
    EXPECT_EQ(Field(fields, "glow").typeName, "Vector3");
    EXPECT_EQ(Field(fields, "tint").kind, FieldKind::Color);
    EXPECT_EQ(Field(fields, "tint").typeName, "Color");
    EXPECT_EQ(Field(fields, "offset").kind, FieldKind::Vector2);
    EXPECT_EQ(Field(fields, "target").kind, FieldKind::GameObjectRef);
}

TEST(LuaFieldAnnotationsTest, VectorAndColourDefaultsAreReadWithoutRunningTheScript)
{
    const DeclarationResult result = DeclarationEvaluator::Evaluate(R"LUA(
        local C = {}
        C.__index = C
        C.SerializableFields = {
            a = { default = Vector2(1, 2) },
            b = { default = Vector4(1, 2, 3, 4) },
            c = { default = Color(0.5, 0.25, 1, 1) },
        }
        return C
    )LUA",
                                                                   "vectors.lua");
    EXPECT_TRUE(result.Complete());
    EXPECT_EQ(result.DefaultValues(), (json{{"a", {{"x", 1.0}, {"y", 2.0}}},
                                            {"b", {{"w", 1.0}, {"x", 2.0}, {"y", 3.0}, {"z", 4.0}}},
                                            {"c", {{"r", 0.5}, {"g", 0.25}, {"b", 1.0}, {"a", 1.0}}}}));
    const auto infos = result.ToFieldInfos();
    EXPECT_EQ(Field(infos, "a").kind, FieldKind::Vector2);
    EXPECT_EQ(Field(infos, "b").kind, FieldKind::Vector4);
    EXPECT_EQ(Field(infos, "c").kind, FieldKind::Color);
}

TEST(LuaFieldAnnotationsTest, ARunningScriptGetsEachVectorAsItsOwnType)
{
    ASSERT_TRUE(LuaRuntime::Instance().Initialize());
    const fs::path root = fs::temp_directory_path() / "n2engine_lua_field_annotation_tests";
    std::error_code ec;
    fs::remove_all(root, ec);
    const fs::path script = root / "assets" / "annotations" / "Types.lua";
    fs::create_directories(script.parent_path());
    std::ofstream(script) << R"LUA(
        local C = {}
        C.__index = C
        C.SerializableFields = {
            two = { default = Vector2(1, 2) },
            three = { type = "Vector3" },
            four = { default = Vector4(1, 2, 3, 4) },
            colour = { default = Color(0.5, 0, 0, 1) },
            untyped = {},
        }
        function C:OnUpdate()
            annotation_result = table.concat({
                self.two.x + self.two.y,
                self.three.z,
                self.four.w + self.four.z,
                self.colour.r,
                self.untyped.y,
            }, " ")
        end
        return C
    )LUA";
    IO::ResourceUUID::Initialize(Math::UUID::Random());
    IO::ResourceLoader::Instance().Initialize(root);

    const auto object = GameObject::Create("Types");
    auto *component = object->AddComponent<LuaComponent>();
    // three is declared a Vector3, so {x, y} is one with z = 0; untyped has no declaration, so {x, y} is a Vector2
    component->SetScriptData({{"three", {{"x", 1}, {"y", 2}}}, {"untyped", {{"x", 3}, {"y", 4}}}});
    component->SetScript(IO::ResourcePath("res://annotations/Types.lua"));
    component->OnUpdate();

    EXPECT_EQ(LuaRuntime::Instance().GetState()["annotation_result"].get<std::string>(), "3.0 0.0 5.0 0.5 4.0");
    fs::remove_all(root, ec);
}
