#pragma once

#include <bitset>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include <engine/input/InputDevice.hpp>
#include <engine/input/TouchMouse.hpp>
#include <engine/platform/PlatformHost.hpp>

#include "IosGamepads.hpp"

namespace N2Engine::Ios
{
    /**
     * The iOS input device (build targets stage 10; docs/apple.html): the first finger as the mouse, as on Android and the
     * web (Input::TouchMouse; a tap shorter than a frame is still a click). Touches go to the Touchscreen directly
     * (IosMain.mm); game controllers are IosGamepads. A hardware keyboard is a follow-up.
     */
    class IosInputDevice final : public Input::InputDevice
    {
    public:
        bool IsKeyDown(Input::Key) const override { return false; }
        bool IsMouseButtonDown(Input::MouseButton button) const override
        {
            return button == Input::MouseButton::Left && _pointer.IsDown();
        }
        std::optional<Math::Vector2> CursorPosition() const override { return _pointer.Position(); }
        void UpdateGamepads() override { _gamepads.Update(); }
        bool GetGamepadState(const int id, Input::GamepadState &state) const override { return _gamepads.Slots().GetState(id, state); }
        bool IsJoystickPresent(const int id) const override { return _gamepads.Slots().IsPresent(id); }
        bool IsGamepad(const int id) const override { return IsJoystickPresent(id); }
        std::string GamepadName(const int id) const override { return _gamepads.Slots().Name(id); }
        Input::GamepadIdentity GetGamepadIdentity(const int id) const override { return _gamepads.Slots().Identity(id); }
        bool SetGamepadRumble(const int id, const float low, const float high) override { return _gamepads.Rumble(id, low, high); }
        void SetStickyInput(bool) override {} // always on (TouchMouse)
        void SetScrollHandler(std::function<void(Math::Vector2)>) override {}
        void SetTextHandler(std::function<void(unsigned int)>) override {}

        /// The mouse the touches drive (positions in pixels)
        Input::TouchMouse &Pointer() { return _pointer; }
        /// A frame has read the mouse and the gamepads
        void EndFrame()
        {
            _pointer.EndFrame();
            _gamepads.EndFrame();
        }

    private:
        IosGamepads _gamepads;
        Input::TouchMouse _pointer;
    };

    /**
     * What the host needs from the app's view, supplied by IosMain.mm (Objective-C stays out of this header): its size in
     * pixels, the safe area, the scale, and showing a frame.
     */
    struct ViewBridge
    {
        std::function<std::pair<int, int>()> sizeInPixels;
        std::function<Platform::SafeAreaInsets()> insets;
        std::function<float()> scale;
        /// A frame: RGBA8, rows bottom to top (the software renderer's layout)
        std::function<void(const std::uint8_t *rgba, int width, int height)> show;
        std::function<void(bool on)> keepScreenOn;
        /// The layer the frame is shown on (a CALayer*, a CAMetalLayer* when the app draws with Vulkan), for NativeSurface
        void *layer = nullptr;
        /// With the Vulkan renderer on MoltenVK (build targets stage 13; empty otherwise): the instance extensions a surface
        /// needs, and making one on the view's CAMetalLayer (a VkResult)
        std::function<std::vector<const char *>()> vulkanInstanceExtensions;
        std::function<int(void *instance, void *surfaceOut)> createVulkanSurface;
    };

    /**
     * The iOS platform backend: a UIKit view, its lifecycle and touch. The OS owns the loop (a CADisplayLink calls
     * Application::RunFrame once a frame). The software renderer presents by handing its pixels over (Surface::presentPixels),
     * which become the view's layer contents; the Vulkan renderer (MoltenVK) draws into the view's CAMetalLayer. user:// is the app's Application Support folder; the game's pack is read in
     * place from the app bundle.
     */
    class IosHost final : public Platform::IPlatformHost
    {
    public:
        IosHost(ViewBridge view, Platform::HostPaths paths) : _view(std::move(view)), _paths(std::move(paths)) {}

        std::string_view Name() const override { return "ios"; }
        bool CreateSurface(const Platform::SurfaceOptions &) override { return true; }
        void DestroySurface() override {}
        Platform::NativeSurface Surface() const override
        {
            const auto [width, height] = _view.sizeInPixels();
            return {Platform::NativeSurface::Kind::MetalLayer, _view.layer, nullptr, width, height};
        }
        Renderer::Common::Surface RenderSurface() const override
        {
            Renderer::Common::Surface surface;
            surface.kind = Renderer::Common::Surface::Kind::MetalLayer;
            surface.handle = _view.layer;
            surface.presentPixels = _view.show;
            surface.framebufferSize = _view.sizeInPixels;
            surface.vulkanInstanceExtensions = _view.vulkanInstanceExtensions;
            surface.createVulkanSurface = _view.createVulkanSurface;
            return surface;
        }
        std::string LastError() const override { return {}; }
        int SurfaceWidth() const override { return _view.sizeInPixels().first; }
        int SurfaceHeight() const override { return _view.sizeInPixels().second; }
        float ContentScale() const override { return _view.scale(); }
        Platform::SafeAreaInsets Insets() const override { return _view.insets(); }
        void SetResizeHandler(std::function<void(int, int)> handler) override { _resize = std::move(handler); }
        void SetTitle(const std::string &) override {}
        void SetWindowMode(Platform::WindowMode) override {}
        Platform::WindowMode GetWindowMode() const override { return Platform::WindowMode::Fullscreen; }
        void SetKeepScreenOn(bool on) override
        {
            if (_view.keepScreenOn) _view.keepScreenOn(on);
        }
        void PollEvents() override {}
        bool IsFocused() const override { return _active; }
        bool ShouldClose() const override { return false; } // iOS apps do not quit themselves
        void SetLifecycleHandler(std::function<void(Platform::LifecycleEvent)> handler) override { _lifecycle = std::move(handler); }
        bool OwnsLoop() const override { return true; }
        Input::InputDevice *Input() override { return &_input; }
        Platform::HostPaths Paths() const override { return _paths; }

        // ---- from IosMain.mm
        IosInputDevice &InputDevice() { return _input; }
        void OnLifecycle(Platform::LifecycleEvent event)
        {
            if (event == Platform::LifecycleEvent::Paused || event == Platform::LifecycleEvent::Resumed)
            {
                _active = event == Platform::LifecycleEvent::Resumed;
            }
            if (_lifecycle) _lifecycle(event);
        }
        /// The view's size changed (a rotation): the engine hears the new size in pixels
        void OnResized()
        {
            const auto [width, height] = _view.sizeInPixels();
            if ((width != _lastWidth || height != _lastHeight) && _resize)
            {
                _resize(width, height);
            }
            _lastWidth = width;
            _lastHeight = height;
        }

    private:
        ViewBridge _view;
        Platform::HostPaths _paths;
        IosInputDevice _input;
        std::function<void(int, int)> _resize;
        std::function<void(Platform::LifecycleEvent)> _lifecycle;
        bool _active = true; // between Resumed and Paused
        int _lastWidth = 0;
        int _lastHeight = 0;
    };
}
