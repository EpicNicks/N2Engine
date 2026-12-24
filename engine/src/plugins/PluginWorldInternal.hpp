#pragma once

// What the files that make up the world table (PluginWorld.cpp and PluginWorld*.cpp beside it) share. Not an engine header.

#include <cstdint>
#include <exception>
#include <functional>
#include <memory>
#include <string>
#include <utility>

#include <n2plugin.h>

#include "engine/GameObject.hpp"
#include "engine/Positionable.hpp"

namespace N2Engine::Plugins::Detail
{
    /// N2_OK during a callback on this thread, else N2_NOT_NOW (logged once in the process)
    [[nodiscard]] int Now(const char *function);

    /// The live object for a world function, or the code to answer with
    [[nodiscard]] int Resolve(const char *function, n2_object handle, GameObject::Ptr &object);
    [[nodiscard]] int Resolve(const char *function, n2_object handle, GameObject::Ptr &object, Positionable *&positionable);
    /// The live component, likewise
    [[nodiscard]] int Resolve(const char *function, n2_component_handle handle, Component *&component);

    /// The handle of a live component, the same for its whole life; 0 for one of an object no handle can name
    [[nodiscard]] n2_component_handle HandleOf(Component &component);

    /// The live component a handle names, or null
    [[nodiscard]] Component *ComponentOf(n2_component_handle handle);

    [[nodiscard]] bool FitsAFloat(double value);
    /// Three doubles that fit floats, or false (also for null)
    [[nodiscard]] bool ReadVector(const double *xyz, Math::Vector3 &out);
    /// x, y, z, w normalised, or false: null, a number no float holds, or a length of zero
    [[nodiscard]] bool ReadRotation(const double *xyzw, Math::Quaternion &out);
    /// A zero-terminated name of at most N2_WORLD_MAX_NAME bytes, or false
    [[nodiscard]] bool ReadName(const char *text, std::string &out);
    int CopyText(const std::string &text, char *buffer, std::uint32_t capacity, std::uint32_t *length);

    /// Runs `change` when the outermost callback of this thread ends, after its values are written back, in the order asked
    void Defer(std::function<void()> change);

    /// Logs why a world function answered N2_REFUSED: each message once, and at most a hundred of them in a process
    void SayRefused(const char *function, const std::string &why);

    /// Runs `work`, which returns a code: nothing may be thrown into a plugin. An exception is N2_REFUSED, with its text logged.
    template <typename Work>
    int Guarded(const char *function, Work &&work)
    {
        try
        {
            return std::forward<Work>(work)();
        }
        catch (const std::exception &e)
        {
            SayRefused(function, e.what());
        }
        catch (...)
        {
            SayRefused(function, "it failed");
        }
        return N2_REFUSED;
    }

    // Each adds its functions to the table
    void AddSpawning(n2_world &world);
    void AddFields(n2_world &world);
    void AddPhysics(n2_world &world);
    void AddInput(n2_world &world);
    void AddEntities(n2_world &world);
}
