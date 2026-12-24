#pragma once

#include <unordered_map>
#include <memory>
#include <string>
#include <functional>
#include <vector>

#include <nlohmann/json.hpp>

#include "engine/input/Gamepads.hpp"

namespace N2Engine::Input
{
    class InputDevice;
}

namespace N2Engine
{
    class Window;
}

namespace N2Engine::Input
{
    class Mouse;
    class Keyboard;
    class ActionMap;

    struct GamepadInfo
    {
        std::string name;
        int gamepadId;
        /// Whether it has a gamepad mapping: bindings read nothing from one without
        bool mapped = true;
        GamepadType type = GamepadType::Unknown;
        /// The device's own name, without the words `name` puts before one that isn't mapped
        std::string deviceName;
    };

    class InputSystem
    {
    private:
        Window &_window;
        std::unordered_map<std::string, std::unique_ptr<ActionMap>> _actionMaps;
        std::string _curActionMapName;
        std::unique_ptr<Mouse> _mouse;
        std::unique_ptr<Keyboard> _keyboard;
        // Maps replaced while callbacks run are freed after the update, not under their own Update
        bool _updating = false;
        std::vector<std::unique_ptr<ActionMap>> _retiredMaps;
        // Sets _updating while action callbacks run (Update, or cancelling a map on LoadActionMap)
        struct UpdatingScope;
        // The map InputSystem::Update is polling. Leaving it from one of its own callbacks defers the cancel
        // until its loop ends, or the loop would update (and restart) the actions it had not reached yet.
        ActionMap *_mapBeingUpdated = nullptr;

    public:
        explicit InputSystem(Window &window);
        ~InputSystem();

        /// Makes the named map current. Switching to another map cancels the previous map's active actions
        /// (ActionMap::CancelActiveActions), so their subscribers see the release.
        ActionMap* LoadActionMap(const std::string &name);
        ActionMap* GetActionMap(const std::string &name);
        void AddActionMap(std::unique_ptr<ActionMap> &&actionMap);
        InputSystem& MakeActionMap(const std::string &name, const std::function<void(ActionMap *)> &pActionMap);
        /// Builds a map from the JSON ActionMap::Deserialize accepts ({"actions": {...}}), adding or replacing it.
        /// @returns the new map, or nullptr if the JSON is malformed
        ActionMap* CreateActionMapFromJson(const std::string &name, const nlohmann::json &j);
        [[nodiscard]] ActionMap* GetCurActionMap() const;

        static std::vector<GamepadInfo> GetConnectedGamepads();
        [[nodiscard]] Mouse* GetMouse() const { return _mouse.get(); }
        /// Raw keys and typed text (Keyboard.hpp)
        [[nodiscard]] Keyboard* GetKeyboard() const { return _keyboard.get(); }

        void Update();

        [[nodiscard]] nlohmann::json Serialize() const;
        bool Deserialize(const nlohmann::json &j);
    };
}
