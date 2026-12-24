// The desktop-glfw platform backend (build targets stage 6; docs/platform.html): Windows, Linux and macOS through GLFW.
// The only engine code besides the GLFW input device (input/GlfwInputDevice.cpp) that calls GLFW. Moved from Window.cpp
// as it was: the window's size, hints, window modes and monitors behave exactly as before, but the window stays hidden until Show.
#include "platform/DesktopGlfwHost.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <functional>
#include <optional>
#include <utility>
#include <vector>

#if N2ENGINE_RENDERER_VULKAN
// glfwCreateWindowSurface is declared only with Vulkan's types
#include <vulkan/vulkan.h>
#endif
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include "engine/input/InputDevice.hpp"
#include "input/GlfwInputDevice.hpp"
#if defined(__APPLE__)
#include "platform/MacDockIcon.hpp"
#endif

namespace N2Engine::Platform
{
    namespace
    {
        // Process-wide, as GLFW's own state is: set by a successful glfwInit, cleared by glfwTerminate
        std::atomic<bool> g_glfwInitialized{false};
        // Counts monitor connections and disconnections (glfwSetMonitorCallback is process-wide): a host whose cached DPI
        // was measured at another count measures again
        std::atomic<unsigned> g_monitorChanges{0};

        /// A display whose reported size gives fewer or more pixels per inch than this is taken to report no size (a
        /// projector, a TV or a virtual display reporting 0 or a nonsense size): the DPI is unknown there
        constexpr float MinPlausibleDpi = 40.0f;
        constexpr float MaxPlausibleDpi = 1200.0f;

        class DesktopGlfwHost final : public IPlatformHost
        {
        public:
            explicit DesktopGlfwHost(HostPaths paths) : _paths(std::move(paths)) {}
            ~DesktopGlfwHost() override { DestroySurface(); }

            std::string_view Name() const override { return "desktop-glfw"; }

            bool CreateSurface(const SurfaceOptions &options) override
            {
                _error.clear();
#if N2ENGINE_APPLE_MOLTENVK && N2ENGINE_RENDERER_VULKAN
                // macOS links MoltenVK itself, with no Vulkan loader for GLFW to find (build targets stage 13): GLFW takes
                // MoltenVK's entry point for its Vulkan calls (the instance extensions, the window surface)
                glfwInitVulkanLoader(vkGetInstanceProcAddr);
#endif
                if (!glfwInit())
                {
                    _error = "Failed to initialize GLFW";
                    return false;
                }
                g_glfwInitialized = true;

                if (!options.openGlContext)
                {
                    // Vulkan (and later Metal): no OpenGL context
                    glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
                }
                else
                {
                    // OpenGL 3.3 (the software renderer also presents its framebuffer through GLFW's context)
                    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
                    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
                    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
                    if (options.srgb)
                    {
                        glfwWindowHint(GLFW_SRGB_CAPABLE, GLFW_TRUE);
                    }
#ifdef __APPLE__
                    glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GLFW_TRUE);
#endif
                }
                _showPending = options.visible && options.showLater;
                _shown = options.visible && !options.showLater;
                if (!_shown)
                {
                    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
                }

                // No monitor is attached on some headless machines; fall back to a fixed size
                int width = options.width;
                int height = options.height;
                if (width <= 0 || height <= 0)
                {
                    GLFWmonitor *primaryMonitor = glfwGetPrimaryMonitor();
                    const GLFWvidmode *vidMode = primaryMonitor ? glfwGetVideoMode(primaryMonitor) : nullptr;
                    width = vidMode ? vidMode->width / 2 : SurfaceOptions::FallbackWidth;
                    height = vidMode ? vidMode->height / 2 : SurfaceOptions::FallbackHeight;
                }

                _window = glfwCreateWindow(width, height, options.title.c_str(), nullptr, nullptr);
                if (!_window)
                {
                    _error = "Failed to create GLFW window";
                    DestroySurface();
                    return false;
                }
                _windowed = {width, height, 0, 0};
                glfwGetWindowPos(_window, &_windowed.posX, &_windowed.posY);

