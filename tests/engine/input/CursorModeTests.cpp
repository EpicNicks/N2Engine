#include <gtest/gtest.h>

#include <functional>
#include <optional>
#include <string>
#include <vector>

#include <engine/input/InputDevice.hpp>
#include <engine/input/InputTypes.hpp>
#include <engine/input/Mouse.hpp>

// Cursor modes (issue #556; docs/input.html#cursor-modes): Normal, Hidden and Locked on the Mouse, applied to its device.
// Locked keeps GetPosition at the window's centre and reports relative movement; the first delta after a mode change is
// zero; losing the focus releases the lock and refocusing restores it; without a window nothing changes.
using namespace N2Engine;
using namespace N2Engine::Input;

namespace
{
    /// A device whose cursor, focus and size the test sets, and which records the modes applied to it
    class CursorDevice final : public InputDevice
    {
    public:
        CursorPoint cursor{10.0, 20.0};
        std::optional<Math::Vector2> size = Math::Vector2(800.0f, 600.0f);
        bool focused = true;
        bool canLock = true;
        bool rawSupported = true;
        bool rawOn = false;
        CursorMode mode = CursorMode::Normal;
        std::vector<CursorMode> applied;

        bool IsKeyDown(Key) const override { return false; }
        bool IsMouseButtonDown(MouseButton) const override { return false; }
        std::optional<Math::Vector2> CursorPosition() const override
        {
            return Math::Vector2(static_cast<float>(cursor.x), static_cast<float>(cursor.y));
        }
        bool GetGamepadState(int, GamepadState &) const override { return false; }
        bool IsJoystickPresent(int) const override { return false; }
        bool IsGamepad(int) const override { return false; }
        std::string GamepadName(int) const override { return {}; }
        void SetStickyInput(bool) override {}
        void SetScrollHandler(std::function<void(Math::Vector2)>) override {}
        void SetTextHandler(std::function<void(unsigned int)>) override {}

        bool ApplyCursorMode(const CursorMode wanted) override
        {
            if (wanted == CursorMode::Locked && !canLock)
            {
                return false;
            }
            mode = wanted;
            applied.push_back(wanted);
            return true;
        }
        std::optional<CursorPoint> PreciseCursorPosition() const override { return cursor; }
        std::optional<Math::Vector2> CursorAreaSize() const override { return size; }
        bool IsFocused() const override { return focused; }
        bool SetRawMotion(const bool on) override
        {
            rawOn = rawSupported && on;
            return rawOn;
        }
    };
}

TEST(CursorModeTest, NamesRoundTripAndUnknownNamesAreRefused)
{
    for (const CursorMode mode : {CursorMode::Normal, CursorMode::Hidden, CursorMode::Locked})
    {
        EXPECT_EQ(Mouse::ParseCursorMode(Mouse::CursorModeName(mode)), mode);
    }
    EXPECT_FALSE(Mouse::ParseCursorMode("locked").has_value()) << "names are exact";
    EXPECT_FALSE(Mouse::ParseCursorMode("Confined").has_value());
    EXPECT_FALSE(Mouse::ParseCursorMode("").has_value());
}

TEST(CursorModeTest, NormalAndHiddenReportThePositionAsBefore)
{
    CursorDevice device;
    Mouse mouse(&device);
    EXPECT_EQ(mouse.GetCursorMode(), CursorMode::Normal);
    EXPECT_TRUE(device.applied.empty()) << "a Normal cursor is left alone";

    mouse.SetCursorMode(CursorMode::Hidden);
    EXPECT_EQ(device.mode, CursorMode::Hidden) << "applied at once, not at the next Update";
    EXPECT_FALSE(mouse.IsCursorLocked());

    device.cursor = CursorPoint{30.0, 25.0};
    mouse.Update();
    EXPECT_EQ(mouse.GetPosition(), Math::Vector2(30.0f, 25.0f));
    EXPECT_EQ(mouse.GetPositionDelta(), Math::Vector2(0.0f, 0.0f)) << "the first delta after a mode change is zero";

    device.cursor = CursorPoint{35.0, 20.0};
    mouse.Update();
    EXPECT_EQ(mouse.GetPosition(), Math::Vector2(35.0f, 20.0f));
    EXPECT_EQ(mouse.GetPositionDelta(), Math::Vector2(5.0f, -5.0f));
}

