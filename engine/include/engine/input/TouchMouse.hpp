#pragma once

#include <algorithm>
#include <optional>
#include <vector>

#include <math/Vector2.hpp>

namespace N2Engine::Input
{
    /**
     * The mouse as a touch screen drives it (the Android and iOS players): a finger put on an untouched screen is the
     * mouse until it is lifted, holding the left button; other fingers leave the mouse alone. A press lifted again before
     * the frame read it still reads as held for that frame (what InputDevice::SetStickyInput asks), so a tap shorter than
     * a frame is a click.
     *
     * The player feeds events between frames and calls EndFrame after each frame it ran. Main thread only.
     */
    class TouchMouse
    {
    public:
        /// A finger touched the screen
        void Down(const int finger, const Math::Vector2 &position)
        {
            if (_fingers.empty())
            {
                _holder = finger;
                _pressed = true;
                _position = position;
            }
            if (std::ranges::find(_fingers, finger) == _fingers.end())
            {
                _fingers.push_back(finger);
            }
        }

        /// A finger on the screen moved
        void Move(const int finger, const Math::Vector2 &position)
        {
            if (_holder == finger)
            {
                _position = position;
            }
        }

        /// A finger was lifted
        void Up(const int finger, const Math::Vector2 &position)
        {
            if (_holder == finger)
            {
                _position = position;
                _holder.reset();
            }
            std::erase(_fingers, finger);
        }

        /// The system took a finger away: no click comes of a press no frame has read
        void Cancel(const int finger)
        {
            if (_holder == finger)
            {
                _holder.reset();
                _pressed = false;
            }
            std::erase(_fingers, finger);
        }

        /// The screen is untouched: forgets every finger, one whose lift never came included. A press no frame has read
        /// stays
        void ReleaseAll()
        {
            _fingers.clear();
            _holder.reset();
        }

        /// A mouse or stylus over the screen with nothing pressed: it moves the pointer, except away from a tap no frame
        /// has read yet
        void Hover(const Math::Vector2 &position)
        {
            if (_fingers.empty() && !_pressed)
            {
                _position = position;
            }
        }

        /// A frame has read the mouse
        void EndFrame() { _pressed = false; }

        [[nodiscard]] bool IsDown() const { return _holder.has_value() || _pressed; }
        [[nodiscard]] const Math::Vector2 &Position() const { return _position; }

    private:
        std::vector<int> _fingers; // on the screen now
        std::optional<int> _holder; // the one that is the mouse
        bool _pressed = false;      // pressed since the last EndFrame
        Math::Vector2 _position{0.0f, 0.0f};
    };
}