                // The framebuffer's size is in pixels, which is what a renderer needs (the window's is in screen
                // coordinates, which differ on HiDPI displays)
                glfwSetWindowUserPointer(_window, this);
                glfwSetFramebufferSizeCallback(_window, FramebufferSizeCallback);
                // The DPI is measured again after a move, a change of the monitor's scale or of the monitors (ScreenDpi)
                glfwSetWindowPosCallback(_window, WindowPosCallback);
                glfwSetWindowContentScaleCallback(_window, ContentScaleCallback);
                glfwSetMonitorCallback(MonitorCallback);
                _dpiStale = true;
                _input = Input::MakeGlfwInputDevice(_window);
                return true;
            }

            void DestroySurface() override
            {
                _input.reset();
                if (_window)
                {
                    glfwDestroyWindow(_window);
                    _window = nullptr;
                }
                glfwTerminate(); // does nothing when GLFW isn't initialised
                g_glfwInitialized = false;
                _mode = WindowMode::Windowed;
                _shown = false;
                _showPending = false;
                _fullscreenOnShow = false;
            }

            NativeSurface Surface() const override
            {
                if (!_window)
                {
                    return {};
                }
                return {NativeSurface::Kind::GlfwWindow, _window, nullptr, SurfaceWidth(), SurfaceHeight()};
            }

            Renderer::Common::Surface RenderSurface() const override
            {
                Renderer::Common::Surface surface;
                if (!_window)
                {
                    return surface;
                }
                GLFWwindow *window = _window;
                surface.kind = Renderer::Common::Surface::Kind::DesktopWindow;
                surface.handle = window;
                // A window made with an OpenGL context (the OpenGL and software renderers) presents through it
                if (glfwGetWindowAttrib(window, GLFW_CLIENT_API) != GLFW_NO_API)
                {
                    surface.makeContextCurrent = [window] { glfwMakeContextCurrent(window); };
                    surface.getProcAddress = [](const char *name) { return reinterpret_cast<void *>(glfwGetProcAddress(name)); };
                    surface.swapBuffers = [window] { glfwSwapBuffers(window); };
                    surface.setSwapInterval = [window](const int interval) {
                        glfwMakeContextCurrent(window);
                        glfwSwapInterval(interval);
                    };
                }
#if N2ENGINE_RENDERER_VULKAN
                surface.vulkanInstanceExtensions = [] {
                    std::vector<const char *> names;
                    if (glfwVulkanSupported() != GLFW_TRUE)
                    {
                        return names; // no Vulkan loader: the renderer refuses the window
                    }
                    uint32_t count = 0;
                    const char **required = glfwGetRequiredInstanceExtensions(&count);
                    if (required != nullptr)
                    {
                        names.assign(required, required + count);
                    }
                    return names;
                };
                surface.createVulkanSurface = [window](void *instance, void *surfaceOut) {
                    return static_cast<int>(glfwCreateWindowSurface(static_cast<VkInstance>(instance), window, nullptr,
                                                                    static_cast<VkSurfaceKHR *>(surfaceOut)));
                };
#endif
                surface.framebufferSize = [window] {
                    int width = 0, height = 0;
                    glfwGetFramebufferSize(window, &width, &height);
                    return std::pair<int, int>{width, height};
                };
                return surface;
            }

            std::string LastError() const override { return _error; }

            int SurfaceWidth() const override { return FramebufferSize().first; }
            int SurfaceHeight() const override { return FramebufferSize().second; }

            /// The window's size in screen coordinates (Window::GetWindowDimensions)
            std::pair<int, int> WindowSize() const override
            {
                if (!_window)
                {
                    return {0, 0};
                }
                int width = 0, height = 0;
                glfwGetWindowSize(_window, &width, &height);
                return {width, height};
            }

