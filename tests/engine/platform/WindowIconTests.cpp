// The game's icon on a desktop window (engine/include/engine/platform/WindowIcon.hpp; docs/build-targets.html#icon)
#include <gtest/gtest.h>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include <engine/platform/WindowIcon.hpp>

using namespace N2Engine::Platform;

namespace
{
    IconImage Solid(const int width, const int height, const std::uint8_t red, const std::uint8_t alpha = 255)
    {
        IconImage image{width, height, {}};
        for (int i = 0; i < width * height; ++i)
        {
            image.rgba.insert(image.rgba.end(), {red, 0, 0, alpha});
        }
        return image;
    }

    std::vector<int> Sides(const std::vector<IconImage> &images)
    {
        std::vector<int> sides;
        for (const IconImage &image : images)
        {
            EXPECT_EQ(image.width, image.height);
            EXPECT_EQ(image.rgba.size(), static_cast<std::size_t>(image.width) * image.height * 4);
            sides.push_back(image.width);
        }
        return sides;
    }
}

TEST(WindowIconTest, TheSizesAWindowSystemAsksForSmallestFirst)
{
    EXPECT_EQ(Sides(IconSizes(Solid(512, 512, 9))), (std::vector<int>{32, 48, 256}));
    EXPECT_EQ(Sides(IconSizes(Solid(256, 256, 9))), (std::vector<int>{32, 48, 256}));
    EXPECT_EQ(Sides(IconSizes(Solid(64, 64, 9))), (std::vector<int>{32, 48, 64}));
    EXPECT_EQ(Sides(IconSizes(Solid(48, 48, 9))), (std::vector<int>{32, 48}));
    EXPECT_EQ(Sides(IconSizes(Solid(16, 16, 9))), (std::vector<int>{16}));
}

TEST(WindowIconTest, AWidePictureIsCentredOnATransparentSquare)
{
    const auto images = IconSizes(Solid(4, 2, 200));
    ASSERT_EQ(Sides(images), (std::vector<int>{4}));
    const IconImage &image = images.front();
    EXPECT_EQ(image.rgba[3], 0) << "the first row is padding";
    EXPECT_EQ(image.rgba[(1 * 4 + 0) * 4], 200);
    EXPECT_EQ(image.rgba[(1 * 4 + 0) * 4 + 3], 255);
    EXPECT_EQ(image.rgba[(3 * 4 + 3) * 4 + 3], 0) << "the last row is padding";
}

TEST(WindowIconTest, ShrinkingLetsSeeThroughPixelsLendNoColour)
{
    // 64 pixels, every other column opaque red, the rest transparent green
    IconImage image = Solid(64, 64, 255);
    for (int y = 0; y < 64; ++y)
    {
        for (int x = 1; x < 64; x += 2)
        {
            const std::size_t at = (static_cast<std::size_t>(y) * 64 + x) * 4;
            image.rgba[at] = 0;
            image.rgba[at + 1] = 255;
            image.rgba[at + 3] = 0;
        }
    }
    const IconImage small = IconSizes(image).front();
    ASSERT_EQ(small.width, 32);
    EXPECT_EQ(small.rgba[0], 255);
    EXPECT_EQ(small.rgba[1], 0);
    EXPECT_EQ(small.rgba[3], 128);
}

TEST(WindowIconTest, NoPixelsOrAWrongByteCountGivesNothing)
{
    EXPECT_TRUE(IconSizes({}).empty());
    EXPECT_TRUE(IconSizes({4, 4, std::vector<std::uint8_t>(3)}).empty());
}

TEST(WindowIconTest, AFileIsDecodedAndAnotherKindOfFileIsRefused)
{
    std::ifstream file(std::filesystem::path(N2_LUA_PROJECT_DIR) / "assets" / "ui" / "icon.png", std::ios::binary);
    ASSERT_TRUE(file);
    const std::vector<std::uint8_t> bytes{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    const auto images = MakeWindowIcons(bytes);
    ASSERT_TRUE(images) << images.error();
    EXPECT_FALSE(images->empty());

    const std::string text = "not a picture";
    const auto refused = MakeWindowIcons(std::vector<std::uint8_t>(text.begin(), text.end()));
    EXPECT_FALSE(refused);
}
