#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

#include <assetimport/GltfImporter.hpp>
#include <assetimport/TangentGeneration.hpp>

#include "GltfTestBuilder.hpp"

// Skins and animations through GltfImporter, on files built in the test: joints and weights (their formats, the sum of
// 1, a joint the skin lacks), weights following vertices the importer splits, inverse bind matrices and the scale
// setting, every interpolation, keys that can't be used, and files made to ask for more memory than they are worth.

using namespace N2Engine::AssetImport;
using GltfTest::Builder;

namespace
{
    std::expected<ImportedScene, ModelImportError> Import(const Builder &builder, const ModelImportSettings &settings = {})
    {
        return GltfImporter().Import(builder.ToGlb(), {}, settings);
    }

    ImportedScene ImportOrFail(const Builder &builder, const ModelImportSettings &settings = {})
    {
        auto result = Import(builder, settings);
        if (!result)
        {
            ADD_FAILURE() << "import failed: " << ToString(result.error().code) << ": " << result.error().message;
            return {};
        }
        return std::move(*result);
    }

    bool HasWarning(const ImportedScene &scene, const std::string &text)
    {
        for (const std::string &warning : scene.warnings)
        {
            if (warning.find(text) != std::string::npos)
                return true;
        }
        return false;
    }

    /// The attributes of the first mesh's first primitive
    nlohmann::json &Attributes(Builder &builder) { return builder.doc["meshes"][0]["primitives"][0]["attributes"]; }

    void ExpectWeights(const ImportedSkinWeights &vertex, const std::vector<int> &joints, const std::vector<float> &weights,
                       const std::string &what)
    {
        for (std::size_t c = 0; c < 4; ++c)
        {
            EXPECT_EQ(vertex.joints[c], joints[c]) << what << " joint " << c;
            EXPECT_NEAR(vertex.weights[c], weights[c], 1e-4f) << what << " weight " << c;
        }
    }

    /// Two free nodes and one animation with nothing in it yet
    Builder TwoNodes()
    {
        Builder b;
        b.SetScene({b.AddNode("A"), b.AddNode("B")});
        b.AddAnimation("Clip");
        return b;
    }
}

TEST(GltfSkinTest, ASkinnedMeshHasItsWeightsJointsAndBindMatrices)
{
    const ImportedScene scene = ImportOrFail(GltfTest::SkinnedQuad());
    EXPECT_TRUE(scene.warnings.empty()) << scene.warnings.front();
    ASSERT_EQ(scene.meshes.size(), 1u);
    const ImportedMesh &mesh = scene.meshes[0];
    ASSERT_EQ(mesh.skinWeights.size(), mesh.vertices.size());
    ExpectWeights(mesh.skinWeights[0], {0, 0, 0, 0}, {1, 0, 0, 0}, "bottom left");
    ExpectWeights(mesh.skinWeights[2], {0, 1, 0, 0}, {0.5f, 0.5f, 0, 0}, "top right");

    ASSERT_EQ(scene.skins.size(), 1u);
    EXPECT_EQ(scene.skins[0].name, "Rig");
    EXPECT_EQ(scene.skins[0].joints, (std::vector<std::uint32_t>{1, 2}));
    ASSERT_EQ(scene.skins[0].inverseBindMatrices.size(), 2u);
    EXPECT_FLOAT_EQ(scene.skins[0].inverseBindMatrices[0][13], 0.5f);
    ASSERT_EQ(scene.nodes.size(), 3u);
    EXPECT_EQ(scene.nodes[0].skinIndex, 0);
    EXPECT_EQ(scene.nodes[1].skinIndex, -1);
}

