#include "engine/input/Mouse.hpp"

#include <format>
#include <utility>

#include "engine/Application.hpp"
#include "engine/Logger.hpp"
#include "engine/Window.hpp"
#include "engine/input/InputDevice.hpp"
#include "engine/input/InputSystem.hpp"
#include "engine/input/InputTypes.hpp"

namespace N2Engine::Input
{
    Mouse::Mouse(InputDevice *window)
        : _window(window)
    {
        if (!_window)
        {
            return; // no window (e.g. headless): position and buttons stay as injected, scroll still works
        }

        // Scroll arrives as the device delivers it, between frames
        _window->SetScrollHandler([this](const Math::Vector2 delta) { AccumulateScroll(delta.x, delta.y); });

        // Sticky buttons (and keys): a press released again before Update samples still reads as pressed once, so a
        // click shorter than a frame becomes Down in one Update and Up in the next instead of being lost. Update reads
        // the buttons first in the frame (before action maps poll their mouse bindings).
        _window->SetStickyInput(true);

        // Initialize current mouse position
        if (const auto position = _window->CursorPosition())
        {
            _currentPosition = *position;
        }
        _lastPosition = _currentPosition;
    }

    Mouse::~Mouse()
    {
        if (_window)
        {
            _window->SetScrollHandler({});
            if (_appliedMode != CursorMode::Normal)
            {
                // Shutdown gives the system's cursor back
                (void)_window->ApplyCursorMode(CursorMode::Normal);
            }
        }
    }

    const char *Mouse::CursorModeName(const CursorMode mode)
    {
        switch (mode)
        {
        case CursorMode::Normal: return "Normal";
        case CursorMode::Hidden: return "Hidden";
        case CursorMode::Locked: return "Locked";
        }
        return "Normal";
    }

    std::optional<CursorMode> Mouse::ParseCursorMode(const std::string_view name)
    {
        for (const CursorMode mode : {CursorMode::Normal, CursorMode::Hidden, CursorMode::Locked})
        {
            if (name == CursorModeName(mode))
            {
                return mode;
            }
        }
        return std::nullopt;
    }

    void Mouse::SetCursorMode(const CursorMode mode)
    {
        _requestedMode = mode;
        _refusedMode.reset(); // asked again: the device gets another try
        if (!_window)
        {
            if (mode != CursorMode::Normal && !_noDeviceLogged)
            {
                _noDeviceLogged = true;
                Logger::Info(std::format("Mouse: no window, so cursor mode {} changes nothing (the lock stays inactive)",
                                         CursorModeName(mode)));
            }
            return;
        }
        SyncCursorMode();
    }

    void Mouse::SetCursorVisible(const bool visible)
    {
        if (visible)
        {
            SetCursorMode(CursorMode::Normal);
        }
        else if (_requestedMode == CursorMode::Normal)
        {
            SetCursorMode(CursorMode::Hidden); // a Locked cursor is hidden already: left locked
        }
    }

    bool Mouse::IsCursorVisible() const
    {
        return _requestedMode == CursorMode::Normal;
    }

    bool Mouse::IsCursorLocked() const
    {
        return _window != nullptr && _appliedMode == CursorMode::Locked;
    }

    void Mouse::SetRawMotion(const bool on)
    {
        _rawMotion = on;
        if (_window && _appliedMode == CursorMode::Locked)
        {
            (void)_window->SetRawMotion(on);
        }
    }

    void Mouse::SyncCursorMode()
    {
        // A lock is released while another window has the focus, so the person can use it; it comes back on refocus
        CursorMode wanted = _requestedMode;
        if (wanted == CursorMode::Locked && !_window->IsFocused())
        {
            wanted = CursorMode::Normal;
        }
        if (wanted == _appliedMode || wanted == _refusedMode)
        {
            return;
        }
        if (wanted == CursorMode::Locked)
        {
            (void)_window->SetRawMotion(_rawMotion);
        }
        if (_window->ApplyCursorMode(wanted))
        {
            _appliedMode = wanted;
            _resync = true; // the position jumps (to the virtual position, or back to the real one): no delta for it
            return;
        }
        _refusedMode = wanted;
        Logger::Warn(std::format("Mouse: this window cannot set cursor mode {}; it stays {}", CursorModeName(wanted),
                                 CursorModeName(_appliedMode)));
    }

    Math::Vector2 Mouse::LockedPosition() const
    {
        if (const auto size = _window->CursorAreaSize())
        {
            return Math::Vector2(size->x * 0.5f, size->y * 0.5f);
        }
        return _currentPosition; // minimised: stays where it was
    }

