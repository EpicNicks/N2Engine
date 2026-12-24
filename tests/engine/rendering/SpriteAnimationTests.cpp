// SpriteAnimation (docs/tweens.html#sprites): the frames of a sheet, what it does to the Sprite2D and the Image, and the part of a
// texture that an Image shows

#include <gtest/gtest.h>

#include <cmath>
#include <limits>
#include <memory>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "engine/GameObjectScene.hpp"
#include "engine/rendering/Sprite2D.hpp"
#include "engine/rendering/SpriteAnimation.hpp"
#include "engine/ui/Image.hpp"

using namespace N2Engine;
using namespace N2Engine::Rendering;

TEST(SpriteSheetTest, FramesGoFromLeftToRightAndFromTopToBottom)
{
    const SpriteSheet sheet{4, 2};
    EXPECT_EQ(sheet.CellCount(), 8);
    EXPECT_FLOAT_EQ(sheet.RegionOf(0).size.x, 0.25f);
    EXPECT_FLOAT_EQ(sheet.RegionOf(0).size.y, 0.5f);
    EXPECT_FLOAT_EQ(sheet.RegionOf(0).offset.x, 0.0f);
    EXPECT_FLOAT_EQ(sheet.RegionOf(0).offset.y, 0.5f) << "v is up, so the top row is the upper half";
    EXPECT_FLOAT_EQ(sheet.RegionOf(3).offset.x, 0.75f);
    EXPECT_FLOAT_EQ(sheet.RegionOf(5).offset.x, 0.25f);
    EXPECT_FLOAT_EQ(sheet.RegionOf(5).offset.y, 0.0f);
}

TEST(SpriteSheetTest, WhatIsOutsideIsCutToTheSheet)
{
    const SpriteSheet sheet{4, 2};
    EXPECT_FLOAT_EQ(sheet.RegionOf(100).offset.x, 0.75f);
    EXPECT_FLOAT_EQ(sheet.RegionOf(100).offset.y, 0.0f);
    EXPECT_FLOAT_EQ(sheet.RegionOf(-1).offset.x, 0.0f);
    const SpriteSheet none{0, -5};
    EXPECT_EQ(none.CellCount(), 1);
    EXPECT_FLOAT_EQ(none.RegionOf(3).size.x, 1.0f);
    EXPECT_FLOAT_EQ(none.RegionOf(3).offset.y, 0.0f);
    EXPECT_EQ((SpriteSheet{2000000000, 2000000000}.CellCount()), SpriteSheet::kMaxSide * SpriteSheet::kMaxSide);
}

class SpriteAnimationTest : public ::testing::Test
{
protected:
    GameObject::Ptr _object = GameObject::Create("Animated");
    Sprite2D *_sprite = _object->AddComponent<Sprite2D>();
    SpriteAnimation *_animation = _object->AddComponent<SpriteAnimation>();

    void SetUp() override
    {
        _animation->columns = 4;
        _animation->rows = 2;
        _animation->framesPerSecond = 4.0f;
    }

    std::vector<int> Frames(const int count, const float seconds)
    {
        std::vector<int> frames;
        for (int i = 0; i < count; ++i)
        {
            _animation->Step(seconds);
            frames.push_back(_animation->GetFrame());
        }
        return frames;
    }
};

TEST_F(SpriteAnimationTest, LoopsOverItsFramesAndSetsTheSpritesRegion)
{
    _animation->firstFrame = 2;
    _animation->frameCount = 3;
    _animation->Play();
    EXPECT_EQ(_animation->GetFrame(), 2);
    EXPECT_FLOAT_EQ(_sprite->GetRegionOffset().x, 0.5f) << "the first frame shows at once";
    EXPECT_EQ(Frames(4, 0.25f), (std::vector<int>{3, 4, 2, 3}));
    EXPECT_FLOAT_EQ(_sprite->GetRegionOffset().x, 0.75f);
    EXPECT_FLOAT_EQ(_sprite->GetRegionOffset().y, 0.5f);
    EXPECT_FLOAT_EQ(_sprite->GetRegionSize().x, 0.25f);
    EXPECT_TRUE(_animation->IsPlaying());
}

