#include <gtest/gtest.h>

#include <string>
#include <string_view>
#include <vector>

#include "engine/GameObjectScene.hpp"
#include "engine/Layers.hpp"
#include "engine/Logger.hpp"
#include "engine/scripting/LuaHandles.hpp"
#include "engine/scripting/LuaRuntime.hpp"
#include "engine/ui/Button.hpp"
#include "engine/ui/Canvas.hpp"
#include "engine/ui/Image.hpp"
#include "engine/ui/RectTransform.hpp"
#include "engine/ui/UISystem.hpp"
#include "engine/ui/UIText.hpp"

using namespace N2Engine;
using namespace N2Engine::Scripting;

// The UI as scripts see it: UI.CreateCanvas/CreateElement/CreateText/CreateButton, and the RectTransform,
// Canvas, Image, UIText and Button methods
class LuaUITest : public ::testing::Test
{
protected:
    static sol::state &Lua() { return LuaRuntime::Instance().GetState(); }

    static void SetUpTestSuite()
    {
        ASSERT_TRUE(LuaRuntime::Instance().Initialize());
    }

    static void Run(const std::string &code)
    {
        const sol::protected_function_result result = Lua().safe_script(code, sol::script_pass_on_error);
        if (!result.valid())
        {
            const sol::error err = result;
            FAIL() << "Lua error: " << err.what() << "\nin: " << code;
        }
    }

    template <typename T>
    static T Eval(const std::string &expression)
    {
        const sol::protected_function_result result =
            Lua().safe_script("return " + expression, sol::script_pass_on_error);
        if (!result.valid())
        {
            const sol::error err = result;
            ADD_FAILURE() << "Lua error: " << err.what() << "\nin: " << expression;
            return T{};
        }
        return result.get<T>();
    }
};

TEST_F(LuaUITest, BuildsAndLaysOutAnElement)
{
    const auto scene = Scene::Create("LuaUI_Scene");

    Run(R"(
        lua_ui_canvas = UI.CreateCanvas("HUD")
        lua_ui_canvas:GetComponent("Canvas"):SetSortOrder(3)
        lua_ui_panel = UI.CreateElement("Panel")
        lua_ui_canvas:AddChild(lua_ui_panel)
        local rt = lua_ui_panel:GetComponent("RectTransform")
        rt:SetAnchorMin(Vector2(1, 1))
        rt:SetAnchorMax(Vector2(1, 1))
        rt:SetPivot(Vector2(1, 1))
        rt:SetAnchoredPosition(Vector2(-10, -10))
        rt:SetSizeDelta(Vector2(200, 50))
        local image = lua_ui_panel:AddComponent("Image")
        image:SetColor(Color.new(1, 0, 0, 1))
        image:SetRaycastTarget(false)
    )");

    EXPECT_EQ(Eval<int>("lua_ui_canvas:GetLayer()"), Layers::UI);
    EXPECT_EQ(Eval<int>("lua_ui_panel:GetLayer()"), Layers::UI);
    EXPECT_EQ(Eval<int>("lua_ui_canvas:GetComponent('Canvas'):GetSortOrder()"), 3);
    EXPECT_FALSE(Eval<bool>("lua_ui_panel:GetComponent('Image'):GetRaycastTarget()"));
    EXPECT_FLOAT_EQ(Eval<float>("lua_ui_panel:GetComponent('Image'):GetColor().g"), 0.0f);
    EXPECT_FLOAT_EQ(Eval<float>("lua_ui_panel:GetComponent('RectTransform'):GetOffsetMin().x"), -210.0f);

    // Lay it out from C++ and read the result back in Lua
    const sol::object canvasObject = Lua()["lua_ui_canvas"];
    ASSERT_TRUE(canvasObject.valid());
    const auto canvas = canvasObject.as<GameObjectRef>().Pin();
    scene->AddRootGameObject(canvas);
    static_cast<void>(UI::UISystem::CollectGraphics(*scene, Vector2i{800, 600}));

    EXPECT_FLOAT_EQ(Eval<float>("lua_ui_panel:GetComponent('RectTransform'):GetRect().x"), 590.0f);
    EXPECT_FLOAT_EQ(Eval<float>("lua_ui_panel:GetComponent('RectTransform'):GetRect().y"), 540.0f);
    EXPECT_TRUE(Eval<bool>("lua_ui_panel:GetComponent('RectTransform'):GetRect():Contains(Vector2(600, 560))"));

    Run("lua_ui_canvas = nil; lua_ui_panel = nil");
}