TEST(GltfSkinTest, WeightsAreMadeToAddUpToOneAndUnusedSlotsNameJointZero)
{
    Builder b = GltfTest::SkinnedQuad();
    // 16-bit joints and normalised 8-bit weights; the unused slots name joints the skin doesn't have
    Attributes(b)["JOINTS_0"] = b.AddAccessor(
        b.AddView(std::vector<std::uint16_t>{1, 900, 900, 900, 0, 1, 900, 900, 1, 0, 0, 0, 77, 77, 77, 77}), GltfTest::kUnsignedShort, 4,
        "VEC4");
    Attributes(b)["WEIGHTS_0"] = b.AddAccessor(
        b.AddView(std::vector<std::uint8_t>{255, 0, 0, 0, 51, 51, 0, 0, 204, 51, 0, 0, 0, 0, 0, 0}), GltfTest::kUnsignedByte, 4, "VEC4",
        true);
    const ImportedScene scene = ImportOrFail(b);
    ASSERT_EQ(scene.meshes[0].skinWeights.size(), 4u);
    ExpectWeights(scene.meshes[0].skinWeights[0], {1, 0, 0, 0}, {1, 0, 0, 0}, "one joint");
    ExpectWeights(scene.meshes[0].skinWeights[1], {0, 1, 0, 0}, {0.5f, 0.5f, 0, 0}, "a sum of 0.4");
    ExpectWeights(scene.meshes[0].skinWeights[2], {1, 0, 0, 0}, {0.8f, 0.2f, 0, 0}, "two joints");
    ExpectWeights(scene.meshes[0].skinWeights[3], {0, 0, 0, 0}, {1, 0, 0, 0}, "no weights");
    EXPECT_TRUE(HasWarning(scene, "no joint weights"));
    EXPECT_EQ(scene.nodes[0].skinIndex, 0);
}

TEST(GltfSkinTest, NegativeAndNonFiniteWeightsCountAsNone)
{
    Builder b = GltfTest::SkinnedQuad();
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float big = std::numeric_limits<float>::max();
    Attributes(b)["WEIGHTS_0"] = b.AddFloats({-1, 2, 0, 0, nan, 1, 0, 0, big, big, 0, 0, 1, 0, 0, 0}, 4);
    const ImportedScene scene = ImportOrFail(b);
    ASSERT_EQ(scene.meshes[0].skinWeights.size(), 4u);
    for (const ImportedSkinWeights &vertex : scene.meshes[0].skinWeights)
    {
        float sum = 0.0f;
        for (const float weight : vertex.weights)
        {
            EXPECT_GE(weight, 0.0f);
            sum += weight;
        }
        EXPECT_NEAR(sum, 1.0f, 1e-5f);
    }
    ExpectWeights(scene.meshes[0].skinWeights[0], {0, 0, 0, 0}, {0, 1, 0, 0}, "a negative weight");
}

TEST(GltfSkinTest, AMeshUsingAJointItsSkinLacksIsNotSkinned)
{
    Builder b = GltfTest::SkinnedQuad();
    b.doc["skins"][0]["joints"] = {1};
    const ImportedScene scene = ImportOrFail(b);
    EXPECT_EQ(scene.nodes[0].meshIndex, 0);
    EXPECT_EQ(scene.nodes[0].skinIndex, -1);
    EXPECT_TRUE(HasWarning(scene, "doesn't fit its mesh's joints"));
}

TEST(GltfSkinTest, BrokenSkinDataIsAnError)
{
    const auto expectInvalid = [](const Builder &builder, const std::string &what)
    {
        const auto result = Import(builder);
        ASSERT_FALSE(result.has_value()) << what;
        EXPECT_EQ(result.error().code, ModelImportErrorCode::InvalidData) << what << ": " << result.error().message;
    };
    Builder floats = GltfTest::SkinnedQuad();
    Attributes(floats)["JOINTS_0"] = Attributes(floats)["WEIGHTS_0"];
    expectInvalid(floats, "joints that are floats");

    Builder tooFew = GltfTest::SkinnedQuad();
    tooFew.doc["skins"][0]["inverseBindMatrices"] = tooFew.AddMatrices(std::vector<float>(16, 0.0f));
    expectInvalid(tooFew, "one matrix for two joints");

    Builder vectors = GltfTest::SkinnedQuad();
    vectors.doc["skins"][0]["inverseBindMatrices"] = Attributes(vectors)["WEIGHTS_0"];
    expectInvalid(vectors, "matrices that are vectors");
}

TEST(GltfSkinTest, WeightsFollowTheVerticesFlatNormalsSplit)
{
    ModelImportSettings settings;
    settings.generateNormals = NormalGeneration::Always;
    const ImportedMesh mesh = ImportOrFail(GltfTest::SkinnedQuad(), settings).meshes.at(0);
    ASSERT_EQ(mesh.vertices.size(), 6u);
    ASSERT_EQ(mesh.skinWeights.size(), 6u);
    for (std::size_t v = 0; v < mesh.vertices.size(); ++v)
    {
        const bool top = mesh.vertices[v].position[1] > 0.0f;
        EXPECT_FLOAT_EQ(mesh.skinWeights[v].weights[0], top ? 0.5f : 1.0f) << v;
    }
}

