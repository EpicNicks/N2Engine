#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "engine/input/InputScript.hpp"

// Input from a program (engine/input/InputScript.hpp): the events of the editor protocol's SendInput, and a file of them for
// a whole run (the player's --input, docs/profiler.html#input)
using namespace N2Engine;
using namespace N2Engine::Input;
using json = nlohmann::json;

namespace
{
    /// The frames at which Space is held, of the first `frames`
    std::vector<int> SpaceHeld(InputScript script, const int frames)
    {
        InjectedInput input;
        std::vector<int> held;
        for (int frame = 0; frame < frames; ++frame)
        {
            script.BeforeFrame(input);
            if (input.Keys().IsKeyDown(Key::Space))
            {
                held.push_back(frame);
            }
        }
        return held;
    }

    std::string ErrorOf(const std::string_view text)
    {
        const auto script = InputScript::Parse(text);
        return script ? std::string("no error") : script.error();
    }

    constexpr const char *kPressAtTwo = R"([
        {"step": {"frames": 2}},
        {"input": {"events": [{"type": "key", "key": "Space", "down": true}]}},
        {"step": {"frames": 3}},
        {"input": {"events": [{"type": "key", "key": "Space", "down": false}]}}
    ])";
}

TEST(InputScriptTest, InputTakesEffectAtTheFrameAfterTheSteps)
{
    const auto script = InputScript::Parse(kPressAtTwo);
    ASSERT_TRUE(script.has_value()) << script.error();
    EXPECT_EQ(script->Frames(), 5u);
    EXPECT_EQ(SpaceHeld(*script, 8), (std::vector<int>{2, 3, 4}));
}

TEST(InputScriptTest, TakesTheArgumentsOfThePlaytestTool)
{
    const auto script = InputScript::Parse(R"({"continueOnFailure": true, "ops": [
        {"input": {"events": [{"type": "pointer", "x": 10, "y": 20}, {"type": "key", "key": "Space", "down": true}]}},
        {"screenshot": {}},
        {"step": {"frames": 1}},
        {"expectLog": {"contains": "jumped"}},
        {"input": {"events": [{"type": "releaseAll"}]}}
    ]})");
    ASSERT_TRUE(script.has_value()) << script.error();
    EXPECT_EQ(script->LeftOut(), 2u);
    EXPECT_EQ(SpaceHeld(*script, 3), (std::vector<int>{0}));
}

TEST(InputScriptTest, WhatTheLastOperationHoldsStaysDown)
{
    const auto script = InputScript::Parse(R"([{"input": {"events": [{"type": "key", "key": "Space", "down": true}]}}])");
    ASSERT_TRUE(script.has_value()) << script.error();
    EXPECT_EQ(SpaceHeld(*script, 3), (std::vector<int>{0, 1, 2}));
}

TEST(InputScriptTest, AnErrorNamesTheOperation)
{
    EXPECT_EQ(ErrorOf("nonsense"), "not valid JSON");
    EXPECT_EQ(ErrorOf("{}"), "needs an array of operations, or an object with one as \"ops\"");
    EXPECT_NE(ErrorOf(R"([{"step": {"frames": 1}}, {"wait": 3}])").find("ops[1]: unknown operation \"wait\""), std::string::npos);
    EXPECT_NE(ErrorOf(R"([{"step": {"frames": 0}}])").find("ops[0]: step needs"), std::string::npos);
    EXPECT_NE(ErrorOf(R"([{"step": {"frames": -1}}])").find("ops[0]: step needs"), std::string::npos);
    EXPECT_NE(ErrorOf(R"([{"input": {"events": [{"type": "key", "key": "Spcae", "down": true}]}}])")
                  .find("ops[0]: events[0]: unknown key \"Spcae\""), std::string::npos);
    EXPECT_EQ(ErrorOf(std::string(100, '[')), "not valid JSON");
}

TEST(InputScriptTest, AFileThatIsNotThereIsAnError)
{
    EXPECT_FALSE(InputScript::Load(std::filesystem::temp_directory_path() / "n2engine_no_such_input.json").has_value());

    const auto file = std::filesystem::temp_directory_path() / "n2engine_input_script_test.json";
    std::ofstream(file) << kPressAtTwo;
    const auto script = InputScript::Load(file);
    std::filesystem::remove(file);
    ASSERT_TRUE(script.has_value()) << script.error();
    EXPECT_EQ(script->Frames(), 5u);
}

TEST(InputEventsTest, ABatchIsCheckedWhole)
{
    const auto events = ParseInputEvents(json::parse(R"([
        {"type": "mouseButton", "button": "Left", "down": true}, {"type": "scroll", "x": 0, "y": -2}])"), 2);
    ASSERT_TRUE(events.has_value()) << events.error();
    ASSERT_EQ(events->size(), 2u);
    EXPECT_EQ((*events)[0].kind, InputEvent::Kind::MouseButton);
    EXPECT_FLOAT_EQ((*events)[1].y, -2.0f);

    EXPECT_FALSE(ParseInputEvents(json::parse(R"([{"type": "releaseAll"}, {"type": "releaseAll"}])"), 1).has_value());
    const auto bad = ParseInputEvents(json::parse(R"([{"type": "releaseAll"}, {"type": "pointer", "x": 1}])"), 8);
    ASSERT_FALSE(bad.has_value());
    EXPECT_EQ(bad.error(), "events[1]: pointer needs finite numbers \"x\" and \"y\"");
    EXPECT_EQ(ParseInputEvents(json::parse("[{\"type\": \"a\\nb\"}]"), 8).error(), "events[0]: unknown type \"a?b\"");
}
