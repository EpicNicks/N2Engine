#pragma once

#include "engine/platform/PlatformHost.hpp"

namespace N2Engine::Platform
{
    /// While GLFW is initialised: from a desktop host's successful CreateSurface until DestroySurface (Window::HasGlfw)
    [[nodiscard]] bool GlfwInitialized();
}