            /**
             * The pixels per inch of the framebuffer on the monitor the window overlaps most (issue #478): the monitor's
             * video mode width over its physical width (glfwGetMonitorPhysicalSize, the display's EDID on Windows 8.1 and
             * later, X11 and macOS), times the framebuffer's pixels per window unit (2 on a Retina Mac, whose modes and
             * window sizes are in points; 1 on Windows and X11). Wayland's modes are in pixels already. 0 when there is no
             * window, the monitor reports no size or a size giving an implausible DPI. Measured again only after the window
             * moved, was resized or changed scale, or a monitor was connected or disconnected.
             */
            float ScreenDpi() const override
            {
                if (!_window)
                {
                    return 0.0f;
                }
                const unsigned monitorChanges = g_monitorChanges.load();
                if (_dpiStale || monitorChanges != _dpiMonitorChanges)
                {
                    _dpi = MeasureScreenDpi();
                    _dpiStale = false;
                    _dpiMonitorChanges = monitorChanges;
                }
                return _dpi;
            }

            void SetResizeHandler(std::function<void(int, int)> handler) override { _resize = std::move(handler); }

            void SetTitle(const std::string &title) override
            {
                if (_window)
                {
                    glfwSetWindowTitle(_window, title.c_str());
                }
            }

            void SetIcon(const std::span<const IconImage> images) override
            {
                if (!_window || images.empty())
                {
                    return;
                }
#if defined(__APPLE__)
                // The largest: the Dock scales it
                const IconImage &largest = images.back();
                SetDockIcon(largest.rgba.data(), largest.width, largest.height);
#else
                std::vector<GLFWimage> icons;
                icons.reserve(images.size());
                for (const IconImage &image : images)
                {
                    // GLFW copies the pixels and does not write to them
                    icons.push_back({image.width, image.height, const_cast<unsigned char *>(image.rgba.data())});
                }
                glfwSetWindowIcon(_window, static_cast<int>(icons.size()), icons.data());
#endif
            }

            void SetWindowMode(const WindowMode mode) override
            {
                if (!_window || _mode == mode)
                {
                    return;
                }
                if (_showPending && mode == WindowMode::Fullscreen)
                {
                    // Taking a monitor shows the window: Show does it, once there is a picture
                    _fullscreenOnShow = true;
                    return;
                }
                _fullscreenOnShow = false;
                if (_mode == WindowMode::Windowed)
                {
                    glfwGetWindowPos(_window, &_windowed.posX, &_windowed.posY);
                    glfwGetWindowSize(_window, &_windowed.width, &_windowed.height);
                }
                switch (mode)
                {
                case WindowMode::Windowed:
                    glfwSetWindowMonitor(_window, nullptr, _windowed.posX, _windowed.posY, _windowed.width, _windowed.height, 0);
                    break;
                case WindowMode::Fullscreen:
                {
                    GLFWmonitor *monitor = CurrentMonitor();
                    const GLFWvidmode *vid = glfwGetVideoMode(monitor);
                    glfwSetWindowMonitor(_window, monitor, 0, 0, vid->width, vid->height, vid->refreshRate);
                    break;
                }
                case WindowMode::BorderlessWindowed:
                {
                    GLFWmonitor *monitor = CurrentMonitor();
                    const GLFWvidmode *vid = glfwGetVideoMode(monitor);
                    int monitorX = 0, monitorY = 0;
                    glfwGetMonitorPos(monitor, &monitorX, &monitorY);
                    glfwSetWindowAttrib(_window, GLFW_DECORATED, GLFW_FALSE);
                    // prevent minimizing when losing focus
                    glfwSetWindowAttrib(_window, GLFW_AUTO_ICONIFY, GLFW_FALSE);
                    glfwSetWindowMonitor(_window, nullptr, monitorX, monitorY, vid->width, vid->height, 0);
                    break;
                }
                }
                // Leaving borderless (to windowed, or to fullscreen and later windowed): decorations return
                if (_mode == WindowMode::BorderlessWindowed)
                {
                    glfwSetWindowAttrib(_window, GLFW_DECORATED, GLFW_TRUE);
                    glfwSetWindowAttrib(_window, GLFW_FLOATING, GLFW_FALSE);
                }
                _mode = mode;
            }

