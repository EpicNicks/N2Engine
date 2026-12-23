#pragma once

#include <cstddef>
#include <memory>

#include <n2plugin.h>

namespace N2Engine
{
    class GameObject;
}

namespace N2Engine::Input
{
    class InputSystem;
}

namespace N2Engine::Plugins
{
    /**
     * The world table a plugin component's callbacks get (issue #480 stage P7a; docs/scripting-lua.html#native-world):
     * handles to objects, and the functions of n2_world over them.
     *
     * A handle is made the first time an object is asked about and is the same for the object's whole life. It names
     * the object until the object's teardown is over (GameObject::IsTornDown), as a script's GameObject reference does;
     * a number is never reused in the process. Main thread only, as the callbacks are.
     */

    /// The process's one table. Its functions answer N2_NOT_NOW outside a WorldCallScope.
    [[nodiscard]] const n2_world &World();

    /// The handle of `object`, or 0 when it is torn down or not owned by a shared pointer (no handle can name it)
    [[nodiscard]] n2_object HandleOf(const GameObject &object);

    /// The live object a handle names: null for 0, a number never given, or an object that is freed or torn down
    [[nodiscard]] std::shared_ptr<GameObject> ObjectOf(n2_object handle);

    /// How many handles are kept, those of objects that are gone and not yet swept included (for the tests)
    [[nodiscard]] std::size_t HandleCountForTesting();

    /// The input get_action reads in place of the window's (a test has no window); null for the window's again
    void SetInputForTesting(Input::InputSystem *input);

    /**
     * While one exists on a thread, the world table works on that thread: a component callback runs inside one. When
     * the outermost one ends, what its callbacks left for later is applied, in order (FlushWorldChanges, which the
     * component calls once its own values are written back).
     */
    class WorldCallScope
    {
    public:
        WorldCallScope();
        ~WorldCallScope();
        WorldCallScope(const WorldCallScope &) = delete;
        WorldCallScope &operator=(const WorldCallScope &) = delete;
    };

    /// Applies the changes callbacks asked for that wait for the callback's end (set_active, set_component_active,
    /// set_parent), when no callback runs on this thread; else does nothing (the outermost one applies them). A change may run callbacks (on_enable and
    /// on_disable), which apply their own changes in turn.
    void FlushWorldChanges();
}