TEST(CursorModeTest, LockedHoldsTheCentreAndReportsRelativeMovement)
{
    CursorDevice device;
    Mouse mouse(&device);
    mouse.Update();

    mouse.SetCursorMode(CursorMode::Locked);
    EXPECT_EQ(device.mode, CursorMode::Locked);
    EXPECT_TRUE(mouse.IsCursorLocked());
    EXPECT_TRUE(device.rawOn) << "raw motion is on by default where the system has it";

    // Locking moves the system's cursor to a virtual position: no jump
    device.cursor = CursorPoint{400.0, 300.0};
    mouse.Update();
    EXPECT_EQ(mouse.GetPosition(), Math::Vector2(400.0f, 300.0f)) << "the window's centre";
    EXPECT_EQ(mouse.GetPositionDelta(), Math::Vector2(0.0f, 0.0f));

    // Far beyond the window's edge: the delta keeps coming, the position stays at the centre
    device.cursor = CursorPoint{5400.0, 290.0};
    mouse.Update();
    EXPECT_EQ(mouse.GetPosition(), Math::Vector2(400.0f, 300.0f));
    EXPECT_EQ(mouse.GetPositionDelta(), Math::Vector2(5000.0f, -10.0f));

    // A virtual position too large for a float to tell 1 apart: the difference is taken in double first
    device.cursor = CursorPoint{1.0e9, 290.0};
    mouse.Update();
    device.cursor = CursorPoint{1.0e9 + 1.0, 290.5};
    mouse.Update();
    EXPECT_EQ(mouse.GetPositionDelta(), Math::Vector2(1.0f, 0.5f));

    // The window resized: the centre follows
    device.size = Math::Vector2(1000.0f, 500.0f);
    mouse.Update();
    EXPECT_EQ(mouse.GetPosition(), Math::Vector2(500.0f, 250.0f));
}

TEST(CursorModeTest, UnlockingDoesNotJump)
{
    CursorDevice device;
    Mouse mouse(&device);
    mouse.SetCursorMode(CursorMode::Locked);
    device.cursor = CursorPoint{9000.0, -9000.0};
    mouse.Update();

    mouse.SetCursorMode(CursorMode::Normal);
    EXPECT_EQ(device.mode, CursorMode::Normal);
    EXPECT_FALSE(mouse.IsCursorLocked());
    device.cursor = CursorPoint{100.0, 100.0};
    mouse.Update();
    EXPECT_EQ(mouse.GetPosition(), Math::Vector2(100.0f, 100.0f));
    EXPECT_EQ(mouse.GetPositionDelta(), Math::Vector2(0.0f, 0.0f));
}

TEST(CursorModeTest, LosingTheFocusReleasesTheLockAndRefocusRestoresIt)
{
    CursorDevice device;
    Mouse mouse(&device);
    mouse.SetCursorMode(CursorMode::Locked);
    mouse.Update();

    device.focused = false;
    mouse.Update();
    EXPECT_EQ(device.mode, CursorMode::Normal) << "the person gets the cursor back for the other window";
    EXPECT_FALSE(mouse.IsCursorLocked());
    EXPECT_EQ(mouse.GetCursorMode(), CursorMode::Locked) << "the game's request is kept";

    // Moving over other windows turns nothing
    device.cursor = CursorPoint{-300.0, 50.0};
    mouse.Update();
    EXPECT_EQ(mouse.GetPositionDelta(), Math::Vector2(0.0f, 0.0f));
    device.cursor = CursorPoint{-200.0, 80.0};
    mouse.Update();
    EXPECT_EQ(mouse.GetPositionDelta(), Math::Vector2(0.0f, 0.0f));

    device.focused = true;
    device.cursor = CursorPoint{7000.0, 7000.0}; // where the system puts the virtual cursor back
    mouse.Update();
    EXPECT_EQ(device.mode, CursorMode::Locked);
    EXPECT_TRUE(mouse.IsCursorLocked());
    EXPECT_EQ(mouse.GetPositionDelta(), Math::Vector2(0.0f, 0.0f)) << "coming back does not jerk the camera";
    EXPECT_EQ(mouse.GetPosition(), Math::Vector2(400.0f, 300.0f));

    device.cursor = CursorPoint{7003.0, 7000.0};
    mouse.Update();
    EXPECT_EQ(mouse.GetPositionDelta(), Math::Vector2(3.0f, 0.0f));
}

TEST(CursorModeTest, LockingWhileUnfocusedWaitsForTheFocus)
{
    CursorDevice device;
    device.focused = false;
    Mouse mouse(&device);
    mouse.SetCursorMode(CursorMode::Locked);
    EXPECT_EQ(device.mode, CursorMode::Normal);
    EXPECT_FALSE(mouse.IsCursorLocked());

    device.focused = true;
    mouse.Update();
    EXPECT_TRUE(mouse.IsCursorLocked());
}