            WindowMode GetWindowMode() const override { return _fullscreenOnShow ? WindowMode::Fullscreen : _mode; }

            void Show(const std::function<void()> &paint) override
            {
                if (!_window || !_showPending)
                {
                    return;
                }
                paint();
                _showPending = false;
                _shown = true;
                _shownAt = glfwGetTime();
                if (std::exchange(_fullscreenOnShow, false))
                {
                    SetWindowMode(WindowMode::Fullscreen);
                    glfwFocusWindow(_window); // the change of monitor shows the window without it
                }
                else
                {
                    glfwShowWindow(_window); // and focuses it
                }
                paint();
            }

            /// A window that is not on screen (a test's, or before Show) has nothing to lose the focus to. X11 and Wayland give
            /// it to a new window a moment after Show: until then the game doesn't hear that it is without.
            bool IsFocused() const override
            {
                constexpr double kFocusDelay = 0.5; // seconds
                if (!_window || !_shown || glfwGetTime() < _shownAt + kFocusDelay)
                {
                    return true;
                }
                // Windows can leave a minimised window the active one
                return glfwGetWindowAttrib(_window, GLFW_FOCUSED) == GLFW_TRUE &&
                       glfwGetWindowAttrib(_window, GLFW_ICONIFIED) == GLFW_FALSE;
            }

            std::optional<std::string> ClipboardText() const override
            {
                const char *const text = _window ? glfwGetClipboardString(_window) : nullptr;
                return text ? std::optional<std::string>(text) : std::nullopt;
            }

            bool SetClipboardText(const std::string &text) override
            {
                if (!_window)
                {
                    return false;
                }
                glfwGetError(nullptr); // forgets an earlier one
                glfwSetClipboardString(_window, text.c_str());
                return glfwGetError(nullptr) == GLFW_NO_ERROR; // another program can hold the clipboard open
            }

            void PollEvents() override
            {
                // GLFW is terminated when the window fails to open, and never initialised without one
                if (_window)
                {
                    glfwPollEvents();
                }
            }

            bool ShouldClose() const override { return _window && glfwWindowShouldClose(_window); }

            void SetLifecycleHandler(std::function<void(LifecycleEvent)> handler) override { _lifecycle = std::move(handler); }
            bool OwnsLoop() const override { return false; }
            Input::InputDevice *Input() override { return _input.get(); }
            HostPaths Paths() const override { return _paths; }

        private:
            std::pair<int, int> FramebufferSize() const
            {
                if (!_window)
                {
                    return {0, 0};
                }
                int width = 0, height = 0;
                glfwGetFramebufferSize(_window, &width, &height);
                return {width, height};
            }

            static void FramebufferSizeCallback(GLFWwindow *window, const int width, const int height)
            {
                auto *host = static_cast<DesktopGlfwHost *>(glfwGetWindowUserPointer(window));
                if (host)
                {
                    host->_dpiStale = true;
                }
                if (host && host->_resize)
                {
                    host->_resize(width, height);
                }
            }

            static void WindowPosCallback(GLFWwindow *window, int, int)
            {
                if (auto *host = static_cast<DesktopGlfwHost *>(glfwGetWindowUserPointer(window)))
                {
                    host->_dpiStale = true;
                }
            }

            static void ContentScaleCallback(GLFWwindow *window, float, float)
            {
                if (auto *host = static_cast<DesktopGlfwHost *>(glfwGetWindowUserPointer(window)))
                {
                    host->_dpiStale = true;
                }
            }

            static void MonitorCallback(GLFWmonitor *, int)
            {
                ++g_monitorChanges;
            }

