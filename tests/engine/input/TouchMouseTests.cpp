#include <gtest/gtest.h>

#include "engine/input/TouchMouse.hpp"

using namespace N2Engine::Input;

TEST(TouchMouseTest, ATapShorterThanAFrameReadsAsHeldForOneFrame)
{
    TouchMouse mouse;
    mouse.Down(0, {10.0f, 20.0f});
    mouse.Up(0, {11.0f, 21.0f});
    EXPECT_TRUE(mouse.IsDown()) << "no frame has read the press";
    EXPECT_FLOAT_EQ(mouse.Position().x, 11.0f);
    mouse.EndFrame();
    EXPECT_FALSE(mouse.IsDown()) << "the next frame sees the release";
}

TEST(TouchMouseTest, AHeldFingerStaysDownUntilLifted)
{
    TouchMouse mouse;
    mouse.Down(0, {10.0f, 20.0f});
    mouse.EndFrame();
    EXPECT_TRUE(mouse.IsDown());
    mouse.Move(0, {30.0f, 40.0f});
    mouse.EndFrame();
    EXPECT_TRUE(mouse.IsDown());
    EXPECT_FLOAT_EQ(mouse.Position().y, 40.0f);
    mouse.Up(0, {30.0f, 40.0f});
    EXPECT_FALSE(mouse.IsDown()) << "a press already read is released at once";
}

TEST(TouchMouseTest, TheMouseStaysWithTheFingerThatTookIt)
{
    TouchMouse mouse;
    mouse.Down(0, {10.0f, 10.0f});
    mouse.Down(1, {50.0f, 50.0f});
    mouse.Move(1, {60.0f, 60.0f});
    EXPECT_FLOAT_EQ(mouse.Position().x, 10.0f) << "a second finger does not move the mouse";
    mouse.Up(0, {12.0f, 10.0f});
    mouse.EndFrame();
    mouse.Move(1, {70.0f, 70.0f});
    EXPECT_FALSE(mouse.IsDown()) << "nor does it take the mouse over";
    EXPECT_FLOAT_EQ(mouse.Position().x, 12.0f);
    mouse.Down(2, {80.0f, 80.0f});
    EXPECT_FALSE(mouse.IsDown()) << "while a finger is on the screen, a new one is not the mouse";
    mouse.Up(1, {70.0f, 70.0f});
    mouse.Up(2, {80.0f, 80.0f});
    mouse.Down(3, {90.0f, 90.0f});
    EXPECT_TRUE(mouse.IsDown()) << "the first finger on an untouched screen";
    EXPECT_FLOAT_EQ(mouse.Position().x, 90.0f);
}

TEST(TouchMouseTest, ACancelledPressIsNoClick)
{
    TouchMouse mouse;
    mouse.Down(0, {10.0f, 10.0f});
    mouse.Cancel(0);
    EXPECT_FALSE(mouse.IsDown());
    mouse.Down(1, {20.0f, 20.0f});
    EXPECT_TRUE(mouse.IsDown()) << "the screen is untouched again";
}

TEST(TouchMouseTest, ALiftThatNeverCameDoesNotKeepTheMouse)
{
    TouchMouse mouse;
    mouse.Down(0, {10.0f, 10.0f});
    mouse.EndFrame();
    mouse.ReleaseAll(); // the player saw the screen untouched
    EXPECT_FALSE(mouse.IsDown());
    mouse.Down(1, {20.0f, 20.0f});
    EXPECT_TRUE(mouse.IsDown());
    EXPECT_FLOAT_EQ(mouse.Position().x, 20.0f);
    mouse.Up(1, {20.0f, 20.0f});
    mouse.ReleaseAll();
    EXPECT_TRUE(mouse.IsDown()) << "an unread tap is still a click";
}

TEST(TouchMouseTest, HoverMovesThePointerWithoutPressing)
{
    TouchMouse mouse;
    mouse.Hover({5.0f, 6.0f});
    EXPECT_FALSE(mouse.IsDown());
    EXPECT_FLOAT_EQ(mouse.Position().x, 5.0f);
    mouse.Down(0, {10.0f, 10.0f});
    mouse.Up(0, {10.0f, 10.0f});
    mouse.Hover({99.0f, 99.0f});
    EXPECT_FLOAT_EQ(mouse.Position().x, 10.0f) << "the unread tap keeps its position";
    mouse.EndFrame();
    mouse.Hover({99.0f, 99.0f});
    EXPECT_FLOAT_EQ(mouse.Position().x, 99.0f);
}
