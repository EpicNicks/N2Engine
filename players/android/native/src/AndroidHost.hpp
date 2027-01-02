#pragma once

#include <array>
#include <bitset>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <engine/input/InputDevice.hpp>
#include <engine/input/TouchMouse.hpp>
#include <engine/platform/PlatformHost.hpp>

#include "AndroidGamepads.hpp"

struct android_app;

namespace N2Engine::Android
{
    /**
     * The Android input device (build targets stage 8; docs/android.html): keys from GameActivity's key events and
     * gamepads from both its key and its motion events (AndroidGamepads), all in engine codes. Touches go to the Touchscreen
     * directly (Input::Touchscreen), the first finger also moving the mouse as on the web (Input::TouchMouse). Back is
     * Escape. A key or the mouse pressed and released between two frames reads as held for one (sticky input).
     */
    class AndroidInputDevice final : public Input::InputDevice
    {
    public:
        explicit AndroidInputDevice(JavaVM *vm) : _gamepads(vm) {}

        bool IsKeyDown(Input::Key key) const override;
        bool IsMouseButtonDown(Input::MouseButton button) const override;
        std::optional<Math::Vector2> CursorPosition() const override;
        void UpdateGamepads() override { _gamepads.ScanNowAndThen(); }
        bool GetGamepadState(const int id, Input::GamepadState &state) const override { return _gamepads.Slots().GetState(id, state); }
        bool IsJoystickPresent(const int id) const override { return _gamepads.Slots().IsPresent(id); }
        bool IsGamepad(const int id) const override { return IsJoystickPresent(id); }
        std::string GamepadName(const int id) const override { return _gamepads.Slots().Name(id); }
        Input::GamepadIdentity GetGamepadIdentity(const int id) const override { return _gamepads.Slots().Identity(id); }
        bool SetGamepadRumble(const int id, const float low, const float high) override { return _gamepads.Rumble(id, low, high); }
        void SetStickyInput(bool) override {} // always on (EndFrame)
        void SetScrollHandler(std::function<void(Math::Vector2)>) override {}
        void SetTextHandler(std::function<void(unsigned int)> handler) override { _text = std::move(handler); }

        /// An Android key code went down or up (AKEYCODE_*) on a device; false when the engine has no use for it
        bool OnKey(int device, int androidKeyCode, bool down, unsigned int unicode);
        AndroidGamepads &Gamepads() { return _gamepads; }
        /// The mouse the touches drive (positions in pixels)
        Input::TouchMouse &Pointer() { return _pointer; }
        /// A frame has read the keys and the mouse
        void EndFrame();

    private:
        static constexpr std::size_t KeyCount = static_cast<std::size_t>(Input::Key::Menu) + 1;
        std::bitset<KeyCount> _keys;
        std::bitset<KeyCount> _pressed; // gone down since the last EndFrame
        AndroidGamepads _gamepads;
        Input::TouchMouse _pointer;
        std::function<void(unsigned int)> _text;
    };

    /**
     * The Android platform backend: GameActivity's window (an ANativeWindow), lifecycle and input. The OS owns the loop
     * (RunPlayer in AndroidPlayer.cpp calls Application::RunFrame once a frame). The software renderer presents by copying
     * its frame into the window's buffer (Surface::presentPixels), so no EGL context is needed. user:// is the app's files
     * folder, the game's pack is extracted there from the APK's assets on first start.
     */
    class AndroidHost final : public Platform::IPlatformHost
    {
    public:
        AndroidHost(android_app *app, Platform::HostPaths paths);

        std::string_view Name() const override { return "android"; }
        bool CreateSurface(const Platform::SurfaceOptions &options) override;
        void DestroySurface() override;
        Platform::NativeSurface Surface() const override;
        Renderer::Common::Surface RenderSurface() const override;
        std::string LastError() const override { return _error; }
        int SurfaceWidth() const override;
        int SurfaceHeight() const override;
        float ContentScale() const override;
        float ScreenDpi() const override;
        Platform::SafeAreaInsets Insets() const override;
        void SetResizeHandler(std::function<void(int, int)> handler) override { _resize = std::move(handler); }
        void SetTitle(const std::string &) override {}
        void SetWindowMode(Platform::WindowMode) override {}
        Platform::WindowMode GetWindowMode() const override { return Platform::WindowMode::Fullscreen; }
        void SetTextInputActive(bool active) override;
        void SetKeepScreenOn(bool on) override;
        void PollEvents() override {}
        bool IsFocused() const override { return _active && _windowFocused; }
        std::vector<std::string> PreferredLanguages() const override;
        bool ShouldClose() const override { return _closeRequested; }
        void SetLifecycleHandler(std::function<void(Platform::LifecycleEvent)> handler) override { _lifecycle = std::move(handler); }
        bool OwnsLoop() const override { return true; }
        Input::InputDevice *Input() override { return &_input; }
        Platform::HostPaths Paths() const override { return _paths; }

        // ---- from RunPlayer
        /// The window came (APP_CMD_INIT_WINDOW) or went (APP_CMD_TERM_WINDOW); the size may have changed
        void OnWindowChanged();
        void OnLifecycle(Platform::LifecycleEvent event);
        /// The window gained or lost the focus (a dialog, another app beside this one); the frames go on
        void OnWindowFocus(bool focused);
        void RequestClose() { _closeRequested = true; }
        AndroidInputDevice &InputDevice() { return _input; }
        [[nodiscard]] bool HasWindow() const;

    private:
        /// Copies a frame (RGBA8, rows bottom to top) into the window's buffer; dropped while there is no window
        void Present(const std::uint8_t *rgba, int width, int height) const;

        android_app *_app;
        Platform::HostPaths _paths;
        AndroidInputDevice _input;
        std::function<void(int, int)> _resize;
        std::function<void(Platform::LifecycleEvent)> _lifecycle;
        std::string _error;
        bool _closeRequested = false;
        bool _active = true; // between Resumed and Paused
        bool _windowFocused = true;
        int _lastWidth = 0;
        int _lastHeight = 0;
        mutable std::mutex _windowMutex;
    };
}