TEST(GltfSkinTest, APrimitiveWithoutWeightsInASkinnedMeshFollowsTheFirstJoint)
{
    for (const bool skinnedFirst : {true, false})
    {
        Builder b = GltfTest::SkinnedQuad();
        nlohmann::json plain = b.doc["meshes"][0]["primitives"][0];
        plain["attributes"].erase("JOINTS_0");
        plain["attributes"].erase("WEIGHTS_0");
        auto &primitives = b.doc["meshes"][0]["primitives"];
        primitives.insert(skinnedFirst ? primitives.end() : primitives.begin(), plain);
        const ImportedMesh mesh = ImportOrFail(b).meshes.at(0);
        ASSERT_EQ(mesh.vertices.size(), 8u) << "the two don't share vertices";
        ASSERT_EQ(mesh.skinWeights.size(), 8u);
        ExpectWeights(mesh.skinWeights[skinnedFirst ? 6 : 2], {0, 0, 0, 0}, {1, 0, 0, 0}, "without weights");
        ExpectWeights(mesh.skinWeights[skinnedFirst ? 2 : 6], {0, 1, 0, 0}, {0.5f, 0.5f, 0, 0}, "with weights");
    }
}

TEST(GltfSkinTest, TheVerticesTangentsAddKeepTheirWeights)
{
    // Two triangles sharing vertex 0 whose texture coordinates are mirrored: one of them gets a copy of it
    ImportedMesh mesh;
    const float corners[5][4] = {{0, 0, 0, 0}, {1, 0, 1, 0}, {0, 1, 0, 1}, {0, 1, 0, 1}, {-1, 0, 1, 0}};
    for (const auto &corner : corners)
    {
        ImportedVertex vertex;
        vertex.position[0] = corner[0];
        vertex.position[1] = corner[1];
        vertex.texCoord[0] = corner[2];
        vertex.texCoord[1] = corner[3];
        mesh.vertices.push_back(vertex);
        ImportedSkinWeights weights;
        weights.joints[0] = static_cast<std::uint16_t>(10 + mesh.skinWeights.size());
        mesh.skinWeights.push_back(weights);
    }
    mesh.indices = {0, 1, 2, 0, 3, 4};
    const TangentResult result = GenerateTangents(mesh.vertices, mesh.indices);
    ASSERT_TRUE(result.ok);
    ASSERT_GE(result.verticesAdded, 1u);
    ASSERT_EQ(result.copiedFrom.size(), result.verticesAdded);
    CopySkinWeights(mesh, result);
    ASSERT_EQ(mesh.skinWeights.size(), mesh.vertices.size());
    const std::size_t copy = std::max(mesh.indices[0], mesh.indices[3]);
    ASSERT_GE(copy, 5u);
    EXPECT_EQ(mesh.skinWeights[copy].joints[0], 10);
}

TEST(GltfSkinTest, TheScaleSettingScalesBindMatricesAndTranslationKeys)
{
    ModelImportSettings settings;
    settings.scale = 0.01f;
    const ImportedScene scene = ImportOrFail(GltfTest::SkinnedQuad(), settings);
    EXPECT_FLOAT_EQ(scene.skins.at(0).inverseBindMatrices.at(0)[13], 0.005f);
    EXPECT_FLOAT_EQ(scene.skins.at(0).inverseBindMatrices.at(0)[0], 1.0f);
    ASSERT_EQ(scene.animations.at(0).channels.size(), 2u);
    EXPECT_FLOAT_EQ(scene.animations[0].channels[1].values[4], 0.005f);
    EXPECT_FLOAT_EQ(scene.animations[0].channels[0].values[7], 0.70710678f) << "rotations are not scaled";
}

TEST(GltfSkinTest, ASkinWithoutMatricesHasIdentities)
{
    Builder b = GltfTest::SkinnedQuad();
    b.doc["skins"][0].erase("inverseBindMatrices");
    const ImportedScene scene = ImportOrFail(b);
    ASSERT_EQ(scene.skins.at(0).inverseBindMatrices.size(), 2u);
    for (std::size_t i = 0; i < 16; ++i)
    {
        EXPECT_FLOAT_EQ(scene.skins[0].inverseBindMatrices[1][i], i % 5 == 0 ? 1.0f : 0.0f) << i;
    }
}

