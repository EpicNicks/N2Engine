#include "engine/input/InputConsumer.hpp"

#include <utility>

namespace N2Engine::Input
{
    namespace
    {
        const InputConsumer *g_consumer = nullptr;
    }

    const InputConsumer *InputConsumer::Set(const InputConsumer *consumer)
    {
        return std::exchange(g_consumer, consumer);
    }

    const InputConsumer *InputConsumer::Get()
    {
        return g_consumer;
    }

    bool InputConsumer::KeyConsumed(const Key key)
    {
        return g_consumer != nullptr && g_consumer->IsKeyConsumed(key);
    }

    bool InputConsumer::GamepadButtonConsumed(const GamepadButton button)
    {
        return g_consumer != nullptr && g_consumer->IsGamepadButtonConsumed(button);
    }

    bool InputConsumer::GamepadAxisConsumed(const GamepadAxis axis)
    {
        return g_consumer != nullptr && g_consumer->IsGamepadAxisConsumed(axis);
    }
}
