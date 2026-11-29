#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include "engine/Window.hpp"
#include "engine/common/Color.hpp"
#include "engine/config/ApplicationOptions.hpp"
#include "engine/input/InputBinding.hpp"
#include "engine/input/InputSystem.hpp"
#include "engine/input/InputTypes.hpp"
#include "engine/input/InputValue.hpp"

#include <GLFW/glfw3.h>

// Window's no-window path (#74): a headless application on the software renderer gets a renderer and an input
// system but no GLFW window, so it runs (and renders real pixels) with no display or GPU, as on the CI runner.

using namespace N2Engine;
using namespace N2Engine::Input;
using RenderBackend = Config::ApplicationOptions::RenderBackend;

namespace
{
    Config::ApplicationOptions Options(const RenderBackend backend, const bool headless)
    {
        Config::ApplicationOptions options;
        options.physicsBackend = Config::ApplicationOptions::PhysicsBackend::PHYSX;
        options.renderBackend = backend;
        options.isHeadless = headless;
        return options;
    }

    /// Collects every GLFW error while a test runs, and expects none: the no-window path must never call GLFW
    /// (which, never initialised, would report GLFW_NOT_INITIALIZED through this callback)
    class WindowlessWindowTest : public ::testing::Test
    {
    protected:
        void SetUp() override
        {
            Errors().clear();
#ifndef N2ENGINE_PLATFORM_WEB // the web build has no GLFW at all (build targets stage 6): nothing could call it
            _previous = glfwSetErrorCallback(&Collect);
#endif
        }

        void TearDown() override
        {
#ifndef N2ENGINE_PLATFORM_WEB
            glfwSetErrorCallback(_previous);
#endif
            for (const auto &[code, description] : Errors())
            {
                ADD_FAILURE() << "GLFW error 0x" << std::hex << code << std::dec << ": " << description
                              << (code == GLFW_NOT_INITIALIZED ? " (GLFW_NOT_INITIALIZED)" : "");
            }
        }

    private:
        static std::vector<std::pair<int, std::string>> &Errors()
        {
            static std::vector<std::pair<int, std::string>> errors;
            return errors;
        }

        static void Collect(const int code, const char *description)
        {
            Errors().emplace_back(code, description != nullptr ? description : "");
        }

        GLFWerrorfun _previous = nullptr;
    };
}

TEST_F(WindowlessWindowTest, OnlyHeadlessSoftwareAndVulkanApplicationsHaveNoWindow)
{
    EXPECT_TRUE(Window::UsesNoWindow(Options(RenderBackend::SOFTWARE, true)));

    // Vulkan renders offscreen, so headless it needs no surface either
    EXPECT_TRUE(Window::UsesNoWindow(Options(RenderBackend::VULKAN, true)));

    // A visible window presents its frames; OpenGL needs a window for its context even when it is hidden
    EXPECT_FALSE(Window::UsesNoWindow(Options(RenderBackend::SOFTWARE, false)));
    EXPECT_FALSE(Window::UsesNoWindow(Options(RenderBackend::VULKAN, false)));
    EXPECT_FALSE(Window::UsesNoWindow(Options(RenderBackend::OPENGL, true)));
    EXPECT_FALSE(Window::UsesNoWindow(Options(RenderBackend::OPENGL, false)));
}

// A fallback is tried when the first backend does not start (WebGPU never does natively), and the window says which
TEST_F(WindowlessWindowTest, AFallbackRendererStartsWhenTheFirstDoesNot)
{
    Window window;
    EXPECT_EQ(window.GetRenderBackend(), RenderBackend::NONE);
    auto options = Options(RenderBackend::WEBGPU, true);
    options.renderFallbacks = {RenderBackend::SOFTWARE};
    ASSERT_TRUE(window.InitWindow(options)) << window.GetInitError();
    EXPECT_EQ(window.GetRenderBackend(), RenderBackend::SOFTWARE);
    EXPECT_TRUE(window.IsValid());
    EXPECT_FALSE(window.SetVSync(true)) << "there is no window to wait for";
    window.Shutdown();
    EXPECT_EQ(window.GetRenderBackend(), RenderBackend::NONE);
}

TEST_F(WindowlessWindowTest, WithoutAFallbackTheFailureStands)
{
    Window window;
    EXPECT_FALSE(window.InitWindow(Options(RenderBackend::WEBGPU, true)));
    EXPECT_EQ(window.GetRenderBackend(), RenderBackend::NONE);
    window.Shutdown();
}