TEST(GltfSkinTest, ASkinnedGlbCutShortAtAnyByteIsAnErrorNotACrash)
{
    const std::vector<std::uint8_t> glb = GltfTest::SkinnedQuad().ToGlb();
    ASSERT_TRUE(GltfImporter().Import(glb, {}, {}).has_value());
    for (std::size_t length = 0; length < glb.size(); ++length)
    {
        const std::vector<std::uint8_t> cut(glb.begin(), glb.begin() + static_cast<std::ptrdiff_t>(length));
        EXPECT_FALSE(GltfImporter().Import(cut, {}, {}).has_value()) << length;
    }
}

TEST(GltfAnimationTest, ChannelsKeepTheirNodePathKeysAndNames)
{
    const ImportedScene scene = ImportOrFail(GltfTest::SkinnedQuad());
    ASSERT_EQ(scene.animations.size(), 1u);
    const ImportedAnimation &bend = scene.animations[0];
    EXPECT_EQ(bend.name, "Bend");
    EXPECT_FLOAT_EQ(bend.duration, 1.0f);
    ASSERT_EQ(bend.channels.size(), 2u);
    EXPECT_EQ(bend.channels[0].node, 2u);
    EXPECT_EQ(bend.channels[0].path, ImportedAnimationPath::Rotation);
    EXPECT_EQ(bend.channels[0].interpolation, ImportedInterpolation::Linear);
    EXPECT_EQ(bend.channels[0].times, (std::vector<float>{0.0f, 1.0f}));
    ASSERT_EQ(bend.channels[0].values.size(), 8u);
    EXPECT_EQ(bend.channels[1].node, 1u);
    EXPECT_EQ(bend.channels[1].path, ImportedAnimationPath::Translation);
    EXPECT_EQ(bend.channels[1].values, (std::vector<float>{0, -0.5f, 0, 0, 0.5f, 0}));
}

TEST(GltfAnimationTest, StepAndCubicSplineChannelsKeepTheirData)
{
    Builder b = TwoNodes();
    const int times = b.AddFloats({0.0f, 2.0f}, 1);
    b.AddChannel(0, 0, "scale", times, b.AddFloats({1, 1, 1, 2, 2, 2}, 3), "STEP");
    std::vector<float> spline;
    for (int i = 0; i < 18; ++i)
    {
        spline.push_back(static_cast<float>(i));
    }
    b.AddChannel(0, 1, "translation", times, b.AddFloats(spline, 3), "CUBICSPLINE");
    // Only a key's value is made a unit quaternion, not its tangents
    b.AddChannel(0, 1, "rotation", times, b.AddFloats({5, 0, 0, 0, 0, 0, 0, 2, 0, 7, 0, 0, 0, 0, 0, 0, 0, 3, 0, 0, 0, 0, 0, 0}, 4),
                 "CUBICSPLINE");
    const ImportedScene scene = ImportOrFail(b);
    ASSERT_EQ(scene.animations.size(), 1u);
    ASSERT_EQ(scene.animations[0].channels.size(), 3u);
    EXPECT_EQ(scene.animations[0].channels[0].interpolation, ImportedInterpolation::Step);
    EXPECT_EQ(scene.animations[0].channels[1].interpolation, ImportedInterpolation::CubicSpline);
    EXPECT_EQ(scene.animations[0].channels[1].values, spline);
    const std::vector<float> &rotation = scene.animations[0].channels[2].values;
    ASSERT_EQ(rotation.size(), 24u);
    EXPECT_FLOAT_EQ(rotation[0], 5.0f);
    EXPECT_FLOAT_EQ(rotation[7], 1.0f);
    EXPECT_FLOAT_EQ(rotation[17], 1.0f);
    EXPECT_FLOAT_EQ(scene.animations[0].duration, 2.0f);
}