            float MeasureScreenDpi() const
            {
                GLFWmonitor *monitor = CurrentMonitor();
                const GLFWvidmode *mode = monitor ? glfwGetVideoMode(monitor) : nullptr;
                int widthMm = 0;
                int heightMm = 0;
                if (monitor)
                {
                    glfwGetMonitorPhysicalSize(monitor, &widthMm, &heightMm);
                }
                if (!mode || mode->width <= 0 || widthMm <= 0)
                {
                    return 0.0f;
                }
                float dpi = static_cast<float>(mode->width) * 25.4f / static_cast<float>(widthMm);
                if (glfwGetPlatform() != GLFW_PLATFORM_WAYLAND)
                {
                    // The mode is in window units (points on macOS): the framebuffer's pixels per window unit
                    int windowWidth = 0, windowHeight = 0, framebufferWidth = 0, framebufferHeight = 0;
                    glfwGetWindowSize(_window, &windowWidth, &windowHeight);
                    glfwGetFramebufferSize(_window, &framebufferWidth, &framebufferHeight);
                    if (windowWidth > 0 && framebufferWidth > 0)
                    {
                        dpi *= static_cast<float>(framebufferWidth) / static_cast<float>(windowWidth);
                    }
                }
                return std::isfinite(dpi) && dpi >= MinPlausibleDpi && dpi <= MaxPlausibleDpi ? dpi : 0.0f;
            }

            /// The monitor the window overlaps most, else the primary one
            GLFWmonitor *CurrentMonitor() const
            {
                int windowX, windowY, windowWidth, windowHeight;
                glfwGetWindowPos(_window, &windowX, &windowY);
                glfwGetWindowSize(_window, &windowWidth, &windowHeight);
                int monitorCount = 0;
                GLFWmonitor **monitors = glfwGetMonitors(&monitorCount);
                GLFWmonitor *best = nullptr;
                int bestOverlap = 0;
                for (int i = 0; i < monitorCount; i++)
                {
                    const GLFWvidmode *vid = glfwGetVideoMode(monitors[i]);
                    int monitorX, monitorY;
                    glfwGetMonitorPos(monitors[i], &monitorX, &monitorY);
                    const int left = std::max(windowX, monitorX);
                    const int top = std::max(windowY, monitorY);
                    const int right = std::min(windowX + windowWidth, monitorX + vid->width);
                    const int bottom = std::min(windowY + windowHeight, monitorY + vid->height);
                    const int overlap = std::max(0, right - left) * std::max(0, bottom - top);
                    if (overlap > bestOverlap)
                    {
                        bestOverlap = overlap;
                        best = monitors[i];
                    }
                }
                return best ? best : glfwGetPrimaryMonitor();
            }

            struct Windowed
            {
                int width = 0, height = 0, posX = 0, posY = 0;
            };

            HostPaths _paths;
            GLFWwindow *_window = nullptr;
            std::unique_ptr<Input::InputDevice> _input;
            std::function<void(int, int)> _resize;
            std::function<void(LifecycleEvent)> _lifecycle;
            WindowMode _mode = WindowMode::Windowed;
            bool _shown = false;            // on screen, as far as the engine decides
            double _shownAt = 0.0;          // glfwGetTime at Show
            bool _showPending = false;      // SurfaceOptions::showLater, until Show
            bool _fullscreenOnShow = false; // SetWindowMode before Show
            Windowed _windowed;
            std::string _error;
            // ScreenDpi's cache: measured on the main thread when asked, after a callback marked it stale
            mutable float _dpi = 0.0f;
            mutable bool _dpiStale = true;
            mutable unsigned _dpiMonitorChanges = 0;
        };
    }

    bool GlfwInitialized()
    {
        return g_glfwInitialized;
    }

    std::unique_ptr<IPlatformHost> MakeDesktopGlfwHost(HostPaths paths)
    {
        return std::make_unique<DesktopGlfwHost>(std::move(paths));
    }
}
