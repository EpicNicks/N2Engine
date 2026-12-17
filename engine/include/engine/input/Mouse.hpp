#pragma once

#include <cstdint>
#include <optional>
#include <string_view>

#include <math/Vector2.hpp>

namespace N2Engine::Input
{
    class InputDevice;
}

namespace N2Engine::Input
{
    enum class MouseButton; // InputTypes.hpp: Left = 0, Right = 1, Middle = 2, Button4..Button8 = 3..7
    enum class CursorMode;  // InputTypes.hpp: Normal = 0, Hidden = 1, Locked = 2

    class Mouse
    {
    public:
        /// Buttons 0..7 (GLFW's eight): 0 left, 1 right, 2 middle, as in Unity's GetMouseButton
        static constexpr int ButtonCount = 8;

        /// The bit for a button in a button mask (InjectPointer); 0 for a button outside 0..7
        [[nodiscard]] static constexpr uint32_t ButtonBit(const int button)
        {
            return button >= 0 && button < ButtonCount ? 1u << button : 0u;
        }

    private:
        /// The device read (null: none; position and buttons are what InjectPointer hands in)
        InputDevice *_window;

        // Per-frame state. Scroll arrives in callbacks during glfwPollEvents, before Update, so it's
        // gathered in _pendingScroll and published to _scrollDelta by Update (which used to zero it
        // straight after the events arrived, so GetScrollDelta was always zero)
        Math::Vector2 _pendingScroll{0.0f, 0.0f};
        Math::Vector2 _scrollDelta{0.0f, 0.0f};
        Math::Vector2 _lastPosition{0.0f, 0.0f};
        Math::Vector2 _positionDelta{0.0f, 0.0f};
        Math::Vector2 _currentPosition{0.0f, 0.0f};

        // Button masks (bit n = button n held) as of this Update and the one before, for the edges
        uint32_t _buttons = 0;
        uint32_t _previousButtons = 0;

        // A pointer state handed in by InjectPointer, used by the next Update instead of the device
        struct InjectedPointer
        {
            Math::Vector2 position;
            uint32_t buttons;
        };
        std::optional<InjectedPointer> _injected;
        // Relative movement handed in by InjectPointerMotion, for the next Update
        std::optional<InjectedPointer> _injectedMotion;

        // The cursor mode (issue #556; docs/input.html#cursor-modes). The game's request is kept as asked; what the
        // device has is the request, except that a lock is released while the window is not focused.
        CursorMode _requestedMode{}; // Normal
        CursorMode _appliedMode{};   // what the device has now
        std::optional<CursorMode> _refusedMode; // a mode the device refused: not asked again until the game asks for another
        bool _rawMotion = true;
        bool _noDeviceLogged = false;
        // The next Update's delta is zero (the cursor mode changed, so the position jumped)
        bool _resync = false;
        // The last precise device position: while Locked the delta is the difference of these, before float
        std::optional<double> _lastPreciseX;
        double _lastPreciseY = 0.0;

        /// Brings the device's cursor in line with the request and the focus
        void SyncCursorMode();
        /// Where GetPosition stays while Locked: the window's centre
        [[nodiscard]] Math::Vector2 LockedPosition() const;

    public:
        explicit Mouse(InputDevice *window);
        ~Mouse();

        static Mouse* Get();

        /// Called once per frame, at its start (InputSystem::Update, right after glfwPollEvents): publishes
        /// the scroll that arrived since the last Update and samples the cursor position and the buttons.
        /// Without a window (and nothing injected) position and buttons keep their last values.
        void Update();

        // Accessors
        [[nodiscard]] Math::Vector2 GetScrollDelta() const { return _scrollDelta; }
        /// The movement since the last Update. While Locked: the relative movement, with no limit at the window's edge.
        /// Zero in the Update after a mode change, and while Locked is asked for but released (window not focused).
        [[nodiscard]] Math::Vector2 GetPositionDelta() const { return _positionDelta; }
        /// Window coordinates: origin at the top-left, y down (the space Camera::ScreenPointToRay takes). While Locked
        /// it stays at the window's centre.
        [[nodiscard]] Math::Vector2 GetPosition() const { return _currentPosition; }

        /// Whether the button is held, as of the last Update. False for a button outside 0..7.
        [[nodiscard]] bool GetButton(int button) const;
        /// Whether the button went down in the last Update (held now, not in the Update before)
        [[nodiscard]] bool GetButtonDown(int button) const;
        /// Whether the button was released in the last Update (held in the Update before, not now)
        [[nodiscard]] bool GetButtonUp(int button) const;
        [[nodiscard]] bool GetButton(MouseButton button) const;
        [[nodiscard]] bool GetButtonDown(MouseButton button) const;
        [[nodiscard]] bool GetButtonUp(MouseButton button) const;

        // Allow ScrollCallback to access private members
        void AccumulateScroll(float xOffset, float yOffset);

        /// Test seam (like AccumulateScroll): the next Update reads this position and button mask (ButtonBit)
        /// instead of the device, so tests can drive the pointer without a window. One call covers one Update;
        /// later Updates sample the device again, or, without a window, keep the injected state.
        void InjectPointer(const Math::Vector2 &position, uint32_t buttons);
        /// Test seam: the next Update reports this relative movement as GetPositionDelta (and the button mask), as a
        /// locked cursor's movement arrives. While the lock is active the position stays at the window's centre;
        /// otherwise it moves by the delta.
        void InjectPointerMotion(const Math::Vector2 &delta, uint32_t buttons);

        // ===== Cursor mode (issue #556; docs/input.html#cursor-modes) =====

        /// Asks for a cursor mode. It applies at once and stays across scene changes; the delta of the next Update is
        /// zero, so changing mode never jumps. Locked is released while the window is not focused and comes back when
        /// it is focused again. Without a window, or on a device that cannot, nothing changes (one log line).
        void SetCursorMode(CursorMode mode);
        /// The mode the game asked for (not changed by focus or by a device that refused it)
        [[nodiscard]] CursorMode GetCursorMode() const { return _requestedMode; }
        /// Whether the cursor is locked right now: Locked was asked for, the window is focused and the device applied it
        [[nodiscard]] bool IsCursorLocked() const;
        /// Shorthand for the mode: false asks for Hidden (or keeps Locked, which is hidden too), true asks for Normal
        /// (so it also releases a lock: showing the cursor is for a menu)
        void SetCursorVisible(bool visible);
        /// Whether the game asked for a visible cursor (GetCursorMode() is Normal)
        [[nodiscard]] bool IsCursorVisible() const;
        /// Raw (unscaled, unaccelerated) motion while Locked, where the system has it. On by default.
        void SetRawMotion(bool on);
        [[nodiscard]] bool GetRawMotion() const { return _rawMotion; }

        /// "Normal", "Hidden", "Locked"
        [[nodiscard]] static const char *CursorModeName(CursorMode mode);
        /// The mode with that exact name, or nullopt
        [[nodiscard]] static std::optional<CursorMode> ParseCursorMode(std::string_view name);
    };
}
