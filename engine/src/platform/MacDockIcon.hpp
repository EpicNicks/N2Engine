#pragma once

#include <cstdint>

// macOS's Dock icon, in Objective-C++ (MacDockIcon.mm). GLFW sets no window icon on macOS.
namespace N2Engine::Platform
{
    /// The running application's Dock icon: 8-bit RGBA, the top row first. Needs the NSApplication GLFW makes (glfwInit)
    void SetDockIcon(const std::uint8_t *rgba, int width, int height);
}