    Mouse* Mouse::Get()
    {
        // No input system when the window failed to open
        const auto *input = Application::GetInstance().GetWindow().GetInputSystem();
        return input ? input->GetMouse() : nullptr;
    }

    void Mouse::AccumulateScroll(float xOffset, float yOffset)
    {
        // Multiple scroll events can happen between frames - accumulate them until Update
        _pendingScroll.x += xOffset;
        _pendingScroll.y += yOffset;
    }

    void Mouse::InjectPointer(const Math::Vector2 &position, const uint32_t buttons)
    {
        _injected = InjectedPointer{position, buttons};
    }

    void Mouse::InjectPointerMotion(const Math::Vector2 &delta, const uint32_t buttons)
    {
        _injectedMotion = InjectedPointer{delta, buttons};
    }

    void Mouse::Update()
    {
        // This frame's scroll is what arrived since the last Update
        _scrollDelta = _pendingScroll;
        _pendingScroll = Math::Vector2(0.0f, 0.0f);

        // Buttons are sampled here, once per frame, so every reader in the frame sees the same edges
        _previousButtons = _buttons;

        // The focus may have changed since the last frame: release or restore a lock first
        if (_window)
        {
            SyncCursorMode();
        }
        const bool resync = std::exchange(_resync, false);
        const bool locked = IsCursorLocked();

        Math::Vector2 position = _currentPosition;
        std::optional<Math::Vector2> delta; // set when the delta is not the difference of positions
        if (_injectedMotion)
        {
            delta = _injectedMotion->position;
            _buttons = _injectedMotion->buttons;
            position = locked ? LockedPosition() : _currentPosition + *delta;
            _injectedMotion.reset();
        }
        else if (_injected)
        {
            position = _injected->position;
            _buttons = _injected->buttons;
            _injected.reset();
        }
        else if (_window)
        {
            if (const auto cursor = _window->PreciseCursorPosition())
            {
                if (locked)
                {
                    // The virtual position keeps growing: its difference is taken in double, then converted. The
                    // position the game sees stays at the centre, inside the window, so picking and UI act as a
                    // crosshair instead of treating the far-off virtual position as outside the window.
                    delta = Math::Vector2(0.0f, 0.0f);
                    if (_lastPreciseX && !resync)
                    {
                        delta = Math::Vector2(static_cast<float>(cursor->x - *_lastPreciseX),
                                              static_cast<float>(cursor->y - _lastPreciseY));
                    }
                    position = LockedPosition();
                }
                else
                {
                    position = Math::Vector2(static_cast<float>(cursor->x), static_cast<float>(cursor->y));
                    if (_requestedMode == CursorMode::Locked)
                    {
                        // The lock is released (another window has the focus, or the device refused it): the free
                        // cursor's movement over other windows must not turn a first-person camera
                        delta = Math::Vector2(0.0f, 0.0f);
                    }
                }
                _lastPreciseX = cursor->x;
                _lastPreciseY = cursor->y;
            }

            uint32_t buttons = 0;
            for (int button = 0; button < ButtonCount; ++button)
            {
                if (_window->IsMouseButtonDown(static_cast<MouseButton>(button)))
                {
                    buttons |= ButtonBit(button);
                }
            }
            _buttons = buttons;
        }
        // else: no window and nothing injected; position and buttons are held

        _currentPosition = position;
        if (delta)
        {
            _positionDelta = *delta;
        }
        else
        {
            // After a mode change the position jumped: that is not movement
            _positionDelta = resync ? Math::Vector2(0.0f, 0.0f) : _currentPosition - _lastPosition;
        }
        _lastPosition = _currentPosition;
    }

    bool Mouse::GetButton(const int button) const
    {
        return (_buttons & ButtonBit(button)) != 0;
    }

    bool Mouse::GetButtonDown(const int button) const
    {
        const uint32_t bit = ButtonBit(button);
        return (_buttons & bit) != 0 && (_previousButtons & bit) == 0;
    }

    bool Mouse::GetButtonUp(const int button) const
    {
        const uint32_t bit = ButtonBit(button);
        return (_buttons & bit) == 0 && (_previousButtons & bit) != 0;
    }

    bool Mouse::GetButton(const MouseButton button) const { return GetButton(static_cast<int>(button)); }
    bool Mouse::GetButtonDown(const MouseButton button) const { return GetButtonDown(static_cast<int>(button)); }
    bool Mouse::GetButtonUp(const MouseButton button) const { return GetButtonUp(static_cast<int>(button)); }
}