// Stage G4 of #155: WebGPU has no window path, so a headless WebGPU application takes the no-window path too
TEST_F(WindowlessWindowTest, AHeadlessWebGpuApplicationHasNoWindow)
{
    EXPECT_TRUE(Window::UsesNoWindow(Options(RenderBackend::WEBGPU, true)));
    EXPECT_FALSE(Window::UsesNoWindow(Options(RenderBackend::WEBGPU, false)));
}

TEST_F(WindowlessWindowTest, WebGpuWithAWindowIsRefusedWithoutTouchingGlfw)
{
    Window window;
    EXPECT_FALSE(window.InitWindow(Options(RenderBackend::WEBGPU, false)));
    EXPECT_FALSE(window.IsValid());
    EXPECT_FALSE(window.IsWindowless());
    EXPECT_FALSE(window.RendererFailed()) << "a refused configuration, not a renderer that failed";
    EXPECT_NE(window.GetInitError().find("only without a window"), std::string::npos) << window.GetInitError();
    EXPECT_EQ(window.GetRenderer(), nullptr);
    EXPECT_FALSE(Window::HasGlfw());
    window.Shutdown();
}

// Natively the WebGPU backend is the CI harness only (design decision W8): the engine refuses it. In the web build it is
// made, but it cannot start until the page hands its device in (stage G5): node, where the web tests run, has no WebGPU
// either. Either way InitWindow fails cleanly, with no window, no renderer and no GLFW call
TEST_F(WindowlessWindowTest, HeadlessWebGpuFailsCleanlyInThisBuild)
{
    Window window;
    EXPECT_FALSE(window.InitWindow(Options(RenderBackend::WEBGPU, true)));
    EXPECT_FALSE(window.IsValid());
    EXPECT_FALSE(window.IsWindowless());
    EXPECT_EQ(window.GetRenderer(), nullptr);
    EXPECT_EQ(window.GetInputSystem(), nullptr);
    EXPECT_FALSE(Window::HasGlfw());
#if defined(N2ENGINE_PLATFORM_WEB)
    EXPECT_TRUE(window.RendererFailed());
    EXPECT_NE(window.GetInitError().find("Failed to initialize the WebGPU renderer"), std::string::npos)
        << window.GetInitError();
#else
    EXPECT_FALSE(window.RendererFailed()) << "refused before any renderer was made";
    EXPECT_NE(window.GetInitError().find("only be chosen in the web build"), std::string::npos) << window.GetInitError();
#endif
    window.Shutdown();

    // The window is still usable for a backend that works here
    ASSERT_TRUE(window.InitWindow(Options(RenderBackend::SOFTWARE, true))) << window.GetInitError();
    EXPECT_TRUE(window.IsValid());
    EXPECT_TRUE(window.GetInitError().empty());
    window.Shutdown();
}

TEST_F(WindowlessWindowTest, InitCreatesARendererAndInputButNoWindow)
{
    Window window;
    ASSERT_TRUE(window.InitWindow(Options(RenderBackend::SOFTWARE, true))) << window.GetInitError();

    EXPECT_TRUE(window.IsValid());
    EXPECT_TRUE(window.IsWindowless());
    EXPECT_FALSE(window.RendererFailed());
    EXPECT_TRUE(window.GetInitError().empty());
    EXPECT_NE(window.GetRenderer(), nullptr);
    EXPECT_NE(window.GetInputSystem(), nullptr);
    EXPECT_FALSE(window.ShouldClose()) << "nothing can close a window that doesn't exist";

    // The size the renderer started at stands in for the window's
    EXPECT_EQ(window.GetWindowDimensions()[0], Window::FallbackWidth);
    EXPECT_EQ(window.GetWindowDimensions()[1], Window::FallbackHeight);
    EXPECT_EQ(window.GetRenderDimensions()[0], Window::FallbackWidth);
    EXPECT_EQ(window.GetRenderDimensions()[1], Window::FallbackHeight);

    // None of these may reach GLFW, which was never initialised (TearDown fails on any GLFW error)
    EXPECT_FALSE(Window::HasGlfw());
    window.PollEvents();
    window.SetTitle("Windowless");
    EXPECT_EQ(window.GetTitle(), "Windowless");
    window.SetWindowMode(WindowMode::Fullscreen);
    EXPECT_FALSE(window.ShouldClose());

    // Gamepads read nothing, without asking GLFW
    EXPECT_TRUE(InputSystem::GetConnectedGamepads().empty());
    AxisBinding axis(window, GamepadAxis::LeftX);
    (void)axis.getValue();
    GamepadButtonBinding button(window, GamepadButton::South);
    (void)button.getValue();
    GamepadStickBinding stick(window, GamepadAxis::LeftX, GamepadAxis::LeftY);
    (void)stick.getValue();

    window.Shutdown();
}