TEST_F(SpriteAnimationTest, WithoutLoopItStopsAtTheLastFrameWhenThatHasHadItsTime)
{
    _animation->frameCount = 3;
    _animation->loop = false;
    _animation->Play();
    EXPECT_EQ(Frames(2, 0.25f), (std::vector<int>{1, 2}));
    EXPECT_TRUE(_animation->IsPlaying());
    EXPECT_EQ(Frames(2, 0.25f), (std::vector<int>{2, 2}));
    EXPECT_FALSE(_animation->IsPlaying());
    _animation->Play();
    EXPECT_EQ(_animation->GetFrame(), 0) << "from the beginning again";
}

TEST_F(SpriteAnimationTest, MoreFramesThanTheSheetHasAreCutToIt)
{
    _animation->firstFrame = 6;
    _animation->frameCount = 100;
    _animation->Play();
    EXPECT_EQ(Frames(3, 0.25f), (std::vector<int>{7, 6, 7}));
    _animation->firstFrame = 100;
    EXPECT_EQ(Frames(2, 0.25f), (std::vector<int>{7, 7}));
    _animation->firstFrame = -4;
    _animation->frameCount = -4;
    _animation->Stop();
    _animation->Play();
    EXPECT_EQ(Frames(9, 0.25f), (std::vector<int>{1, 2, 3, 4, 5, 6, 7, 0, 1})) << "0 or less is all of them";
}

TEST_F(SpriteAnimationTest, LongFramesAndSpeedsThatMakeNoSense)
{
    _animation->Play();
    _animation->Step(1000000.25f);
    EXPECT_EQ(_animation->GetFrame(), 1);
    _animation->Step(std::numeric_limits<float>::max());
    EXPECT_TRUE(_animation->GetFrame() >= 0 && _animation->GetFrame() < 8);
    _animation->SetFrame(5);
    for (const float speed : {0.0f, -3.0f, std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity()})
    {
        _animation->framesPerSecond = speed;
        EXPECT_EQ(Frames(1, 1.0f), std::vector<int>{5}) << speed;
    }
    _animation->framesPerSecond = 4.0f;
    for (const float seconds : {-1.0f, std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity()})
    {
        EXPECT_EQ(Frames(1, seconds), std::vector<int>{5}) << seconds;
    }
}

TEST_F(SpriteAnimationTest, ClipsPlayByName)
{
    _animation->AddClip("run", {4, 4, 8.0f, true});
    _animation->AddClip("hit", {1, 2, 4.0f, false});
    EXPECT_FALSE(_animation->Play("fly"));
    EXPECT_FALSE(_animation->IsPlaying());
    EXPECT_TRUE(_animation->Play("run"));
    EXPECT_EQ(Frames(2, 0.125f), (std::vector<int>{5, 6}));
    EXPECT_TRUE(_animation->Play("run"));
    EXPECT_EQ(_animation->GetFrame(), 6) << "playing it already: it goes on";
    EXPECT_TRUE(_animation->Play("hit"));
    EXPECT_EQ(_animation->GetFrame(), 1);
    EXPECT_EQ(_animation->GetClipName(), "hit");
    EXPECT_EQ(Frames(2, 0.25f), (std::vector<int>{2, 2}));
    EXPECT_FALSE(_animation->IsPlaying());
    _animation->SetFrame(0);
    EXPECT_EQ(_animation->GetFrame(), 1) << "the clip begins there";
    _animation->Play();
    EXPECT_EQ(_animation->GetFrame(), 0);
    EXPECT_EQ(_animation->GetClipName(), "");
    _animation->AddClip("", {});
    EXPECT_FALSE(_animation->Play(""));
}

TEST_F(SpriteAnimationTest, PlaysOnStartUnlessAScriptSaidOtherwise)
{
    const auto scene = Scene::Create("SpriteAnimationScene");
    scene->AddRootGameObject(_object);
    const auto off = GameObject::Create("Off");
    auto *offAnimation = off->AddComponent<SpriteAnimation>();
    offAnimation->playOnStart = false;
    scene->AddRootGameObject(off);
    const auto stopped = GameObject::Create("Stopped");
    auto *stoppedAnimation = stopped->AddComponent<SpriteAnimation>();
    stoppedAnimation->Stop();
    scene->AddRootGameObject(stopped);
    scene->ProcessAttachQueue();
    scene->LateUpdate();
    EXPECT_TRUE(_animation->IsPlaying());
    EXPECT_FLOAT_EQ(_sprite->GetRegionSize().x, 0.25f);
    EXPECT_FALSE(offAnimation->IsPlaying());
    EXPECT_FALSE(stoppedAnimation->IsPlaying());
}