TEST(CursorModeTest, ADeviceThatCannotLockIsAskedOnce)
{
    CursorDevice device;
    device.canLock = false;
    Mouse mouse(&device);
    mouse.SetCursorMode(CursorMode::Locked);
    mouse.Update();
    mouse.Update();
    EXPECT_FALSE(mouse.IsCursorLocked());
    EXPECT_EQ(mouse.GetCursorMode(), CursorMode::Locked);
    EXPECT_EQ(device.mode, CursorMode::Normal);
    EXPECT_TRUE(device.applied.empty());

    // Asking for another mode works as usual
    mouse.SetCursorMode(CursorMode::Hidden);
    EXPECT_EQ(device.mode, CursorMode::Hidden);
}

TEST(CursorModeTest, VisibleIsShorthandForTheMode)
{
    CursorDevice device;
    Mouse mouse(&device);
    EXPECT_TRUE(mouse.IsCursorVisible());

    mouse.SetCursorVisible(false);
    EXPECT_EQ(mouse.GetCursorMode(), CursorMode::Hidden);
    EXPECT_EQ(device.mode, CursorMode::Hidden);
    EXPECT_FALSE(mouse.IsCursorVisible());

    mouse.SetCursorVisible(true);
    EXPECT_EQ(mouse.GetCursorMode(), CursorMode::Normal);
    EXPECT_EQ(device.mode, CursorMode::Normal);

    // Hiding a locked cursor keeps the lock; showing it releases the lock
    mouse.SetCursorMode(CursorMode::Locked);
    mouse.SetCursorVisible(false);
    EXPECT_EQ(mouse.GetCursorMode(), CursorMode::Locked);
    EXPECT_TRUE(mouse.IsCursorLocked());
    EXPECT_FALSE(mouse.IsCursorVisible());
    mouse.SetCursorVisible(true);
    EXPECT_EQ(mouse.GetCursorMode(), CursorMode::Normal);
    EXPECT_FALSE(mouse.IsCursorLocked());
    EXPECT_EQ(device.mode, CursorMode::Normal);
}

TEST(CursorModeTest, RawMotionCanBeTurnedOff)
{
    CursorDevice device;
    Mouse mouse(&device);
    EXPECT_TRUE(mouse.GetRawMotion());
    mouse.SetCursorMode(CursorMode::Locked);
    EXPECT_TRUE(device.rawOn);
    mouse.SetRawMotion(false);
    EXPECT_FALSE(mouse.GetRawMotion());
    EXPECT_FALSE(device.rawOn) << "applied at once while locked";

    mouse.SetCursorMode(CursorMode::Normal);
    mouse.SetCursorMode(CursorMode::Locked);
    EXPECT_FALSE(device.rawOn) << "the choice is kept for the next lock";
}

TEST(CursorModeTest, DestroyingTheMouseGivesTheCursorBack)
{
    CursorDevice device;
    {
        Mouse mouse(&device);
        mouse.SetCursorMode(CursorMode::Locked);
        EXPECT_EQ(device.mode, CursorMode::Locked);
    }
    EXPECT_EQ(device.mode, CursorMode::Normal);
}

TEST(CursorModeTest, WithoutAWindowNothingChanges)
{
    Mouse mouse(nullptr);
    mouse.SetCursorMode(CursorMode::Locked);
    EXPECT_EQ(mouse.GetCursorMode(), CursorMode::Locked);
    EXPECT_FALSE(mouse.IsCursorLocked());

    // Injected pointers still work as before
    mouse.InjectPointer(Math::Vector2(5.0f, 5.0f), 0);
    mouse.Update();
    mouse.InjectPointer(Math::Vector2(8.0f, 1.0f), 0);
    mouse.Update();
    EXPECT_EQ(mouse.GetPositionDelta(), Math::Vector2(3.0f, -4.0f));
}

TEST(CursorModeTest, InjectedMotionIsRelative)
{
    // Without a window the position moves by the delta
    Mouse headless(nullptr);
    headless.InjectPointer(Math::Vector2(10.0f, 10.0f), 0);
    headless.Update();
    headless.InjectPointerMotion(Math::Vector2(4.0f, -2.0f), Mouse::ButtonBit(0));
    headless.Update();
    EXPECT_EQ(headless.GetPositionDelta(), Math::Vector2(4.0f, -2.0f));
    EXPECT_EQ(headless.GetPosition(), Math::Vector2(14.0f, 8.0f));
    EXPECT_TRUE(headless.GetButtonDown(0));

    // While locked the position stays at the centre
    CursorDevice device;
    Mouse mouse(&device);
    mouse.SetCursorMode(CursorMode::Locked);
    mouse.Update();
    mouse.InjectPointerMotion(Math::Vector2(-25.0f, 12.0f), 0);
    mouse.Update();
    EXPECT_EQ(mouse.GetPositionDelta(), Math::Vector2(-25.0f, 12.0f));
    EXPECT_EQ(mouse.GetPosition(), Math::Vector2(400.0f, 300.0f));
}