TEST_F(WindowlessWindowTest, NoRendererBackendCreatesNeitherAWindowNorARenderer)
{
    Window window;
    ASSERT_TRUE(window.InitWindow(Options(RenderBackend::NONE, true))) << window.GetInitError();

    // Nothing to draw with, so the window is not valid, but it started: nothing failed and nothing can close
    EXPECT_FALSE(window.IsValid());
    EXPECT_TRUE(window.IsWindowless());
    EXPECT_FALSE(window.RendererFailed());
    EXPECT_TRUE(window.GetInitError().empty());
    EXPECT_EQ(window.GetRenderer(), nullptr);
    EXPECT_NE(window.GetInputSystem(), nullptr);
    EXPECT_FALSE(window.ShouldClose());
    EXPECT_EQ(window.GetWindowDimensions()[0], 0);
    EXPECT_EQ(window.GetWindowDimensions()[1], 0);
    EXPECT_FALSE(Window::UsesNoWindow(Options(RenderBackend::NONE, true)));

    // GLFW was never initialised and none of these reach it (TearDown fails on any GLFW error)
    EXPECT_FALSE(Window::HasGlfw());
    window.PollEvents();
    window.Clear();
    EXPECT_FALSE(window.SetRenderSize(8, 4));

    window.Shutdown();
    EXPECT_FALSE(window.IsWindowless());
    EXPECT_TRUE(window.ShouldClose());
}

TEST_F(WindowlessWindowTest, RendersAndReadsBackAtTheRenderSize)
{
    Window window;
    ASSERT_TRUE(window.InitWindow(Options(RenderBackend::SOFTWARE, true))) << window.GetInitError();

    // As the editor server's SetViewportSize does it
    constexpr int width = 8;
    constexpr int height = 4;
    ASSERT_TRUE(window.SetRenderSize(width, height));
    EXPECT_EQ(window.GetRenderDimensions()[0], width);
    EXPECT_EQ(window.GetRenderDimensions()[1], height);

    // A frame as Application::Render draws one, with nothing in it: the clear colour everywhere
    window.clearColor = Common::Color::Red;
    window.Clear();
    auto *renderer = window.GetRenderer();
    ASSERT_NE(renderer, nullptr);
    renderer->BeginFrame();
    renderer->EndFrame();
    renderer->Present();

    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(width) * height * 4);
    renderer->ReadFramebuffer(pixels.data(), width, height);
    for (std::size_t i = 0; i < pixels.size(); i += 4)
    {
        EXPECT_EQ(pixels[i], 255) << "pixel " << i / 4;
        EXPECT_EQ(pixels[i + 1], 0) << "pixel " << i / 4;
        EXPECT_EQ(pixels[i + 2], 0) << "pixel " << i / 4;
    }

    window.Shutdown();
}

TEST_F(WindowlessWindowTest, ShutdownLeavesAnInvalidWindowThatCanStartAgain)
{
    Window window;
    ASSERT_TRUE(window.InitWindow(Options(RenderBackend::SOFTWARE, true))) << window.GetInitError();
    window.Shutdown();

    EXPECT_FALSE(window.IsValid());
    EXPECT_FALSE(window.IsWindowless());
    EXPECT_TRUE(window.ShouldClose());
    EXPECT_EQ(window.GetRenderer(), nullptr);
    EXPECT_EQ(window.GetInputSystem(), nullptr);
    EXPECT_EQ(window.GetWindowDimensions()[0], 0);
    EXPECT_EQ(window.GetWindowDimensions()[1], 0);
    window.Shutdown(); // twice is safe

    ASSERT_TRUE(window.InitWindow(Options(RenderBackend::SOFTWARE, true))) << window.GetInitError();
    EXPECT_TRUE(window.IsValid());
    EXPECT_TRUE(window.IsWindowless());
    window.Shutdown();
}
