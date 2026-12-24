#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>

#include "engine/config/PlayerConfig.hpp"

using namespace N2Engine::Config;
using Backend = ApplicationOptions::RenderBackend;
namespace fs = std::filesystem;

// The player config file (player.json) and the desktop player's renderer rule
class PlayerConfigTest : public ::testing::Test
{
protected:
    fs::path _folder;

    void SetUp() override
    {
        const auto *info = ::testing::UnitTest::GetInstance()->current_test_info();
        _folder = fs::temp_directory_path() /
                  ("n2engine_player_config_" + std::string(info->name()) + "_" +
                   std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        fs::create_directories(_folder);
    }

    void TearDown() override
    {
        std::error_code error;
        fs::remove_all(_folder, error);
    }

    void Write(const fs::path &file, const std::string &text)
    {
        std::ofstream(file, std::ios::binary) << text;
    }
};

TEST_F(PlayerConfigTest, ReadsEveryKey)
{
    const auto parsed = PlayerConfig::Parse(R"({"renderer":"vulkan","windowMode":"borderless","vsync":false})");
    ASSERT_TRUE(parsed.has_value()) << parsed.error();
    EXPECT_EQ(parsed->config.renderer, "vulkan");
    EXPECT_EQ(parsed->config.windowMode, "borderless");
    EXPECT_EQ(parsed->config.vsync, false);
    EXPECT_TRUE(parsed->warnings.empty());
}

TEST_F(PlayerConfigTest, ABadValueCostsOnlyThatSetting)
{
    const auto parsed = PlayerConfig::Parse(R"({"renderer":"directx","windowMode":3,"vsync":true})");
    ASSERT_TRUE(parsed.has_value()) << parsed.error();
    EXPECT_FALSE(parsed->config.renderer.has_value());
    EXPECT_FALSE(parsed->config.windowMode.has_value());
    EXPECT_EQ(parsed->config.vsync, true);
    EXPECT_EQ(parsed->warnings.size(), 2u);
}

TEST_F(PlayerConfigTest, TheMaximumFrameRateIsNoneOrWithinItsLimits)
{
    for (const int rate : {0, 5, 60, 1000})
    {
        const auto parsed = PlayerConfig::Parse(R"({"maxFrameRate":)" + std::to_string(rate) + "}");
        ASSERT_TRUE(parsed.has_value()) << parsed.error();
        EXPECT_EQ(parsed->config.maxFrameRate, rate);
        EXPECT_TRUE(parsed->warnings.empty());
    }
    for (const std::string value : {"4", "1001", "-60", "59.9", "\"60\"", "true", "18446744073709551615"})
    {
        const auto parsed = PlayerConfig::Parse(R"({"maxFrameRate":)" + value + "}");
        ASSERT_TRUE(parsed.has_value()) << parsed.error();
        EXPECT_FALSE(parsed->config.maxFrameRate.has_value()) << value;
        EXPECT_EQ(parsed->warnings.size(), 1u) << value;
    }
}

TEST_F(PlayerConfigTest, RefusesTextThatIsNotAnObject)
{
    EXPECT_FALSE(PlayerConfig::Parse("renderer=vulkan").has_value());
    EXPECT_FALSE(PlayerConfig::Parse("[1,2]").has_value());
}

TEST_F(PlayerConfigTest, AMissingFileIsNoSettings)
{
    const auto loaded = PlayerConfig::Load(_folder / "player.json");
    ASSERT_TRUE(loaded.has_value()) << loaded.error();
    EXPECT_FALSE(loaded->config.renderer.has_value());
}

TEST_F(PlayerConfigTest, SavesAndKeepsKeysItDoesNotKnow)
{
    const fs::path file = _folder / "new" / "player.json";
    auto parsed = PlayerConfig::Parse(R"({"renderer":"opengl","later":{"a":1}})");
    ASSERT_TRUE(parsed.has_value());
    parsed->config.renderer = "software";
    const auto saved = parsed->config.Save(file);
    ASSERT_TRUE(saved.has_value()) << saved.error();
    const auto loaded = PlayerConfig::Load(file);
    ASSERT_TRUE(loaded.has_value()) << loaded.error();
    EXPECT_EQ(loaded->config.renderer, "software");
    EXPECT_EQ(loaded->config.unknownKeys["later"]["a"], 1);
}

TEST_F(PlayerConfigTest, SkipsAByteOrderMarkAndRefusesAHugeFile)
{
    Write(_folder / "bom.json", "\xEF\xBB\xBF{\"renderer\":\"auto\"}");
    const auto withMark = PlayerConfig::Load(_folder / "bom.json");
    ASSERT_TRUE(withMark.has_value()) << withMark.error();
    EXPECT_EQ(withMark->config.renderer, "auto");

    Write(_folder / "huge.json", std::string(PlayerConfig::MaxFileBytes + 1, ' '));
    EXPECT_FALSE(PlayerConfig::Load(_folder / "huge.json").has_value());
}

TEST(RendererChoiceTest, NothingSaidIsTheSoftwareRenderer)
{
    const RendererChoice choice = ChooseRenderer(std::nullopt, std::nullopt, true);
    EXPECT_EQ(choice.backend, Backend::SOFTWARE);
    EXPECT_EQ(choice.source, RendererSource::Default);
    EXPECT_TRUE(choice.fallbacks.empty());
}

TEST(RendererChoiceTest, TheProjectIsUsedAndTheConfigFileWinsOverIt)
{
    const RendererChoice project = ChooseRenderer(std::nullopt, "opengl", true);
    EXPECT_EQ(project.backend, Backend::OPENGL);
    EXPECT_EQ(project.source, RendererSource::Project);
    EXPECT_EQ(project.fallbacks, std::vector{Backend::SOFTWARE});

    const RendererChoice config = ChooseRenderer("software", "opengl", true);
    EXPECT_EQ(config.backend, Backend::SOFTWARE);
    EXPECT_EQ(config.source, RendererSource::ConfigFile);
}

TEST(RendererChoiceTest, VulkanFallsBackToOpenGlThenSoftware)
{
    const RendererChoice choice = ChooseRenderer("vulkan", std::nullopt, true);
    EXPECT_EQ(choice.backend, Backend::VULKAN);
    EXPECT_EQ(choice.fallbacks, (std::vector{Backend::OPENGL, Backend::SOFTWARE}));
    EXPECT_TRUE(choice.warnings.empty());
}

TEST(RendererChoiceTest, ARendererThePlayerLacksIsAutoWithAWarning)
{
    for (const auto &choice : {ChooseRenderer("vulkan", std::nullopt, false),
                               ChooseRenderer(std::nullopt, "webgpu", true)})
    {
        EXPECT_EQ(choice.backend, Backend::OPENGL);
        EXPECT_EQ(choice.fallbacks, std::vector{Backend::SOFTWARE});
        EXPECT_EQ(choice.warnings.size(), 1u);
    }
    EXPECT_TRUE(ChooseRenderer("auto", std::nullopt, true).warnings.empty());
}
