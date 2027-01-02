#include <gtest/gtest.h>

#include <optional>
#include <string>
#include <vector>

#include "engine/Application.hpp"
#include "engine/FramePacer.hpp"
#include "engine/Window.hpp"
#include "engine/config/ApplicationOptions.hpp"
#include "engine/platform/PlatformHost.hpp"
#include "engine/scripting/LuaRuntime.hpp"

// Application.IsFocused, GetSafeAreaInsets, GetPreferredLanguages, SetMaxFrameRate and Clipboard from Lua (issues #609, #610, #612)
using namespace N2Engine;
using namespace N2Engine::Scripting;

class LuaApplicationFocusTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        ASSERT_TRUE(LuaRuntime::Instance().Initialize());
        Config::ApplicationOptions options;
        options.renderBackend = Config::ApplicationOptions::RenderBackend::SOFTWARE;
        options.isHeadless = true;
        Window &window = Application::GetInstance().GetWindow();
        ASSERT_TRUE(window.InitWindow(options)) << window.GetInitError();
    }

    void TearDown() override
    {
        ReportFocus(true);
        Application::GetInstance().SetMaxFrameRate(0);
        Application::GetInstance().GetWindow().Shutdown();
    }

    static Platform::IPlatformHost &Host() { return *Application::GetInstance().GetWindow().GetPlatformHost(); }

    static void ReportFocus(const bool focused)
    {
        ASSERT_TRUE(Platform::SetReportedFocus(Host(), focused));
        Application::GetInstance().UpdateFocus();
    }

    void GiveClipboard()
    {
        ASSERT_TRUE(Platform::SetHeadlessClipboard(Host(), {.read = [this] { return clipboard; },
                                                            .write = [this](const std::string &text) {
                                                                clipboard = text;
                                                                return true;
                                                            }}));
    }

    static bool Check(const std::string &code)
    {
        const sol::protected_function_result result =
            LuaRuntime::Instance().GetState().safe_script(code, sol::script_pass_on_error);
        if (!result.valid())
        {
            const sol::error err = result;
            ADD_FAILURE() << "Lua error: " << err.what() << "\nin: " << code;
            return false;
        }
        return result.get<bool>();
    }

    std::optional<std::string> clipboard;
};

TEST_F(LuaApplicationFocusTest, IsFocusedFollowsThePlatform)
{
    EXPECT_TRUE(Check("return Application.IsFocused()"));
    ReportFocus(false);
    EXPECT_TRUE(Check("return not Application.IsFocused()"));
}

TEST_F(LuaApplicationFocusTest, TheSafeAreaIsFourNumbers)
{
    EXPECT_TRUE(Check("local l, t, r, b = Application.GetSafeAreaInsets() return l == 0 and t == 0 and r == 0 and b == 0"));
    ASSERT_TRUE(Platform::SetReportedInsets(Host(), {1, 96, 3, 48}));
    EXPECT_TRUE(Check("local l, t, r, b = Application.GetSafeAreaInsets() return l == 1 and t == 96 and r == 3 and b == 48"));
}

TEST_F(LuaApplicationFocusTest, TheMaximumFrameRateIsSetClampedAndCleared)
{
    EXPECT_TRUE(Check("return Application.GetMaxFrameRate() == 0"));
    EXPECT_TRUE(Check("Application.SetMaxFrameRate(30) return Application.GetMaxFrameRate() == 30"));
    EXPECT_TRUE(Check("Application.SetMaxFrameRate(1) return Application.GetMaxFrameRate() == " +
                      std::to_string(FramePacer::kLowestRate)));
    EXPECT_TRUE(Check("Application.SetMaxFrameRate(nil) return Application.GetMaxFrameRate() == 0"));
}

TEST_F(LuaApplicationFocusTest, ThePreferredLanguagesAreAListOfTags)
{
    std::vector<std::string> languages{"zh-Hant-TW", "en-US"};
    ASSERT_TRUE(Platform::SetReportedLanguages(Host(), [&] { return languages; }));
    EXPECT_TRUE(Check("local l = Application.GetPreferredLanguages() return #l == 2 and l[1] == 'zh-Hant-TW' and l[2] == 'en-US'"));
    languages.clear();
    EXPECT_TRUE(Check("local l = Application.GetPreferredLanguages() return type(l) == 'table' and next(l) == nil"))
        << "asked each time, and a list when there are none";
}

TEST_F(LuaApplicationFocusTest, TextGoesToTheClipboardAndBack)
{
    GiveClipboard();
    EXPECT_TRUE(Check("local text, why = Clipboard.GetText() return text == nil and why ~= nil")) << "an empty clipboard";
    EXPECT_TRUE(Check("return (Clipboard.SetText('caf\xC3\xA9'))"));
    EXPECT_EQ(clipboard, "caf\xC3\xA9");
    EXPECT_TRUE(Check("return Clipboard.GetText() == 'caf\xC3\xA9'"));
}

TEST_F(LuaApplicationFocusTest, ThereIsNoClipboardWithoutTheFocus)
{
    GiveClipboard();
    clipboard = "a password";
    ReportFocus(false);
    EXPECT_TRUE(Check("local text, why = Clipboard.GetText() return text == nil and why ~= nil"));
    EXPECT_TRUE(Check("local ok, why = Clipboard.SetText('mine') return not ok and why ~= nil"));
    EXPECT_EQ(clipboard, "a password");
}

TEST_F(LuaApplicationFocusTest, TextThatIsTooLongOrNotTextIsRefused)
{
    GiveClipboard();
    EXPECT_TRUE(Check("return (Clipboard.SetText(string.rep('a', 1024 * 1024)))"));
    EXPECT_TRUE(Check("return not Clipboard.SetText(string.rep('a', 1024 * 1024 + 1))"));
    EXPECT_TRUE(Check("return not Clipboard.SetText('a\\0b')"));
    EXPECT_TRUE(Check("return not Clipboard.SetText('\\xff')"));
    EXPECT_EQ(clipboard->size(), 1024u * 1024u) << "the last text that was accepted";
    clipboard->push_back('a');
    EXPECT_TRUE(Check("local text, why = Clipboard.GetText() return text == nil and why ~= nil"));
}

TEST_F(LuaApplicationFocusTest, APlatformWithoutAClipboardSaysSo)
{
    EXPECT_TRUE(Check("local text, why = Clipboard.GetText() return text == nil and why ~= nil"));
    EXPECT_TRUE(Check("local ok, why = Clipboard.SetText('mine') return ok == false and why ~= nil"));
}