TEST(GltfAnimationTest, NormalisedIntegerRotationsAreRead)
{
    Builder b = TwoNodes();
    b.AddChannel(0, 0, "rotation", b.AddFloats({0.0f}, 1),
                 b.AddAccessor(b.AddView(std::vector<std::int16_t>{0, 32767, 0, 0}), GltfTest::kShort, 1, "VEC4", true));
    const ImportedScene scene = ImportOrFail(b);
    ASSERT_EQ(scene.animations.size(), 1u);
    EXPECT_FLOAT_EQ(scene.animations[0].channels[0].values[1], 1.0f);
}

TEST(GltfAnimationTest, KeysThatCantBeUsedAreLeftOutWithAWarning)
{
    Builder b = TwoNodes();
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const int times = b.AddFloats({-1.0f, 0.0f, 1.0f, 1.0f, 0.5f, nan, 2.0f, 3.0f}, 1);
    b.AddChannel(0, 0, "translation", times,
                 b.AddFloats({9, 0, 0, 1, 0, 0, 2, 0, 0, 9, 0, 0, 9, 0, 0, 9, 0, 0, nan, 0, 0, 3, 0, 0}, 3));
    b.AddChannel(0, 1, "rotation", b.AddFloats({0.0f, 1.0f}, 1), b.AddFloats({0, 0, 0, 0, 0, 0, 0, 1}, 4));
    const ImportedScene scene = ImportOrFail(b);
    ASSERT_EQ(scene.animations.size(), 1u);
    ASSERT_EQ(scene.animations[0].channels.size(), 2u);
    EXPECT_EQ(scene.animations[0].channels[0].times, (std::vector<float>{0.0f, 1.0f, 3.0f}));
    EXPECT_EQ(scene.animations[0].channels[0].values, (std::vector<float>{1, 0, 0, 2, 0, 0, 3, 0, 0}));
    EXPECT_EQ(scene.animations[0].channels[1].times, (std::vector<float>{1.0f})) << "a zero quaternion is no rotation";
    EXPECT_TRUE(HasWarning(scene, "left out"));
}

TEST(GltfAnimationTest, ChannelsWithoutATargetAndRepeatedOnesAreSkipped)
{
    Builder b = TwoNodes();
    const int times = b.AddFloats({0.0f}, 1);
    const int first = b.AddFloats({1, 2, 3}, 3);
    b.AddChannel(0, 0, "translation", times, first);
    b.AddChannel(0, 0, "translation", times, b.AddFloats({4, 5, 6}, 3));
    b.AddChannel(0, 1, "translation", times, first);
    b.doc["animations"][0]["channels"][2]["target"].erase("node");
    b.AddAnimation("Nothing");
    const ImportedScene scene = ImportOrFail(b);
    ASSERT_EQ(scene.animations.size(), 1u);
    ASSERT_EQ(scene.animations[0].channels.size(), 1u);
    EXPECT_EQ(scene.animations[0].channels[0].values, (std::vector<float>{1, 2, 3}));
    EXPECT_TRUE(HasWarning(scene, "twice"));
    EXPECT_TRUE(HasWarning(scene, "'Nothing' moves no node"));
}

TEST(GltfAnimationTest, ChannelsReusingAHugeAccessorAreAnErrorNotAnAllocation)
{
    // An accessor without a buffer view is all zeros and costs the file nothing, however many elements it names
    Builder b;
    std::vector<int> nodes;
    for (int i = 0; i < 40; ++i)
    {
        nodes.push_back(b.AddNode("N" + std::to_string(i)));
    }
    b.SetScene(nodes);
    b.AddAnimation("Huge");
    const std::size_t count = std::size_t{1} << 21;
    const int times = b.AddAccessor(-1, GltfTest::kFloat, count, "SCALAR");
    const int values = b.AddAccessor(-1, GltfTest::kFloat, count, "VEC3");
    for (const int node : nodes)
    {
        b.AddChannel(0, node, "translation", times, values);
    }
    const auto result = Import(b);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, ModelImportErrorCode::TooLarge) << result.error().message;
}

TEST(GltfSkinTest, SkinsReusingHugeMatricesAreAnErrorNotAnAllocation)
{
    Builder b = GltfTest::SkinnedQuad();
    const int matrices = b.AddAccessor(-1, GltfTest::kFloat, std::size_t{1} << 16, "MAT4");
    for (int i = 0; i < 40; ++i)
    {
        b.AddSkin("S" + std::to_string(i), {1, 2}, matrices);
    }
    const auto result = Import(b);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, ModelImportErrorCode::TooLarge) << result.error().message;
}