TEST_F(LuaUITest, CreatesAndConfiguresText)
{
    const auto scene = Scene::Create("LuaUI_Text");

    Run(R"(
        lua_ui_text_canvas = UI.CreateCanvas("TextCanvas")
        lua_ui_label = UI.CreateText("Label", "Hello")
        lua_ui_text_canvas:AddChild(lua_ui_label)
        local rt = lua_ui_label:GetComponent("RectTransform")
        rt:SetAnchorMin(Vector2(0, 0))
        rt:SetAnchorMax(Vector2(0, 0))
        rt:SetPivot(Vector2(0, 0))
        rt:SetAnchoredPosition(Vector2(100, 50))
        rt:SetSizeDelta(Vector2(300, 100))
        lua_ui_text = lua_ui_label:GetComponent("UIText")
        lua_ui_text:SetFontSize(20)
        lua_ui_text:SetAlignment("Right", "Bottom")
        lua_ui_text:SetWrap(false)
        lua_ui_text:SetLineSpacing(1.5)
        lua_ui_text:SetLetterSpacing(0.1)
        lua_ui_text:SetColor(Color.new(0, 1, 0, 1))
        lua_ui_text:SetFont(nil)
        lua_ui_h, lua_ui_v = lua_ui_text:GetAlignment()
        lua_ui_added_go = UI.CreateElement("Added")
        lua_ui_added = lua_ui_added_go:AddComponent("UIText")
    )");

    EXPECT_EQ(Eval<int>("lua_ui_label:GetLayer()"), Layers::UI);
    EXPECT_EQ(Eval<std::string>("lua_ui_text:GetText()"), "Hello");
    EXPECT_FLOAT_EQ(Eval<float>("lua_ui_text:GetFontSize()"), 20.0f);
    EXPECT_FALSE(Eval<bool>("lua_ui_text:GetWrap()"));
    EXPECT_FLOAT_EQ(Eval<float>("lua_ui_text:GetLineSpacing()"), 1.5f);
    EXPECT_FLOAT_EQ(Eval<float>("lua_ui_text:GetLetterSpacing()"), 0.1f);
    EXPECT_FLOAT_EQ(Eval<float>("lua_ui_text:GetColor().g"), 1.0f);
    EXPECT_FLOAT_EQ(Eval<float>("lua_ui_text:GetColor().r"), 0.0f);
    EXPECT_FALSE(Eval<bool>("lua_ui_text:GetRaycastTarget()")) << "text lets the pointer through by default";
    EXPECT_EQ(Eval<std::string>("lua_ui_h"), "Right");
    EXPECT_EQ(Eval<std::string>("lua_ui_v"), "Bottom");
    EXPECT_TRUE(Eval<bool>("lua_ui_label:GetComponent('UIText') == lua_ui_text"));
    EXPECT_TRUE(Eval<bool>("lua_ui_added ~= nil and lua_ui_added:GetText() == ''"));

    Run("lua_ui_text:SetRaycastTarget(true)");
    EXPECT_TRUE(Eval<bool>("lua_ui_text:GetRaycastTarget()"));

    // An unknown alignment is an error and changes nothing; so is a font that doesn't load
    EXPECT_TRUE(Lua().safe_script(R"(
        lua_ui_text:SetAlignment("Start", "Top")
        assert(lua_ui_text:GetAlignment() == "Start")
        lua_ui_text:SetAlignment("Right", "Bottom")
    )", sol::script_pass_on_error).valid());
    EXPECT_FALSE(Lua().safe_script(R"(lua_ui_text:SetAlignment("Left", "Sideways"))", sol::script_pass_on_error)
                     .valid());
    Run("lua_ui_h, lua_ui_v = lua_ui_text:GetAlignment()");
    EXPECT_EQ(Eval<std::string>("lua_ui_h"), "Right");
    EXPECT_EQ(Eval<std::string>("lua_ui_v"), "Bottom");
    EXPECT_FALSE(Lua().safe_script(R"(lua_ui_text:SetFont("res://fonts/NoSuchFont.ttf"))", sol::script_pass_on_error)
                     .valid());

    // Lay it out from C++; the bounds are in canvas space, right- and bottom-aligned in the rect
    const sol::object canvasObject = Lua()["lua_ui_text_canvas"];
    ASSERT_TRUE(canvasObject.valid());
    scene->AddRootGameObject(canvasObject.as<GameObjectRef>().Pin());
    static_cast<void>(UI::UISystem::CollectGraphics(*scene, Vector2i{800, 600}));

    Run("lua_ui_minX, lua_ui_minY, lua_ui_maxX, lua_ui_maxY = lua_ui_text:GetBounds()");
    EXPECT_NEAR(Eval<float>("lua_ui_maxX"), 400.0f, 1e-3f);
    EXPECT_NEAR(Eval<float>("lua_ui_minY"), 50.0f, 1e-3f);
    EXPECT_GT(Eval<float>("lua_ui_minX"), 100.0f);
    EXPECT_LT(Eval<float>("lua_ui_maxY"), 150.0f);

    Run("lua_ui_text_canvas = nil; lua_ui_label = nil; lua_ui_text = nil; lua_ui_added = nil; lua_ui_added_go = nil");
}

TEST_F(LuaUITest, ConfiguresAButton)
{
    Run(R"(
        lua_ui_button_go = UI.CreateButton("Play", "Start")
        lua_ui_button = lua_ui_button_go:GetComponent("Button")
        lua_ui_button:SetNormalColor(Color.new(0.9, 0.9, 0.9, 1))
        lua_ui_button:SetHighlightedColor(Color.new(0.8, 0.8, 0.8, 1))
        lua_ui_button:SetPressedColor(Color.new(0.5, 0.5, 0.5, 1))
        lua_ui_button:SetDisabledColor(Color.new(0.2, 0.2, 0.2, 0.5))
        lua_ui_button:SetColorMultiplier(1.25)
        lua_ui_button:SetFadeDuration(0)
        lua_ui_added_button_go = UI.CreateElement("Added")
        lua_ui_added_button = lua_ui_added_button_go:AddComponent("Button")
    )");

    EXPECT_EQ(Eval<int>("lua_ui_button_go:GetLayer()"), Layers::UI);
    EXPECT_TRUE(Eval<bool>("lua_ui_button_go:GetComponent('Button') == lua_ui_button"));
    EXPECT_EQ(Eval<std::string>("lua_ui_button_go:FindChild('Label'):GetComponent('UIText'):GetText()"), "Start");
    EXPECT_FLOAT_EQ(Eval<float>("lua_ui_button:GetNormalColor().r"), 0.9f);
    EXPECT_FLOAT_EQ(Eval<float>("lua_ui_button:GetHighlightedColor().g"), 0.8f);
    EXPECT_FLOAT_EQ(Eval<float>("lua_ui_button:GetPressedColor().b"), 0.5f);
    EXPECT_FLOAT_EQ(Eval<float>("lua_ui_button:GetDisabledColor().a"), 0.5f);
    EXPECT_FLOAT_EQ(Eval<float>("lua_ui_button:GetColorMultiplier()"), 1.25f);
    EXPECT_FLOAT_EQ(Eval<float>("lua_ui_button:GetFadeDuration()"), 0.0f);
    EXPECT_TRUE(Eval<bool>("lua_ui_button:IsInteractable()"));
    EXPECT_EQ(Eval<std::string>("lua_ui_button:GetState()"), "Normal");
    EXPECT_TRUE(Eval<bool>("lua_ui_button:GetTargetGraphic() == lua_ui_button_go:GetComponent('Image')"));
    EXPECT_TRUE(Eval<bool>("lua_ui_added_button:GetTargetGraphic() == nil")) << "no graphic on its object";

    Run("lua_ui_button:SetInteractable(false)");
    EXPECT_FALSE(Eval<bool>("lua_ui_button:IsInteractable()"));
    EXPECT_EQ(Eval<std::string>("lua_ui_button:GetState()"), "Disabled");
    EXPECT_FLOAT_EQ(Eval<float>("lua_ui_button:GetCurrentTint().r"), 0.25f) << "0.2 times the multiplier 1.25";
    EXPECT_FALSE(Eval<bool>("lua_ui_button:Click()"));

    // The target graphic: a UIText, back to the default with nil, and anything else is an error
    Run("lua_ui_button:SetTargetGraphic(lua_ui_button_go:FindChild('Label'):GetComponent('UIText'))");
    EXPECT_TRUE(Eval<bool>("lua_ui_button:GetTargetGraphic() == lua_ui_button_go:FindChild('Label'):GetComponent('UIText')"));
    Run("lua_ui_button:SetTargetGraphic(nil)");
    EXPECT_TRUE(Eval<bool>("lua_ui_button:GetTargetGraphic() == lua_ui_button_go:GetComponent('Image')"));
    EXPECT_FALSE(Lua().safe_script("lua_ui_button:SetTargetGraphic(lua_ui_button)", sol::script_pass_on_error).valid());
    EXPECT_TRUE(Eval<bool>("lua_ui_button:GetTargetGraphic() == lua_ui_button_go:GetComponent('Image')"));

    Run("lua_ui_button = nil; lua_ui_button_go = nil; lua_ui_added_button = nil; lua_ui_added_button_go = nil");
}

TEST_F(LuaUITest, ButtonOnClickListeners)
{
    std::vector<std::string> logged;
    const size_t logId = Logger::logEvent += [&logged](const std::string_view message, Logger::LogLevel)
    {
        logged.emplace_back(message);
    };
    // Unsubscribed however the test ends, so a failed ASSERT can't leave the logger writing to `logged`
    struct Unsubscribe
    {
        size_t id;
        ~Unsubscribe() { Logger::logEvent -= id; }
    } unsubscribe{logId};

    Run(R"(
        lua_ui_click_go = UI.CreateButton("Clicker")
        lua_ui_click_button = lua_ui_click_go:GetComponent("Button")
        lua_ui_click_log = {}
        lua_ui_first = lua_ui_click_button:AddOnClick(function() table.insert(lua_ui_click_log, "first") end)
        lua_ui_failing = lua_ui_click_button:AddOnClick(function() error("listener failure from Lua") end)
        lua_ui_last = lua_ui_click_button:AddOnClick(function() table.insert(lua_ui_click_log, "last") end)
    )");
    EXPECT_EQ(Eval<int>("lua_ui_click_button:GetOnClickListenerCount()"), 3);

    // A click through the pointer callbacks, as the dispatcher sends them
    const sol::object goObject = Lua()["lua_ui_click_go"];
    ASSERT_TRUE(goObject.valid());
    const auto buttonObject = goObject.as<GameObjectRef>().Pin();
    auto *button = buttonObject->GetComponent<UI::Button>();
    ASSERT_NE(button, nullptr);
    button->OnMouseEnter();
    button->OnMouseDown();
    EXPECT_EQ(Eval<std::string>("lua_ui_click_button:GetState()"), "Pressed");
    button->OnMouseUpAsButton();
    button->OnMouseUp();
    EXPECT_EQ(Eval<std::string>("lua_ui_click_button:GetState()"), "Highlighted");

    EXPECT_EQ(Eval<int>("#lua_ui_click_log"), 2) << "the error didn't stop the listener after it";
    EXPECT_EQ(Eval<std::string>("lua_ui_click_log[1]"), "first");
    EXPECT_EQ(Eval<std::string>("lua_ui_click_log[2]"), "last");
    bool errorLogged = false;
    for (const std::string &message : logged)
    {
        errorLogged = errorLogged || message.find("listener failure from Lua") != std::string::npos;
    }
    EXPECT_TRUE(errorLogged) << "the Lua error is logged";

    // RemoveOnClick, also from inside a listener, and ClearOnClick
    Run(R"(
        lua_ui_click_log = {}
        lua_ui_click_button:RemoveOnClick(lua_ui_first)
        lua_ui_click_button:RemoveOnClick(lua_ui_failing)
        lua_ui_once = lua_ui_click_button:AddOnClick(function()
            table.insert(lua_ui_click_log, "once")
            lua_ui_click_button:RemoveOnClick(lua_ui_once)
        end)
        assert(lua_ui_click_button:Click())
        assert(lua_ui_click_button:Click())
    )");
    EXPECT_EQ(Eval<int>("#lua_ui_click_log"), 3);
    EXPECT_EQ(Eval<std::string>("lua_ui_click_log[1]"), "last");
    EXPECT_EQ(Eval<std::string>("lua_ui_click_log[2]"), "once");
    EXPECT_EQ(Eval<std::string>("lua_ui_click_log[3]"), "last");

    Run("lua_ui_click_button:ClearOnClick()");
    EXPECT_EQ(Eval<int>("lua_ui_click_button:GetOnClickListenerCount()"), 0);

    Run("lua_ui_click_go = nil; lua_ui_click_button = nil; lua_ui_click_log = nil");
}

TEST_F(LuaUITest, ListenersOutliveTheCoroutineTheyWereAddedIn)
{
    // Each runs in the main thread: the first coroutine is gone, the second waits with a value of its own on its stack
    Run(R"(
        lua_ui_thread_log = {}
        lua_ui_thread_go = UI.CreateButton("Threads") -- kept: the collection below would take the object
        lua_ui_thread_button = lua_ui_thread_go:GetComponent("Button")
        local function add()
            lua_ui_thread_button:AddOnClick(function()
                table.insert(lua_ui_thread_log, select(2, coroutine.running()))
            end)
        end
        coroutine.wrap(add)()
        lua_ui_thread_waiting = coroutine.create(function()
            local kept = "kept"
            add()
            coroutine.yield()
            return kept
        end)
        assert(coroutine.resume(lua_ui_thread_waiting))
        collectgarbage()
        collectgarbage()
        assert(lua_ui_thread_button:Click())
        assert(#lua_ui_thread_log == 2 and lua_ui_thread_log[1] == true and lua_ui_thread_log[2] == true)
        -- A click from inside a coroutine reaches them as well
        coroutine.wrap(function() assert(lua_ui_thread_button:Click()) end)()
        assert(#lua_ui_thread_log == 4 and lua_ui_thread_log[4] == true)
        local _, kept = coroutine.resume(lua_ui_thread_waiting)
        assert(kept == "kept")
    )");
    Run("lua_ui_thread_log, lua_ui_thread_go, lua_ui_thread_button, lua_ui_thread_waiting = nil");
}

TEST_F(LuaUITest, MakesAWorldSpaceCanvas)
{
    Run(R"(
        lua_ui_world_go = UI.CreateCanvas("World", "WorldSpace")
        lua_ui_world = lua_ui_world_go:GetComponent("Canvas")
        lua_ui_overlay_go = UI.CreateCanvas("Overlay")
        lua_ui_overlay = lua_ui_overlay_go:GetComponent("Canvas")
    )");
    EXPECT_EQ(Eval<std::string>("lua_ui_world:GetRenderMode()"), "WorldSpace");
    EXPECT_TRUE(Eval<bool>("lua_ui_world:IsWorldSpace()"));
    EXPECT_EQ(Eval<int>("lua_ui_world_go:GetLayer()"), Layers::UI);
    EXPECT_FLOAT_EQ(Eval<float>("lua_ui_world_go:GetPositionable():GetScale().x"), 0.01f);
    EXPECT_FLOAT_EQ(Eval<float>("lua_ui_world:GetSize().x"), 100.0f);
    EXPECT_EQ(Eval<std::string>("lua_ui_overlay:GetRenderMode()"), "ScreenSpaceOverlay");
    EXPECT_FALSE(Eval<bool>("lua_ui_overlay:IsWorldSpace()"));

    Run(R"(lua_ui_world:SetSize(Vector2(400, 300)))");
    EXPECT_FLOAT_EQ(Eval<float>("lua_ui_world:GetSize().y"), 300.0f);
    EXPECT_FLOAT_EQ(Eval<float>("lua_ui_world_go:GetComponent('RectTransform'):GetSizeDelta().x"), 400.0f);

    // Switching an overlay canvas to world space gives it a transform and a RectTransform
    Run(R"(lua_ui_overlay:SetRenderMode("WorldSpace"))");
    EXPECT_EQ(Eval<std::string>("lua_ui_overlay:GetRenderMode()"), "WorldSpace");
    EXPECT_TRUE(Eval<bool>("lua_ui_overlay_go:GetPositionable() ~= nil"));
    EXPECT_TRUE(Eval<bool>("lua_ui_overlay_go:GetComponent('RectTransform') ~= nil"));
    Run(R"(lua_ui_overlay:SetRenderMode("ScreenSpaceOverlay"))");
    EXPECT_EQ(Eval<std::string>("lua_ui_overlay:GetRenderMode()"), "ScreenSpaceOverlay");

    // Unknown modes raise errors and change nothing
    EXPECT_FALSE(Lua().safe_script(R"(lua_ui_world:SetRenderMode("ScreenSpaceCamera"))", sol::script_pass_on_error)
                     .valid());
    EXPECT_EQ(Eval<std::string>("lua_ui_world:GetRenderMode()"), "WorldSpace");
    EXPECT_FALSE(Lua().safe_script(R"(UI.CreateCanvas("Bad", "Sideways"))", sol::script_pass_on_error).valid());

    Run("lua_ui_world_go = nil; lua_ui_world = nil; lua_ui_overlay_go = nil; lua_ui_overlay = nil");
}

TEST_F(LuaUITest, SliderAndNineSlice)
{
    // Issue #445
    const auto scene = Scene::Create("LuaUI_Slider");
    Run(R"(
        lua_ui_slider_canvas = UI.CreateCanvas("SliderCanvas")
        lua_ui_slider_go = UI.CreateSlider("Volume")
        lua_ui_slider_canvas:AddChild(lua_ui_slider_go)
        lua_ui_slider = lua_ui_slider_go:GetComponent("Slider")
        lua_ui_slider_log = {}
        lua_ui_slider_id = lua_ui_slider:AddOnValueChanged(function(v) lua_ui_slider_log[#lua_ui_slider_log + 1] = v end)
        lua_ui_slider:SetMaxValue(10)
        lua_ui_slider:SetWholeNumbers(true)
        lua_ui_slider:SetValue(3.6)
    )");
    EXPECT_FLOAT_EQ(Eval<float>("lua_ui_slider:GetValue()"), 4.0f);
    EXPECT_FLOAT_EQ(Eval<float>("lua_ui_slider:GetNormalizedValue()"), 0.4f);
    EXPECT_EQ(Eval<int>("#lua_ui_slider_log"), 1);
    EXPECT_TRUE(Eval<bool>("lua_ui_slider:GetFillRect() ~= nil and lua_ui_slider:GetHandleRect() ~= nil"));
    EXPECT_EQ(Eval<std::string>("lua_ui_slider:GetDirection()"), "LeftToRight");
    Run("lua_ui_slider:SetDirection('TopToBottom')");
    EXPECT_EQ(Eval<std::string>("lua_ui_slider:GetDirection()"), "TopToBottom");
    EXPECT_FALSE(Lua().safe_script("lua_ui_slider:SetDirection('Sideways')", sol::script_pass_on_error).valid())
        << "an unknown direction is an error";
    EXPECT_EQ(Eval<std::string>("lua_ui_slider:GetDirection()"), "TopToBottom") << "and changes nothing";
    Run("lua_ui_slider:RemoveOnValueChanged(lua_ui_slider_id)");
    EXPECT_EQ(Eval<int>("lua_ui_slider:GetOnValueChangedListenerCount()"), 0);

    Run(R"(
        lua_ui_slice_go = UI.CreateElement("Panel")
        lua_ui_slice = lua_ui_slice_go:AddComponent("Image")
        lua_ui_slice:SetSliceBorder(8, 4, 8, 4)
        lua_ui_slice:SetFillCenter(false)
    )");
    EXPECT_TRUE(Eval<bool>("lua_ui_slice:IsSliced()"));
    EXPECT_FLOAT_EQ(Eval<float>("select(2, lua_ui_slice:GetSliceBorder())"), 4.0f);
    EXPECT_FALSE(Eval<bool>("lua_ui_slice:GetFillCenter()"));
    EXPECT_FLOAT_EQ(Eval<float>("lua_ui_slice:GetSliceScale()"), 1.0f);
}

TEST_F(LuaUITest, ScrollViewAndRectMask)
{
    // Issue #445
    const auto scene = Scene::Create("LuaUI_Scroll");
    Run(R"(
        lua_ui_scroll_canvas = UI.CreateCanvas("ScrollCanvas")
        lua_ui_scroll_go = UI.CreateScrollView("List")
        lua_ui_scroll_canvas:AddChild(lua_ui_scroll_go)
        lua_ui_scroll = lua_ui_scroll_go:GetComponent("ScrollView")
        lua_ui_scroll_log = {}
        lua_ui_scroll:AddOnValueChanged(function(x, y) lua_ui_scroll_log[#lua_ui_scroll_log + 1] = y end)
    )");
    const sol::object canvasObject = Lua()["lua_ui_scroll_canvas"];
    ASSERT_TRUE(canvasObject.valid());
    scene->AddRootGameObject(canvasObject.as<GameObjectRef>().Pin());
    static_cast<void>(UI::UISystem::CollectGraphics(*scene, Vector2i{800, 600}));

    EXPECT_TRUE(Eval<bool>("lua_ui_scroll_go:GetComponent('RectMask') ~= nil"));
    EXPECT_TRUE(Eval<bool>("lua_ui_scroll:GetVertical()"));
    EXPECT_EQ(Eval<std::string>("lua_ui_scroll:GetMovementType()"), "Elastic");
    EXPECT_FLOAT_EQ(Eval<float>("select(2, lua_ui_scroll:GetNormalizedPosition())"), 1.0f);
    EXPECT_TRUE(Eval<bool>("lua_ui_scroll:GetContent() ~= nil"));
    EXPECT_TRUE(Eval<bool>("lua_ui_scroll:GetVerticalScrollbar() ~= nil"));
    EXPECT_TRUE(Eval<bool>("lua_ui_scroll:GetHorizontalScrollbar() == nil"));

    Run(R"(
        lua_ui_scroll:SetVerticalNormalizedPosition(0.5)
        lua_ui_scroll:SetMovementType("Clamped")
        lua_ui_scroll:Scroll(0, 100)
    )");
    EXPECT_FLOAT_EQ(Eval<float>("lua_ui_scroll:GetVerticalNormalizedPosition()"), 1.0f) << "clamped at the top";
    EXPECT_EQ(Eval<int>("#lua_ui_scroll_log"), 2);
    EXPECT_FLOAT_EQ(Eval<float>("lua_ui_scroll_log[1]"), 0.5f);
    EXPECT_EQ(Eval<int>("lua_ui_scroll:GetOnValueChangedListenerCount()"), 1);
    EXPECT_FALSE(Lua().safe_script(R"(lua_ui_scroll:SetMovementType("Bouncy"))", sol::script_pass_on_error).valid());
    EXPECT_EQ(Eval<std::string>("lua_ui_scroll:GetMovementType()"), "Clamped");

    Run("lua_ui_scroll_canvas = nil; lua_ui_scroll_go = nil; lua_ui_scroll = nil; lua_ui_scroll_log = nil");
}

TEST_F(LuaUITest, LayoutGroupsAndContentSizeFitter)
{
    // Issue #445
    const auto scene = Scene::Create("LuaUI_Layout");
    Run(R"(
        lua_ui_layout_canvas = UI.CreateCanvas("LayoutCanvas")
        lua_ui_layout_list = UI.CreateElement("List")
        lua_ui_layout_canvas:AddChild(lua_ui_layout_list)
        local rt = lua_ui_layout_list:GetComponent("RectTransform")
        rt:SetAnchorMin(Vector2(0, 1))
        rt:SetAnchorMax(Vector2(0, 1))
        rt:SetPivot(Vector2(0, 1))
        rt:SetAnchoredPosition(Vector2(0, 0))
        lua_ui_layout_group = lua_ui_layout_list:AddComponent("VerticalLayoutGroup")
        lua_ui_layout_group:SetPadding(4, 4, 6, 6)
        lua_ui_layout_group:SetSpacing(2)
        lua_ui_layout_group:SetChildAlignment("UpperCenter")
        lua_ui_layout_fitter = lua_ui_layout_list:AddComponent("ContentSizeFitter")
        lua_ui_layout_fitter:SetHorizontalFit("PreferredSize")
        for i = 1, 3 do
            local item = UI.CreateElement("Item" .. i)
            item:GetComponent("RectTransform"):SetSizeDelta(Vector2(50, 20))
            lua_ui_layout_list:AddChild(item)
        end
        lua_ui_layout_grid_go = UI.CreateElement("Grid")
        lua_ui_layout_grid = lua_ui_layout_grid_go:AddComponent("GridLayoutGroup")
        lua_ui_layout_grid:SetConstraint("FixedColumnCount")
        lua_ui_layout_grid:SetConstraintCount(4)
        lua_ui_layout_grid:SetCellSize(Vector2(32, 32))
        lua_ui_layout_element_go = UI.CreateElement("E")
        lua_ui_layout_element = lua_ui_layout_element_go:AddComponent("LayoutElement")
        lua_ui_layout_element:SetPreferredHeight(12)
    )");
    const sol::object canvasObject = Lua()["lua_ui_layout_canvas"];
    ASSERT_TRUE(canvasObject.valid());
    scene->AddRootGameObject(canvasObject.as<GameObjectRef>().Pin());
    static_cast<void>(UI::UISystem::CollectGraphics(*scene, Vector2i{800, 600}));

    // 3 x 20 + 2 x 2 + 12 high, 50 + 8 wide
    EXPECT_FLOAT_EQ(Eval<float>("lua_ui_layout_list:GetComponent('RectTransform'):GetRect().height"), 76.0f);
    EXPECT_FLOAT_EQ(Eval<float>("lua_ui_layout_list:GetComponent('RectTransform'):GetRect().width"), 58.0f);
    EXPECT_FLOAT_EQ(Eval<float>("select(2, lua_ui_layout_group:GetPreferredSize())"), 76.0f);
    EXPECT_FLOAT_EQ(Eval<float>("select(3, lua_ui_layout_group:GetPadding())"), 6.0f);
    EXPECT_FLOAT_EQ(Eval<float>("lua_ui_layout_group:GetSpacing()"), 2.0f);
    EXPECT_EQ(Eval<std::string>("lua_ui_layout_group:GetChildAlignment()"), "UpperCenter");
    EXPECT_EQ(Eval<std::string>("lua_ui_layout_fitter:GetHorizontalFit()"), "PreferredSize");
    EXPECT_EQ(Eval<std::string>("lua_ui_layout_fitter:GetVerticalFit()"), "PreferredSize");
    EXPECT_EQ(Eval<std::string>("lua_ui_layout_grid:GetConstraint()"), "FixedColumnCount");
    EXPECT_EQ(Eval<int>("lua_ui_layout_grid:GetConstraintCount()"), 4);
    EXPECT_FLOAT_EQ(Eval<float>("lua_ui_layout_grid:GetCellSize().x"), 32.0f);
    EXPECT_FLOAT_EQ(Eval<float>("lua_ui_layout_element:GetPreferredHeight()"), 12.0f);
    EXPECT_FLOAT_EQ(Eval<float>("lua_ui_layout_element:GetPreferredWidth()"), -1.0f);
    EXPECT_FALSE(Lua().safe_script(R"(lua_ui_layout_group:SetChildAlignment("Somewhere"))", sol::script_pass_on_error).valid());
    EXPECT_FALSE(Lua().safe_script(R"(lua_ui_layout_fitter:SetVerticalFit("MinSize"))", sol::script_pass_on_error).valid());
    EXPECT_FALSE(Lua().safe_script(R"(lua_ui_layout_grid:SetConstraint("Diagonal"))", sol::script_pass_on_error).valid());

    Run("lua_ui_layout_canvas = nil; lua_ui_layout_list = nil; lua_ui_layout_group = nil; lua_ui_layout_fitter = nil; "
        "lua_ui_layout_grid = nil; lua_ui_layout_element = nil; lua_ui_layout_grid_go = nil; lua_ui_layout_element_go = nil");
}

TEST_F(LuaUITest, RotatesAndScalesAnElement)
{
    // Issue #445
    const auto scene = Scene::Create("LuaUI_Rotation");
    Run(R"(
        lua_ui_rot_canvas = UI.CreateCanvas("RotationCanvas")
        lua_ui_rot = UI.CreateElement("Turned")
        lua_ui_rot_canvas:AddChild(lua_ui_rot)
        local rt = lua_ui_rot:GetComponent("RectTransform")
        rt:SetAnchorMin(Vector2(0, 0))
        rt:SetAnchorMax(Vector2(0, 0))
        rt:SetAnchoredPosition(Vector2(100, 100))
        rt:SetSizeDelta(Vector2(100, 40))
        rt:SetRotation(90)
        rt:SetScale(Vector2(2, 1))
    )");
    const auto canvas = Lua()["lua_ui_rot_canvas"].get<GameObjectRef>().Pin();
    scene->AddRootGameObject(canvas);
    static_cast<void>(UI::UISystem::CollectGraphics(*scene, Vector2i{800, 600}));

    EXPECT_FLOAT_EQ(Eval<float>("lua_ui_rot:GetComponent('RectTransform'):GetRotation()"), 90.0f);
    EXPECT_FLOAT_EQ(Eval<float>("lua_ui_rot:GetComponent('RectTransform'):GetScale().x"), 2.0f);
    // Centre (100, 100); the right edge's middle (150, 100) goes 100 up (doubled)
    EXPECT_NEAR(Eval<float>("lua_ui_rot:GetComponent('RectTransform'):LocalToCanvas(Vector2(150, 100)).y"), 200.0f, 1e-3f);
    EXPECT_NEAR(Eval<float>("lua_ui_rot:GetComponent('RectTransform'):CanvasToLocal(Vector2(100, 200)).x"), 150.0f, 1e-3f);
    EXPECT_EQ(Eval<int>("#lua_ui_rot:GetComponent('RectTransform'):GetCanvasCorners()"), 4);
    // The bottom-left corner goes to the bottom-right
    EXPECT_NEAR(Eval<float>("lua_ui_rot:GetComponent('RectTransform'):GetCanvasCorners()[1].x"), 120.0f, 1e-3f);
    EXPECT_NEAR(Eval<float>("lua_ui_rot:GetComponent('RectTransform'):GetCanvasCorners()[1].y"), 0.0f, 1e-3f);
    Run("lua_ui_rot:GetComponent('RectTransform'):SetScale(Vector2(0, 1))");
    static_cast<void>(UI::UISystem::CollectGraphics(*scene, Vector2i{800, 600}));
    EXPECT_TRUE(Eval<bool>("lua_ui_rot:GetComponent('RectTransform'):CanvasToLocal(Vector2(0, 0)) == nil"));

    Run("lua_ui_rot_canvas = nil; lua_ui_rot = nil");
}

TEST_F(LuaUITest, ScalesACanvasForTheWindow)
{
    // Issue #445
    const auto scene = Scene::Create("LuaUI_Scaler");
    Run(R"(
        lua_ui_scaled = UI.CreateCanvas("Scaled")
        local scaler = lua_ui_scaled:AddComponent("CanvasScaler")
        scaler:SetReferenceResolution(Vector2(400, 300))
        scaler:SetScreenMatchMode("Expand")
        lua_ui_scaled_panel = UI.CreateElement("Panel")
        lua_ui_scaled:AddChild(lua_ui_scaled_panel)
    )");
    const auto canvas = Lua()["lua_ui_scaled"].get<GameObjectRef>().Pin();
    scene->AddRootGameObject(canvas);
    static_cast<void>(UI::UISystem::CollectGraphics(*scene, Vector2i{800, 900}));

    EXPECT_FLOAT_EQ(Eval<float>("lua_ui_scaled:GetComponent('CanvasScaler'):GetAppliedScale()"), 2.0f);
    EXPECT_EQ(Eval<std::string>("lua_ui_scaled:GetComponent('CanvasScaler'):GetScreenMatchMode()"), "Expand");
    EXPECT_EQ(Eval<std::string>("lua_ui_scaled:GetComponent('CanvasScaler'):GetUIScaleMode()"), "ScaleWithScreenSize");
    // The panel is in the middle of a 400 x 450 canvas
    EXPECT_FLOAT_EQ(Eval<float>("lua_ui_scaled_panel:GetComponent('RectTransform'):GetRect().y"), 175.0f);
    Run(R"(
        local ok = pcall(function() lua_ui_scaled:GetComponent("CanvasScaler"):SetUIScaleMode("Huge") end)
        assert(not ok)
        lua_ui_scaled:GetComponent("CanvasScaler"):SetUIScaleMode("ConstantPixelSize")
        lua_ui_scaled:GetComponent("CanvasScaler"):SetScaleFactor(3)
    )");
    static_cast<void>(UI::UISystem::CollectGraphics(*scene, Vector2i{800, 900}));
    EXPECT_FLOAT_EQ(Eval<float>("lua_ui_scaled:GetComponent('CanvasScaler'):GetAppliedScale()"), 3.0f);

    // The physical-size mode: unknown DPI uses the fallback, UI.SetScreenDpi sets the screen's
    Run(R"(
        local scaler = lua_ui_scaled:GetComponent("CanvasScaler")
        scaler:SetUIScaleMode("ConstantPhysicalSize")
        scaler:SetPhysicalUnit("Inches")
        scaler:SetFallbackScreenDpi(100)
        assert(not pcall(function() scaler:SetPhysicalUnit("Furlongs") end))
        assert(scaler:GetPhysicalUnit() == "Inches")
        assert(scaler:GetFallbackScreenDpi() == 100)
        assert(UI.GetScreenDpi() == 0)
        assert(UI.GetPlatformScreenDpi() == 0)
    )");
    EXPECT_EQ(Eval<std::string>("lua_ui_scaled:GetComponent('CanvasScaler'):GetUIScaleMode()"), "ConstantPhysicalSize");
    static_cast<void>(UI::UISystem::CollectGraphics(*scene, Vector2i{800, 900}));
    EXPECT_FLOAT_EQ(Eval<float>("lua_ui_scaled:GetComponent('CanvasScaler'):GetAppliedScale()"), 100.0f);
    Run("UI.SetScreenDpi(160)");
    EXPECT_FLOAT_EQ(Eval<float>("UI.GetScreenDpi()"), 160.0f);
    static_cast<void>(UI::UISystem::CollectGraphics(*scene, Vector2i{800, 900}));
    EXPECT_FLOAT_EQ(Eval<float>("lua_ui_scaled:GetComponent('CanvasScaler'):GetAppliedScale()"), 160.0f);
    Run("UI.SetScreenDpi(0)");
    // The platform's (issue #478), used once the game's is 0
    UI::UISystem::SetPlatformScreenDpi(120.0f);
    EXPECT_FLOAT_EQ(Eval<float>("UI.GetPlatformScreenDpi()"), 120.0f);
    EXPECT_FLOAT_EQ(Eval<float>("UI.GetScreenDpi()"), 120.0f);
    UI::UISystem::SetPlatformScreenDpi(0.0f);

    Run("lua_ui_scaled = nil; lua_ui_scaled_panel = nil");
}

TEST_F(LuaUITest, SetsATextsOverflow)
{
    // Issue #445
    Run(R"(
        lua_ui_over = UI.CreateText("Long", "A long line of text")
        lua_ui_over_text = lua_ui_over:GetComponent("UIText")
        assert(lua_ui_over_text:GetOverflow() == "Overflow")
        lua_ui_over_text:SetOverflow("Ellipsis")
        assert(lua_ui_over_text:GetOverflow() == "Ellipsis")
        assert(not pcall(function() lua_ui_over_text:SetOverflow("Scroll") end))
        assert(lua_ui_over_text:GetOverflow() == "Ellipsis")
        assert(type(lua_ui_over_text:IsOverflowing()) == "boolean")
    )");
    Run("lua_ui_over = nil; lua_ui_over_text = nil");
}

TEST_F(LuaUITest, TurnsOnRichText)
{
    // Issue #445
    Run(R"(
        lua_ui_rich = UI.CreateText("Rich", "<b>Hi</b> <color=red>there</color>")
        lua_ui_rich_text = lua_ui_rich:GetComponent("UIText")
        assert(lua_ui_rich_text:GetRichText() == false)
        lua_ui_rich_text:SetRichText(true)
        assert(lua_ui_rich_text:GetRichText())
        assert(lua_ui_rich_text:GetPlainText() == "Hi there", lua_ui_rich_text:GetPlainText())
    )");
    Run("lua_ui_rich = nil; lua_ui_rich_text = nil");
}

TEST_F(LuaUITest, SelectsAndNavigates)
{
    // Issue #445
    Run(R"(
        lua_ui_nav_events = {}
        lua_ui_nav = UI.CreateButton("NavButton", "Go")
        lua_ui_nav_other = UI.CreateButton("Other", "No")
        local clicks = 0
        lua_ui_nav:GetComponent("Button"):AddOnClick(function() table.insert(lua_ui_nav_events, "click") end)
        assert(UI.GetSelected() == nil)
        assert(UI.IsNavigationEnabled())
        UI.SetSelected(lua_ui_nav)
        assert(UI.GetSelected():GetName() == "NavButton")
        assert(lua_ui_nav:GetComponent("Button"):GetState() == "Selected")
        UI.Submit()
        assert(#lua_ui_nav_events == 1)
        assert(not pcall(function() UI.SetSelected(5) end))
        assert(not pcall(function() UI.MoveSelection("Sideways") end))
        local navigation = lua_ui_nav:AddComponent("Navigation")
        assert(navigation:GetMode() == "Automatic")
        navigation:SetMode("Explicit")
        navigation:SetNeighbor("Down", lua_ui_nav_other:GetComponent("RectTransform"))
        assert(navigation:GetNeighbor("Down") ~= nil)
        assert(navigation:GetNeighbor("Up") == nil)
        assert(not pcall(function() navigation:SetMode("Sideways") end))
        lua_ui_nav:GetComponent("Button"):SetSelectedColor(Color.new(1, 0, 0, 1))
        assert(lua_ui_nav:GetComponent("Button"):GetSelectedColor().g == 0)
        UI.SetSelected(nil)
        assert(UI.GetSelected() == nil)
        UI.SetNavigationEnabled(false)
        assert(not UI.IsNavigationEnabled())
        UI.SetNavigationEnabled(true)
        assert(not UI.IsConsumingNavigationInput())
        UI.SetConsumeNavigationInput(true)
        assert(UI.IsConsumingNavigationInput())
        UI.SetConsumeNavigationInput(false)
        assert(not UI.IsConsumingNavigationInput())
        assert(UI.WasSubmitPressed() == false and UI.WasCancelPressed() == false)
    )");
    Run("lua_ui_nav = nil; lua_ui_nav_other = nil; lua_ui_nav_events = nil");
}
