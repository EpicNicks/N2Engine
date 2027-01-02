// Tween and SpriteAnimation from Lua (docs/tweens.html)

#include <gtest/gtest.h>

#include <cmath>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <string_view>

#include <math/UUID.hpp>

#include "engine/GameObjectScene.hpp"
#include "engine/Logger.hpp"
#include "engine/Positionable.hpp"
#include "engine/io/ResourceLoader.hpp"
#include "engine/io/ResourcePath.hpp"
#include "engine/io/ResourceUUID.hpp"
#include "engine/rendering/Sprite2D.hpp"
#include "engine/rendering/SpriteAnimation.hpp"
#include "engine/scripting/LuaComponent.hpp"
#include "engine/scripting/LuaHandles.hpp"
#include "engine/scripting/LuaRuntime.hpp"
#include "engine/tween/Tweens.hpp"

using namespace N2Engine;
using namespace N2Engine::Scripting;
namespace fs = std::filesystem;

namespace
{
    std::string ErrorOf(const std::string &code)
    {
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

/// An object `box` (at (1, 2, 3), with a white Sprite2D `sprite`) in a scene, and a table `seen` for the callbacks
class LuaTweenTest : public ::testing::Test
{
protected:
    std::unique_ptr<Scene> _scene = Scene::Create("LuaTweens");
    GameObject::Ptr _box = GameObject::Create("Box");
    int _errors = 0;
    std::string _lastError;
    std::size_t _subscription = 0;

    static sol::state &Lua() { return LuaRuntime::Instance().GetState(); }

    void SetUp() override
    {
        ASSERT_TRUE(LuaRuntime::Instance().Initialize());
        _box->CreatePositionable();
        _box->GetPositionable()->SetPosition(Math::Vector3(1.0f, 2.0f, 3.0f));
        _box->AddComponent<Rendering::Sprite2D>();
        _scene->AddRootGameObject(_box);
        _scene->ProcessAttachQueue();
        Lua()["box"] = GameObjectRef(*_box);
        Run("seen = {} sprite = box:GetComponent('Sprite2D')");
        _subscription = Logger::logEvent += [this](const std::string_view message, const Logger::LogLevel level)
        {
            if (level == Logger::LogLevel::Error)
            {
                ++_errors;
                _lastError = message;
            }
        };
    }

    void TearDown() override
    {
        Logger::logEvent -= _subscription;
        Run("box, sprite, seen, tween, other = nil");
    }

    static void Run(const std::string &code) { EXPECT_EQ(ErrorOf(code), "") << code; }
    void Advance(const float seconds) { _scene->GetTweens().Advance(seconds); }
};

TEST_F(LuaTweenTest, MovesTurnsAndScalesAnObject)
{
    Run(R"(
        Tween.Position(box, Vector3(3, 2, 3), 1)
        Tween.LocalScale(box, Vector3(3, 3, 3), 1, { ease = 'InQuad' })
        Tween.Rotation(box, Quaternion.FromEulerAngles(0, 0, 1), 1)
    )");
    Advance(0.5f);
    const Positionable &place = *_box->GetPositionable();
    EXPECT_FLOAT_EQ(place.GetPosition().x, 2.0f);
    EXPECT_FLOAT_EQ(place.GetPosition().y, 2.0f);
    EXPECT_FLOAT_EQ(place.GetLocalScale().x, 1.5f);
    const Math::Quaternion half = place.GetRotation();
    EXPECT_GT(std::abs(half.GetX()) + std::abs(half.GetY()) + std::abs(half.GetZ()), 0.1f);
    Advance(0.5f);
    EXPECT_EQ(place.GetPosition().x, 3.0f);
    EXPECT_EQ(place.GetLocalScale().x, 3.0f);
}

TEST_F(LuaTweenTest, FromSetsTheBeginningAndTheDefaultIsReadAfterTheDelay)
{
    Run("tween = Tween.Position(box, Vector3(0, 0, 0), 1, { from = Vector3(8, 0, 0) })");
    EXPECT_EQ(_box->GetPositionable()->GetPosition().x, 8.0f) << "at once, so that no frame shows it elsewhere";
    Advance(0.25f);
    EXPECT_FLOAT_EQ(_box->GetPositionable()->GetPosition().x, 6.0f);
    Run("tween:Stop() Tween.Position(box, Vector3(0, 0, 0), 1, { delay = 1 }) box:GetPositionable():SetPosition(Vector3(100, 0, 0))");
    Advance(1.5f);
    EXPECT_FLOAT_EQ(_box->GetPositionable()->GetPosition().x, 50.0f);
}

TEST_F(LuaTweenTest, ColorAndAlphaOfAComponent)
{
    Run("sprite:SetColor(Color(1, 1, 1, 1)) tween = Tween.Color(sprite, Color(0, 1, 0, 1), 1)");
    Advance(0.5f);
    const auto *sprite = _box->GetComponent<Rendering::Sprite2D>();
    EXPECT_FLOAT_EQ(sprite->GetColor().r, 0.5f);
    EXPECT_FLOAT_EQ(sprite->GetColor().g, 1.0f);
    Run("tween:Stop() Tween.Alpha(sprite, 0, 1, { yoyo = true, loops = 2 })");
    Advance(0.25f);
    EXPECT_FLOAT_EQ(sprite->GetColor().a, 0.75f);
    EXPECT_FLOAT_EQ(sprite->GetColor().r, 0.5f) << "the rest of the colour stays";
    Advance(1.75f);
    EXPECT_FLOAT_EQ(sprite->GetColor().a, 1.0f);

    Run("tween = Tween.Alpha(sprite, 0, 1)");
    ASSERT_TRUE(_box->RemoveComponent<Rendering::Sprite2D>());
    _scene->ProcessDestroyed();
    Advance(0.5f);
    Run("assert(not tween:IsRunning())");
    EXPECT_EQ(_errors, 0) << _lastError;
}

TEST_F(LuaTweenTest, ValueCallsAFunctionWithEveryKind)
{
    Run(R"(
        Tween.Value(box, 10, 20, 1, function(v) seen.number = v end)
        Tween.Value(box, Vector2(0, 0), Vector2(2, 4), 1, function(v) seen.v2 = v end)
        Tween.Value(box, Vector3(0, 0, 0), Vector3(2, 4, 6), 1, function(v) seen.v3 = v end)
        Tween.Value(box, Color(0, 0, 0, 0), Color(1, 1, 1, 1), 1, function(v) seen.color = v end)
        Tween.Value(box, Quaternion.Identity, Quaternion.Identity, 1, function(v) seen.turn = v end)
    )");
    Advance(0.5f);
    Run("early = seen seen = {}");
    Advance(0.5f);
    Run(R"(
        assert(early.number == 15 and early.v2.y == 2 and early.v3.z == 3 and early.color.a == 0.5 and early.turn.w == 1)
        assert(seen.number == 20 and seen.v2.y == 4 and seen.v3.z == 6 and seen.color.a == 1 and seen.turn.w == 1)
        early = nil
    )");
}

TEST_F(LuaTweenTest, ItsFunctionsOutliveTheCoroutineTheyWereMadeIn)
{
    // They run in the main thread: the coroutine's is gone, or waits with values of its own on its stack
    Run(R"(
        local function start()
            Tween.Value(box, 0, 1, 1, function(v) seen.value, seen.main = v, select(2, coroutine.running()) end,
                        { onComplete = function() seen.complete = select(2, coroutine.running()) end })
        end
        coroutine.wrap(start)()
        collectgarbage()
        collectgarbage()
    )");
    Advance(0.5f);
    Run("assert(seen.value == 0.5 and seen.main == true and seen.complete == nil)");
    Advance(0.5f);
    Run("assert(seen.value == 1 and seen.complete == true)");
    EXPECT_EQ(_errors, 0) << _lastError;
}

TEST_F(LuaTweenTest, CompletesStopsAndTellsWhetherItRuns)
{
    Run(R"(
        tween = Tween.Value(box, 0, 1, 1, function(v) seen.a = v end, { onComplete = function() seen.done = (seen.done or 0) + 1 end })
        other = Tween.Value(box, 0, 1, 1, function(v) seen.b = v end, { onComplete = function() seen.never = true end })
        assert(tween:IsRunning() and seen.a == nil)
    )");
    Advance(0.25f);
    Run("other:Stop() other:Stop() assert(not other:IsRunning())");
    Advance(5.0f);
    Advance(5.0f);
    Run("assert(seen.a == 1 and seen.b == 0.25 and seen.done == 1 and not seen.never and not tween:IsRunning())");
    Run("tween = Tween.Value(box, 0, 1, 1, print) Tween.StopAll(box) assert(not tween:IsRunning())");
}

TEST_F(LuaTweenTest, ACallbackCanStopItsTweenAndStartAnother)
{
    Run(R"(
        tween = Tween.Value(box, 0, 1, 0, function() tween:Stop() end, { onComplete = function() seen.never = true end })
        Tween.Value(box, 0, 1, 0, function() end, { onComplete = function()
            Tween.Value(box, 0, 1, 1, function(v) seen.next = v end)
        end })
    )");
    Advance(0.25f);
    Run("assert(seen.next == nil and not seen.never)");
    Advance(0.25f);
    Run("assert(seen.next == 0.25 and not seen.never)");
}

TEST_F(LuaTweenTest, AnErrorIsLoggedOnceAndEndsThatTweenOnly)
{
    Run(R"(
        tween = Tween.Value(box, 0, 1, 1, function() error('broken setter') end, { onComplete = function() seen.never = true end })
        Tween.Value(box, 0, 1, 0, function() end, { onComplete = function() error('broken end') end })
        Tween.Value(box, 0, 1, 1, function(v) seen.b = v end)
    )");
    Advance(0.25f);
    EXPECT_EQ(_errors, 2);
    EXPECT_NE(_lastError.find("Tween onComplete callback error"), std::string::npos) << _lastError;
    EXPECT_NE(_lastError.find("broken end"), std::string::npos) << _lastError;
    Advance(0.25f);
    Advance(5.0f);
    EXPECT_EQ(_errors, 2);
    Run("assert(seen.b == 1 and not seen.never and not tween:IsRunning())");
}

TEST_F(LuaTweenTest, EndsWithItsObject)
{
    Run("tween = Tween.Value(box, 0, 1, 1, function(v) seen.a = v end, { onComplete = function() seen.never = true end })");
    _box->Destroy();
    _scene->ProcessDestroyed();
    Advance(5.0f);
    Run("assert(seen.a == nil and not seen.never and not tween:IsRunning())");
    EXPECT_EQ(_errors, 0) << _lastError;
    EXPECT_NE(ErrorOf("Tween.Position(box, Vector3(0, 0, 0), 1)"), "") << "as every use of a destroyed object";
}

TEST_F(LuaTweenTest, WhatMakesNoSenseIsAnErrorWithAName)
{
    const auto expect = [](const std::string &call, const std::string &text)
    {
        const std::string error = ErrorOf(call);
        EXPECT_NE(error.find(text), std::string::npos) << call << " says: " << error;
    };
    expect("Tween.Position(nil, Vector3(0, 0, 0), 1)", "Tween.Position: expected a GameObject, got nil");
    expect("Tween.Position(box, Vector3(0, 0, 0), -1)", "Tween.Position: the duration");
    expect("Tween.Position(box, Vector3(0, 0, 0), 0/0)", "Tween.Position: the duration");
    expect("Tween.Position(box, Vector3(0/0, 0, 0), 1)", "must be finite");
    expect("Tween.Position(box, Vector3(0, 0, 0), 1, 'OutQuad')", "the options must be a table");
    expect("Tween.Position(box, Vector3(0, 0, 0), 1, { easing = 'OutQuad' })", "unknown option 'easing'");
    expect("Tween.Position(box, Vector3(0, 0, 0), 1, { ease = 'Quad' })", "OutQuad");
    expect("Tween.Position(box, Vector3(0, 0, 0), 1, { from = 3 })", "from must be a Vector3");
    expect("Tween.Position(box, Vector3(0, 0, 0), 1, { delay = -1 })", "the delay");
    expect("Tween.Position(box, Vector3(0, 0, 0), 1, { delay = '1' })", "delay must be a number");
    expect("Tween.Position(box, Vector3(0, 0, 0), 1, { loops = 0 })", "loops");
    expect("Tween.Position(box, Vector3(0, 0, 0), 1, { loops = 1.5 })", "loops");
    expect("Tween.Position(box, Vector3(0, 0, 0), 1, { loops = 0/0 })", "loops");
    expect("Tween.Position(box, Vector3(0, 0, 0), 0, { loops = -1 })", "duration above 0");
    expect("Tween.Position(box, Vector3(0, 0, 0), 1, { yoyo = 1 })", "yoyo");
    expect("Tween.Position(box, Vector3(0, 0, 0), 1, { onComplete = 1 })", "onComplete");
    expect("Tween.Position(GameObject.Create('Nowhere'), Vector3(0, 0, 0), 1)", "Nowhere");
    expect("Tween.Color(box, Color(1, 1, 1, 1), 1)", "a component with a colour");
    expect("Tween.Color(nil, Color(1, 1, 1, 1), 1)", "a component with a colour");
    expect("Tween.Alpha(sprite, 1/0, 1)", "must be finite");
    expect("Tween.Value(box, 1, Vector2(0, 0), 1, print)", "from and to must both be");
    expect("Tween.Value(box, 1, 2, 1)", "must be a function");
    expect("Tween.Value(box, 1, 2, 1, print, { from = 0 })", "unknown option 'from'");
    EXPECT_EQ(_scene->GetTweens().Count(), 0u);
    Run("Tween.Position(box, Vector3(0, 0, 0), 1, nil) Tween.Position(box, Vector3(0, 0, 0), 1, {})");
    Run("assert(Tween.Ease('InQuad', 0.5) == 0.25 and Tween.Ease('OutBounce', 2) == 1)");
    expect("Tween.Ease('Quad', 0.5)", "Tween.Ease");
}

/// Tweens of a component script: its coroutines can wait for one, and its callbacks end with it
class LuaTweenScriptTest : public LuaTweenTest
{
protected:
    static inline fs::path s_root;

    static void SetUpTestSuite()
    {
        s_root = fs::temp_directory_path() / "n2engine_lua_tween_tests";
        std::error_code ec;
        fs::remove_all(s_root, ec);
        fs::create_directories(s_root / "assets" / "tween", ec);
        std::ofstream(s_root / "assets" / "tween" / "Waits.lua") << R"(
            local Waits = {}
            Waits.__index = Waits
            function Waits:Wait(target)
                return self.component:StartCoroutine(function()
                    coroutine.yield(Tween.Value(target, 0, 1, 1, function(v) seen.v = v end))
                    seen.after = true
                end)
            end
            -- What a tween calls belongs to the script the engine is running, so this is not for a call from outside
            function Waits:OnUpdate()
                local target = seen.go
                if not target then return end
                seen.go = nil
                Tween.Value(target, 0, 1, 1, function(v) seen.v = v end, { onComplete = function() seen.done = true end })
                Tween.Position(target, Vector3(5, 0, 0), 1, { onComplete = function() seen.done = true end })
            end
            return Waits
        )";
        IO::ResourceUUID::Initialize(Math::UUID::Random());
        IO::ResourceLoader::Instance().Initialize(s_root);
    }

    static void TearDownTestSuite()
    {
        std::error_code ec;
        fs::remove_all(s_root, ec);
    }

    LuaComponent *AddScript(const GameObject::Ptr &object)
    {
        auto *component = object->AddComponent<LuaComponent>();
        component->SetScript(IO::ResourcePath("res://tween/Waits.lua"));
        EXPECT_FALSE(component->HasMissingScript());
        return component;
    }

    void Call(LuaComponent *component, const char *name)
    {
        sol::table self = component->GetScriptInstance();
        const sol::protected_function function = self[name];
        const sol::protected_function_result result = function(self, GameObjectRef(*_box));
        ASSERT_TRUE(result.valid()) << LuaRuntime::ErrorText(result);
    }
};

TEST_F(LuaTweenScriptTest, ACoroutineWaitsForATween)
{
    Call(AddScript(_box), "Wait");
    _scene->AdvanceCoroutines(); // starts the tween and waits
    Advance(0.5f);
    _scene->AdvanceCoroutines();
    Run("assert(seen.v == 0.5 and not seen.after)");
    Advance(0.5f);
    _scene->AdvanceCoroutines();
    Run("assert(seen.v == 1 and seen.after)");
    EXPECT_EQ(_errors, 0) << _lastError;
}

TEST_F(LuaTweenScriptTest, StoppingItEndsTheWaitToo)
{
    Call(AddScript(_box), "Wait");
    _scene->AdvanceCoroutines();
    Run("Tween.StopAll(box)");
    _scene->AdvanceCoroutines();
    Run("assert(seen.v == nil and seen.after)");
}

TEST_F(LuaTweenScriptTest, TheCallbacksEndWithTheirScriptAndAMoveGoesOn)
{
    const auto owner = GameObject::Create("Owner");
    _scene->AddRootGameObject(owner);
    LuaComponent *script = AddScript(owner);
    Run("seen.go = box");
    script->OnUpdate();
    Advance(0.25f);
    Run("assert(seen.v == 0.25)");
    owner->Destroy();
    _scene->ProcessDestroyed();
    Advance(0.25f);
    EXPECT_EQ(_scene->GetTweens().Count(), 1u);
    Advance(0.5f);
    Run("assert(seen.v == 0.25 and not seen.done)");
    EXPECT_EQ(_box->GetPositionable()->GetPosition().x, 5.0f) << "the move is of the box, which is still there";
    EXPECT_EQ(_errors, 0) << _lastError;
}

TEST_F(LuaTweenTest, SpriteAnimationFromAScript)
{
    Run(R"(
        local a = box:AddComponent('SpriteAnimation')
        a:SetSheet(4, 2)
        local columns, rows = a:GetSheet()
        assert(columns == 4 and rows == 2)
        a:SetFrames(1, 3)
        local first, count = a:GetFrames()
        assert(first == 1 and count == 3)
        a:SetFramesPerSecond(8) a:SetLoop(false) a:SetPlayOnStart(false)
        assert(a:GetFramesPerSecond() == 8 and a:GetLoop() == false and a:GetPlayOnStart() == false)
        assert(not a:IsPlaying() and a:GetClip() == nil)
        a:Play()
        assert(a:IsPlaying() and a:GetFrame() == 1)
        assert(sprite:GetRegionOffset().x == 0.25)
        a:SetFrame(2)
        assert(a:GetFrame() == 2)
        a:Stop()
        assert(not a:IsPlaying() and a:GetFrame() == 2)
        a:AddClip('run', 4, 4)
        a:AddClip('hit', 0, 2, 20, true)
        a:Play('run')
        assert(a:GetClip() == 'run' and a:GetFrame() == 4)
    )");
    auto *animation = _box->GetComponent<Rendering::SpriteAnimation>();
    ASSERT_NE(animation, nullptr);
    animation->Step(0.125f);
    EXPECT_EQ(animation->GetFrame(), 5) << "the component's 8 frames per second";
    animation->Step(100.0f);
    EXPECT_FALSE(animation->IsPlaying()) << "and its loop, which is off";
    Run("box:GetComponent('SpriteAnimation'):Play('hit')");
    animation->Step(0.05f);
    animation->Step(0.05f);
    EXPECT_TRUE(animation->IsPlaying());
    EXPECT_NE(ErrorOf("box:GetComponent('SpriteAnimation'):Play('fly')").find("there is no clip 'fly'"), std::string::npos);
    EXPECT_NE(ErrorOf("box:GetComponent('SpriteAnimation'):AddClip('', 0, 1)").find("needs a name"), std::string::npos);
}