TEST_F(SpriteAnimationTest, SavesItsSettingsAndNotWhereItIs)
{
    _animation->loop = false;
    _animation->playOnStart = false;
    _animation->firstFrame = 1;
    _animation->Play();
    _animation->Step(0.5f);
    const nlohmann::json saved = _animation->Serialize();
    const auto other = GameObject::Create("Loaded");
    auto *loaded = other->AddComponent<SpriteAnimation>();
    loaded->Deserialize(saved);
    EXPECT_EQ(loaded->columns, 4);
    EXPECT_EQ(loaded->rows, 2);
    EXPECT_EQ(loaded->firstFrame, 1);
    EXPECT_FLOAT_EQ(loaded->framesPerSecond, 4.0f);
    EXPECT_FALSE(loaded->loop);
    EXPECT_FALSE(loaded->playOnStart);
    EXPECT_FALSE(loaded->IsPlaying());
    for (const FieldInfo &field : loaded->DescribeFields())
    {
        EXPECT_FALSE(field.tooltip.empty()) << field.name;
        EXPECT_FALSE(field.replicated) << field.name;
    }
}

TEST_F(SpriteAnimationTest, AnImageShowsTheFrameToo)
{
    const auto element = GameObject::Create("Element");
    auto *image = element->AddComponent<UI::Image>();
    auto *animation = element->AddComponent<SpriteAnimation>();
    animation->columns = 2;
    animation->rows = 2;
    animation->Play();
    animation->SetFrame(3);
    EXPECT_FLOAT_EQ(image->GetRegionOffset().x, 0.5f);
    EXPECT_FLOAT_EQ(image->GetRegionOffset().y, 0.0f);
    const std::vector<UI::Image::Quad> quads = image->BuildQuads(UI::Rect{10.0f, 20.0f, 100.0f, 50.0f}, std::nullopt);
    ASSERT_EQ(quads.size(), 1u);
    EXPECT_EQ(quads[0].position, (UI::Rect{10.0f, 20.0f, 100.0f, 50.0f}));
    EXPECT_EQ(quads[0].uv, (UI::Rect{0.5f, 0.0f, 0.5f, 0.5f}));
}

TEST(ImageRegionTest, AClipAndSlicesStayInsideThePart)
{
    const auto element = GameObject::Create("Element");
    auto *image = element->AddComponent<UI::Image>();
    const UI::Rect rect{0.0f, 0.0f, 100.0f, 100.0f};
    EXPECT_TRUE(image->BuildQuads(rect, std::nullopt).empty()) << "the whole texture: the plain quad";
    image->SetRegion(Math::Vector2(0.5f, 0.5f), Math::Vector2(0.5f, 0.5f));

    const std::vector<UI::Image::Quad> clipped = image->BuildQuads(rect, UI::Rect{50.0f, 0.0f, 100.0f, 100.0f});
    ASSERT_EQ(clipped.size(), 1u);
    EXPECT_EQ(clipped[0].uv, (UI::Rect{0.75f, 0.5f, 0.25f, 0.5f}));

    // 64 pixels, of which the part has 32: a border of 8 is a quarter of it, an eighth of the texture
    image->SetSliceBorder(8.0f, 8.0f, 8.0f, 8.0f);
    const std::vector<UI::Image::Quad> slices = image->BuildQuads(rect, std::nullopt, Math::Vector2(64.0f, 64.0f));
    ASSERT_EQ(slices.size(), 9u);
    EXPECT_EQ(slices[0].position, (UI::Rect{0.0f, 0.0f, 8.0f, 8.0f}));
    EXPECT_EQ(slices[0].uv, (UI::Rect{0.5f, 0.5f, 0.125f, 0.125f}));
    EXPECT_FLOAT_EQ(slices[8].uv.XMax(), 1.0f);

    image->SetSliceBorder(0.0f, 0.0f, 0.0f, 0.0f);
    image->SetRegion(Math::Vector2(std::numeric_limits<float>::quiet_NaN(), 0.0f), Math::Vector2(1.0f, 1.0f));
    EXPECT_TRUE(image->BuildQuads(rect, std::nullopt).empty()) << "not finite: all of it";
}
