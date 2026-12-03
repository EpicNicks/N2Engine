#pragma once

#include "engine/input/InputTypes.hpp"

namespace N2Engine::Input
{
    /**
     * Something that takes some inputs away from the action maps (issue #478): while one is installed, the bindings read
     * a key, gamepad button or gamepad axis it consumes as not pressed (a consumed axis reads 0), so a game's own
     * actions do not also act on what the UI navigator is using. UI::UINavigator installs itself with
     * SetConsumeInput(true).
     *
     * Only the bindings (what action maps read) are affected. Keyboard::GetKey and the other raw reads, and the mouse
     * and touch, still see everything. Main thread only. The consumer is not owned: its installer keeps it alive until
     * it installs another or none.
     */
    class InputConsumer
    {
    public:
        virtual ~InputConsumer() = default;

        [[nodiscard]] virtual bool IsKeyConsumed(Key key) const = 0;
        [[nodiscard]] virtual bool IsGamepadButtonConsumed(GamepadButton button) const = 0;
        [[nodiscard]] virtual bool IsGamepadAxisConsumed(GamepadAxis axis) const = 0;

        /// Installs `consumer` (nullptr: nothing is consumed). Returns the one that was installed.
        static const InputConsumer *Set(const InputConsumer *consumer);
        [[nodiscard]] static const InputConsumer *Get();

        /// Whether the installed consumer, if any, consumes it
        [[nodiscard]] static bool KeyConsumed(Key key);
        [[nodiscard]] static bool GamepadButtonConsumed(GamepadButton button);
        [[nodiscard]] static bool GamepadAxisConsumed(GamepadAxis axis);
    };
}
