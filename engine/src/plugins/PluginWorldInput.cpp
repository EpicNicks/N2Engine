// The world table's input (n2plugin.h; docs/scripting-lua.html#native-input): the named actions of the project's action maps

#include "PluginWorldInternal.hpp"

#include <string>

#include "engine/Application.hpp"
#include "engine/Window.hpp"
#include "engine/input/ActionMap.hpp"
#include "engine/input/InputSystem.hpp"
#include "engine/plugins/PluginWorld.hpp"

namespace N2Engine::Plugins
{
    namespace
    {
        using namespace Detail;

        static_assert(static_cast<unsigned>(Input::ActionPhase::Waiting) == N2_PHASE_WAITING);
        static_assert(static_cast<unsigned>(Input::ActionPhase::Started) == N2_PHASE_STARTED);
        static_assert(static_cast<unsigned>(Input::ActionPhase::Performed) == N2_PHASE_PERFORMED);
        static_assert(static_cast<unsigned>(Input::ActionPhase::Cancelled) == N2_PHASE_CANCELLED);

        Input::InputSystem *g_inputForTesting = nullptr;

        int GetAction(void *, const char *mapName, const char *actionName, n2_action *state)
        {
            if (const int now = Now("get_action"); now != N2_OK)
            {
                return now;
            }
            std::string map;
            std::string wanted;
            if (state == nullptr || state->struct_size < sizeof(n2_action) || !ReadName(actionName, wanted) ||
                (mapName != nullptr && !ReadName(mapName, map)))
            {
                return N2_BAD_VALUE;
            }
            return Guarded("get_action", [&]
            {
                Input::InputSystem *const input = g_inputForTesting != nullptr
                                                      ? g_inputForTesting
                                                      : Application::GetInstance().GetWindow().GetInputSystem();
                if (input == nullptr)
                {
                    return N2_NO_ACTION; // no window: a server, a test
                }
                Input::ActionMap *const actions = mapName != nullptr ? input->GetActionMap(map) : input->GetCurActionMap();
                const Input::InputAction *const action = actions != nullptr ? actions->Find(wanted) : nullptr;
                if (action == nullptr)
                {
                    return N2_NO_ACTION;
                }
                state->phase = static_cast<std::uint32_t>(action->GetPhase());
                state->flags = (action->WasStarted() ? N2_ACTION_STARTED : 0u) |
                               (action->WasPerformed() ? N2_ACTION_PERFORMED : 0u) |
                               (action->WasCancelled() ? N2_ACTION_CANCELLED : 0u) |
                               (action->IsActive() ? N2_ACTION_ACTIVE : 0u);
                state->pressed = action->GetBoolValue() ? 1 : 0;
                state->number = action->GetFloatValue();
                const Math::Vector2 both = action->GetVector2Value();
                state->x = both.x;
                state->y = both.y;
                return N2_OK;
            });
        }
    }

    void SetInputForTesting(Input::InputSystem *input)
    {
        g_inputForTesting = input;
    }

    void Detail::AddInput(n2_world &world)
    {
        world.get_action = &GetAction;
    }
}
