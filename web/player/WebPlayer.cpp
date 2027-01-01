// The N2Engine web player (stage 2 of issue #155; docs/web-build.html): runs a project folder in a browser tab with the
// selected renderer, single-threaded. Built only under N2ENGINE_PLATFORM_WEB.
//
//  - The engine runs windowless with no GLFW or GL context. Software frames go to Module.n2Present;
//    WebGPU presents its offscreen texture through a GPU canvas pass. The page owns the canvas.
//  - The browser calls Frame() through emscripten_set_main_loop: a blocking loop would freeze the tab. Frame() is one
//    Application::RunFrame, the body of Application::Run, so the fixed-step accumulator behaves as on every platform.
//  - Keyboard and mouse come from HTML5 events: keys and buttons go to an Input::InjectedKeys installed as the engine's
//    KeySource (the seam the editor's play child uses), the pointer to Mouse::InjectPointer, the wheel to
//    Mouse::AccumulateScroll. WebInputMap.hpp holds the translation.
//  - Gamepads come from the browser's Gamepad API, sampled at the start of every frame (it has no events for button or
//    axis changes) into an Input::InjectedGamepads installed as the engine's GamepadSource. Slot i is
//    navigator.getGamepads()[i], the index Rumble writes to. A pad the browser has no standard mapping for is a joystick
//    without a gamepad mapping (InputSystem lists it; no binding reads it). Browsers show no pad to a page until a
//    button on it is pressed while the page is visible.
//
// Arguments (Module.arguments, or callMain's): [--project DIR] (default /project, the preloaded folder),
// [--frames N] (run N frames, then stop: the node smoke test, which also skips the DOM and takes its size from --size),
// [--size WxH] (the render size when there is no canvas to measure), [--renderer software|webgpu] (default software;
// parsed by WebRendererOption.hpp), [--profile OPTIONS] (records a profile, in a build with the recorder: also ?profile=OPTIONS
// in the page's address; docs/profiler.html#web-mobile). The shell probes WebGPU before Start and passes
// the selected renderer and device; direct callers default to software.
#include <emscripten.h>
#include <emscripten/console.h>
#include <emscripten/html5.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>
#include <renderer/common/FrameRows.hpp>
#include <renderer/common/RendererConfig.hpp>

#include "WebInputMap.hpp"
#include "WebRendererOption.hpp"
#include "engine/Application.hpp"
#include "engine/Logger.hpp"
#include "engine/ProjectSettings.hpp"
#include "engine/Window.hpp"
#include "engine/audio/AudioSystem.hpp"
#include "engine/diagnostics/ProfileOptions.hpp"
#include "engine/input/GamepadSource.hpp"
#include "engine/input/InputSystem.hpp"
#include "engine/input/KeySource.hpp"
#include "engine/input/Keyboard.hpp"
#include "engine/input/Mouse.hpp"
#include "engine/input/Touchscreen.hpp"
#include "engine/io/LatePacks.hpp"
#include "engine/io/ProjectFile.hpp"
#include "engine/io/ResourceLoader.hpp"
#include "engine/io/ResourcePath.hpp"
#include "engine/io/ResourceUUID.hpp"
#include "engine/io/Vfs.hpp"
#include "engine/platform/PlatformHost.hpp"
#include "engine/plugins/LinkedPlugins.hpp"
#include "engine/sceneManagement/Scene.hpp"
#include "engine/sceneManagement/SceneManager.hpp"
#include "engine/sceneManagement/SceneFile.hpp"
#ifdef N2ENGINE_SCRIPTING_ENABLED
#include "engine/scripting/LuaRuntime.hpp"
#endif

using namespace N2Engine;

// The page's side of the player. Each reads a hook off the Module object (see web/shell.html) and does nothing when the
// page has not set it, so the same binary runs under node.
EM_JS(void, n2_present, (const std::uint8_t *pixels, int width, int height), {
    const hook = Module['n2Present'];
    if (hook) hook(HEAPU8.subarray(pixels, pixels + width * height * 4), width, height);
});

EM_JS(void, n2_notify_stopped, (int frames), {
    const hook = Module['n2Stopped'];
    if (hook) hook(frames);
});

EM_JS(void, n2_notify_failed, (const char *message), {
    const hook = Module['n2Failed'];
    if (hook) hook(UTF8ToString(message));
});

// The canvas's box in viewport CSS pixels: left, top, width, height. 0 when there is no canvas element.
EM_JS(int, n2_canvas_rect, (double *out), {
    const canvas = typeof document !== 'undefined' ? document.getElementById('canvas') : null;
    if (!canvas) return 0;
    const box = canvas.getBoundingClientRect();
    HEAPF64[out >> 3] = box.left;
    HEAPF64[(out >> 3) + 1] = box.top;
    HEAPF64[(out >> 3) + 2] = box.width;
    HEAPF64[(out >> 3) + 3] = box.height;
    return 1;
});

// Whether the page has the focus (bit 0) and is on screen (bit 1): one in a frame of another page starts without the focus
EM_JS(int, n2_page_state, (), {
    return (document.hasFocus() ? 1 : 0) | (document.hidden ? 0 : 2);
});

// The clipboard (Clipboard in Lua). A page may write it shortly after a click or a key. Reading it asks the player for permission in
// some browsers and not at all in others, so the game gets what the player pastes into the page instead.
EM_JS(void, n2_listen_for_pastes, (), {
    document.addEventListener('paste', (event) => {
        const text = event.clipboardData ? event.clipboardData.getData('text/plain') : "";
        if (text) Module['n2Pasted'] = new TextEncoder().encode(text);
    });
});

// Copies the pasted text to `out` when it fits `capacity`; its length, or -1 when nothing was pasted
EM_JS(int, n2_pasted_text, (char *out, int capacity), {
    const text = Module['n2Pasted'];
    if (!text) return -1;
    if (text.length <= capacity) HEAPU8.set(text, out);
    return text.length;
});

EM_JS(int, n2_write_clipboard, (const char *text), {
    if (!navigator.clipboard || !navigator.clipboard.writeText) return 0;
    navigator.clipboard.writeText(UTF8ToString(text)).catch((error) => console.warn('The clipboard was not written: ' + error));
    return 1;
});

// The browser's languages, one a line, into `out` when they fit `capacity`; their length
EM_JS(int, n2_languages, (char *out, int capacity), {
    if (typeof navigator === 'undefined') return 0;
    const list = navigator.languages && navigator.languages.length ? navigator.languages : [navigator.language || ""];
    const bytes = new TextEncoder().encode(list.join(String.fromCharCode(10)));
    if (bytes.length <= capacity) HEAPU8.set(bytes, out);
    return bytes.length;
});

// 0: paused for recovery, 1: ready, 2: replacement device needs resource rebuild.
EM_JS(int, n2_gpu_status, (), {
    var session = Module['n2GpuSession'];
    return session ? session.status() : 1;
});

#if N2ENGINE_PROFILER_ENABLED
// The options in the page's address (?profile=--frames+300), into `out`; their length, or -1 without any
EM_JS(int, n2_profile_options, (char *out, int capacity), {
    if (typeof location === 'undefined') return -1;
    const text = new URLSearchParams(location.search).get('profile');
    if (text === null) return -1;
    const bytes = new TextEncoder().encode(text);
    if (bytes.length > capacity) return -1;
    HEAPU8.set(bytes, out);
    return bytes.length;
});

// The finished capture: to Module.n2Profile, which a page of one's own can set, else as a download
EM_JS(void, n2_hand_over_profile, (const unsigned char *data, int size), {
    const bytes = HEAPU8.slice(data, data + size);
    if (Module['n2Profile']) return Module['n2Profile'](bytes);
    if (typeof document === 'undefined') return;
    const link = document.createElement('a');
    link.href = URL.createObjectURL(new Blob([bytes], { type: 'application/octet-stream' }));
    link.download = 'profile.n2prof';
    link.click();
    setTimeout(() => URL.revokeObjectURL(link.href), 60000);
});
#endif

#ifdef N2_WEB_LATE_PACKS
namespace
{
    /// The project folder the late packs' folders are relative to (set when the player starts)
    std::filesystem::path g_lateProjectDir;
}

/// The loader calls it when a late pack has been written to `file` in the virtual filesystem: mounts it at `folder` (the
/// project-relative folder late-packs.json names) and rescans the assets. 1 when mounted, 0 otherwise (the reason logged).
extern "C" EMSCRIPTEN_KEEPALIVE int n2_mount_late_pack(const char *file, const char *folder)
{
    if (file == nullptr || folder == nullptr || g_lateProjectDir.empty())
    {
        return 0;
    }
    auto mount = N2Engine::IO::Pack::OpenZip(std::filesystem::path(file));
    if (!mount)
    {
        N2Engine::Logger::Error("A late pack can't be read: " + mount.error());
        return 0;
    }
    const std::filesystem::path at = g_lateProjectDir / N2Engine::IO::PathFromUtf8(std::string(folder));
    if (!N2Engine::IO::LatePacks::Arrive(at, std::move(*mount)))
    {
        N2Engine::Logger::Error(std::string("A late pack arrived for a folder that is not waiting for one: ") + folder);
        return 0;
    }
    return 1;
}

/// The loader gave up on the pack of `folder` (the project-relative folder late-packs.json names): Assets.FailedCount counts it
extern "C" EMSCRIPTEN_KEEPALIVE void n2_late_pack_failed(const char *folder)
{
    if (folder != nullptr && !g_lateProjectDir.empty())
    {
        N2Engine::IO::LatePacks::Fail(g_lateProjectDir / N2Engine::IO::PathFromUtf8(std::string(folder)));
    }
}
#endif

namespace
{
    /// The most pixels wide a frame renders. The canvas is shown at its CSS size whatever this is (the browser scales it).
    /// Below the cap the frame renders at device resolution (CSS size times devicePixelRatio), so it is not stretched.
    constexpr int MaxRenderWidth = 1280;

    struct Player
    {
        Input::InjectedKeys keys;
        Input::InjectedGamepads gamepads;
        EmscriptenGamepadEvent gamepadReading{}; // emscripten_get_gamepad_status's output (1.3 KB, so not on the stack)
        std::uint32_t buttons = 0;
        std::uint32_t pressedSinceSample = 0; // presses latched so a click shorter than a frame still reaches the game
        Math::Vector2 pointer{0.0f, 0.0f};
        bool domAvailable = true;  // false under node (--frames): no canvas to measure, no events to listen to
        int smokeFrames = 0;       // > 0: stop after this many frames
        int frames = 0;
        Web::RenderSize size{};    // the size frames render at now
        std::vector<std::uint8_t> frame; // the last frame read back, top row first, RGBA8
        bool ended = false;
        bool pageFocused = true;
        bool pageVisible = true;
        bool webgpu = false;
        long primaryTouch = -1;    // the finger that also drives the mouse pointer and left button, or -1
    };

    Player g_player;

    // -- the profiler ----------------------------------------------------------------------------------------------

#if N2ENGINE_PROFILER_ENABLED
    Diagnostics::DeviceProfile g_profile;
    std::string g_profileGame;

    /// Hands the capture to the page once it is there
    void UpdateProfile(const bool ending)
    {
        if (!g_profile.Update(Application::GetInstance(), g_profileGame, ending))
        {
            return;
        }
        std::ifstream file(g_profile.File(), std::ios::binary);
        const std::vector<char> bytes{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
        file.close();
        n2_hand_over_profile(reinterpret_cast<const unsigned char *>(bytes.data()), static_cast<int>(bytes.size()));
        std::error_code ignored;
        std::filesystem::remove(g_profile.File(), ignored); // the page's memory is its file system
    }
#else
    void UpdateProfile(bool) {}
#endif

    // -- input ---------------------------------------------------------------------------------------------------

    EM_BOOL OnKey(const int type, const EmscriptenKeyboardEvent *event, void *)
    {
        const Input::Key key = Web::KeyFromDomCode(event->code);
        if (key == Input::Key::Unknown)
        {
            return EM_FALSE;
        }
        g_player.keys.SetKey(key, type == EMSCRIPTEN_EVENT_KEYDOWN);
        if (type == EMSCRIPTEN_EVENT_KEYDOWN)
        {
            // Typed text (Keyboard::GetTypedText): the character the key makes, held keys repeating as the browser does
            const std::string_view text = Web::TypedTextFromKey(event->key, event->ctrlKey || event->metaKey);
            auto *keyboard = Input::Keyboard::Get();
            if (!text.empty() && keyboard != nullptr)
            {
                keyboard->InjectText(text);
            }
        }
        // A key with a browser meaning (scrolling, tabbing) is the game's while it runs, unless a shortcut modifier is held
        const bool shortcut = event->ctrlKey || event->altKey || event->metaKey;
        return Web::SuppressesBrowserDefault(key) && !shortcut ? EM_TRUE : EM_FALSE;
    }

    void ReleaseAllInput()
    {
        g_player.keys.ReleaseAll();
        g_player.buttons = 0;
        g_player.pressedSinceSample = 0;
        Input::Touchscreen::Get().CancelAll();
        g_player.primaryTouch = -1;
    }

    /// Application::IsFocused: the page has the focus and is on screen. The game hears of it at once, since a hidden page gets no
    /// frames.
    void ReportFocus()
    {
        Application &application = Application::GetInstance();
        if (Platform::IPlatformHost *host = application.GetWindow().GetPlatformHost(); host != nullptr && !g_player.ended)
        {
            Platform::SetReportedFocus(*host, g_player.pageFocused && g_player.pageVisible);
            application.UpdateFocus();
        }
    }

    EM_BOOL OnBlur(int, const EmscriptenFocusEvent *, void *)
    {
        // A key released while the page was not focused never reports: let go of everything rather than stick
        ReleaseAllInput();
        g_player.pageFocused = false;
        ReportFocus();
        return EM_FALSE;
    }

    EM_BOOL OnFocus(int, const EmscriptenFocusEvent *, void *)
    {
        g_player.pageFocused = true;
        ReportFocus();
        return EM_FALSE;
    }

    EM_BOOL OnVisibility(int, const EmscriptenVisibilityChangeEvent *event, void *)
    {
        g_player.pageVisible = !event->hidden;
        ReportFocus();
        return EM_FALSE;
    }

    std::optional<std::string> PastedText()
    {
        const int length = n2_pasted_text(nullptr, -1);
        if (length < 0)
        {
            return std::nullopt;
        }
        std::string text(static_cast<std::size_t>(length), '\0');
        n2_pasted_text(text.data(), length);
        return text;
    }

    std::vector<std::string> BrowserLanguages()
    {
        std::string text(static_cast<std::size_t>(n2_languages(nullptr, -1)), '\0');
        n2_languages(text.data(), static_cast<int>(text.size()));
        std::vector<std::string> languages;
        for (std::size_t begin = 0; begin < text.size();)
        {
            const std::size_t end = std::min(text.find('\n', begin), text.size());
            languages.push_back(text.substr(begin, end - begin));
            begin = end + 1;
        }
        return languages;
    }

    bool CanvasRect(double (&rect)[4])
    {
        return n2_canvas_rect(rect) != 0 && rect[2] > 0.0 && rect[3] > 0.0;
    }

    void UpdatePointer(const EmscriptenMouseEvent *event)
    {
        double rect[4];
        if (!CanvasRect(rect))
        {
            return;
        }
        g_player.pointer = Math::Vector2(
            Web::ClientToRender(static_cast<double>(event->clientX), rect[0], rect[2], g_player.size.width),
            Web::ClientToRender(static_cast<double>(event->clientY), rect[1], rect[3], g_player.size.height));
    }

    EM_BOOL OnMouse(const int type, const EmscriptenMouseEvent *event, void *)
    {
        UpdatePointer(event);
        if (type == EMSCRIPTEN_EVENT_MOUSEMOVE)
        {
            return EM_FALSE;
        }
        const auto button = Web::MouseButtonFromDom(event->button);
        if (!button)
        {
            return EM_FALSE;
        }
        const bool down = type == EMSCRIPTEN_EVENT_MOUSEDOWN;
        if (down)
        {
            // Only a press that starts on the canvas is the game's; the release is taken from anywhere, so a button
            // held while the pointer leaves the canvas is not stuck down
            double rect[4];
            if (!CanvasRect(rect) || event->clientX < rect[0] || event->clientX >= rect[0] + rect[2] ||
                event->clientY < rect[1] || event->clientY >= rect[1] + rect[3])
            {
                return EM_FALSE;
            }
        }
        g_player.keys.SetMouseButton(*button, down);
        const std::uint32_t bit = Input::Mouse::ButtonBit(static_cast<int>(*button));
        g_player.buttons = down ? (g_player.buttons | bit) : (g_player.buttons & ~bit);
        if (down)
        {
            g_player.pressedSinceSample |= bit;
        }
        return down ? EM_TRUE : EM_FALSE;
    }

    // Fingers on the canvas go to the Touchscreen. The first finger also moves the mouse pointer and holds the left
    // button (Unity's Input.simulateMouseWithTouches), so taps work on UI and picking with no touch code. The page's
    // own handling (scrolling, zooming, the mouse events browsers synthesise from touches) is cancelled.
    EM_BOOL OnTouch(const int type, const EmscriptenTouchEvent *event, void *)
    {
        double rect[4];
        if (!CanvasRect(rect))
        {
            return EM_FALSE;
        }
        auto &screen = Input::Touchscreen::Get();
        const std::uint32_t left = Input::Mouse::ButtonBit(static_cast<int>(Input::MouseButton::Left));
        for (int i = 0; i < event->numTouches; ++i)
        {
            const EmscriptenTouchPoint &p = event->touches[i];
            if (!p.isChanged)
            {
                continue;
            }
            const Math::Vector2 position(
                Web::ClientToRender(static_cast<double>(p.clientX), rect[0], rect[2], g_player.size.width),
                Web::ClientToRender(static_cast<double>(p.clientY), rect[1], rect[3], g_player.size.height));
            const int id = static_cast<int>(p.identifier);
            switch (type)
            {
            case EMSCRIPTEN_EVENT_TOUCHSTART:
                screen.Down(id, position);
                if (g_player.primaryTouch < 0)
                {
                    g_player.primaryTouch = p.identifier;
                    g_player.pointer = position;
                    g_player.keys.SetMouseButton(Input::MouseButton::Left, true);
                    g_player.buttons |= left;
                    g_player.pressedSinceSample |= left;
                }
                break;
            case EMSCRIPTEN_EVENT_TOUCHMOVE:
                screen.Down(id, position);
                if (p.identifier == g_player.primaryTouch)
                {
                    g_player.pointer = position;
                }
                break;
            default: // end, cancel
                if (type == EMSCRIPTEN_EVENT_TOUCHCANCEL)
                {
                    screen.Cancel(id);
                }
                else
                {
                    screen.Up(id, position);
                }
                if (p.identifier == g_player.primaryTouch)
                {
                    g_player.primaryTouch = -1;
                    g_player.pointer = position;
                    g_player.keys.SetMouseButton(Input::MouseButton::Left, false);
                    g_player.buttons &= ~left;
                }
                break;
            }
        }
        return EM_TRUE;
    }

    EM_BOOL OnWheel(int, const EmscriptenWheelEvent *event, void *)
    {
        if (auto *mouse = Input::Mouse::Get())
        {
            mouse->AccumulateScroll(Web::WheelToScroll(event->deltaX, static_cast<int>(event->deltaMode), false),
                                    Web::WheelToScroll(event->deltaY, static_cast<int>(event->deltaMode), true));
        }
        return EM_TRUE; // the page does not scroll under the game
    }

    void RegisterInput()
    {
        const char *const document = EMSCRIPTEN_EVENT_TARGET_DOCUMENT;
        const char *const window = EMSCRIPTEN_EVENT_TARGET_WINDOW;
        emscripten_set_keydown_callback(document, nullptr, EM_TRUE, OnKey);
        emscripten_set_keyup_callback(document, nullptr, EM_TRUE, OnKey);
        emscripten_set_blur_callback(window, nullptr, EM_TRUE, OnBlur);
        emscripten_set_focus_callback(window, nullptr, EM_TRUE, OnFocus);
        emscripten_set_visibilitychange_callback(nullptr, EM_TRUE, OnVisibility);
        // The window, not the canvas, for the pointer: a drag that leaves the canvas keeps reporting, and the release
        // outside it still arrives. clientX/Y are viewport coordinates, which UpdatePointer maps onto the canvas.
        emscripten_set_mousemove_callback(window, nullptr, EM_TRUE, OnMouse);
        emscripten_set_mousedown_callback(window, nullptr, EM_TRUE, OnMouse);
        emscripten_set_mouseup_callback(window, nullptr, EM_TRUE, OnMouse);
        emscripten_set_wheel_callback("#canvas", nullptr, EM_TRUE, OnWheel);
        // Touches start on the canvas; a finger keeps reporting to it after it slides off
        emscripten_set_touchstart_callback("#canvas", nullptr, EM_TRUE, OnTouch);
        emscripten_set_touchmove_callback("#canvas", nullptr, EM_TRUE, OnTouch);
        emscripten_set_touchend_callback("#canvas", nullptr, EM_TRUE, OnTouch);
        emscripten_set_touchcancel_callback("#canvas", nullptr, EM_TRUE, OnTouch);
    }

    /// The browser's gamepads as they are now, into g_player.gamepads. Without the Gamepad API (node, an old browser)
    /// there are none.
    void SampleGamepads()
    {
        g_player.gamepads.DisconnectAll();
        if (emscripten_sample_gamepad_data() != EMSCRIPTEN_RESULT_SUCCESS)
        {
            return;
        }
        const int count = std::min(emscripten_get_num_gamepads(), Input::MaxGamepads);
        EmscriptenGamepadEvent &pad = g_player.gamepadReading;
        for (int i = 0; i < count; ++i)
        {
            // NO_DATA: an empty slot (a pad that was unplugged keeps its neighbours' indices)
            if (emscripten_get_gamepad_status(i, &pad) != EMSCRIPTEN_RESULT_SUCCESS || !pad.connected)
            {
                continue;
            }
            const std::string name(pad.id, strnlen(pad.id, sizeof(pad.id)));
            if (!Web::IsStandardGamepadMapping(std::string_view(pad.mapping, strnlen(pad.mapping, sizeof(pad.mapping)))))
            {
                g_player.gamepads.Connect(i, name, std::nullopt);
                continue;
            }
            constexpr int Slots = static_cast<int>(sizeof(pad.analogButton) / sizeof(pad.analogButton[0]));
            const int axes = std::clamp(pad.numAxes, 0, static_cast<int>(sizeof(pad.axis) / sizeof(pad.axis[0])));
            const int buttonCount = std::clamp(pad.numButtons, 0, Slots);
            std::array<Web::DomGamepadButton, Slots> buttons{};
            for (int b = 0; b < buttonCount; ++b)
            {
                buttons[static_cast<std::size_t>(b)] = {pad.digitalButton[b], pad.analogButton[b]};
            }
            g_player.gamepads.Connect(i, name,
                                      Web::GamepadStateFromStandard(
                                          std::span<const double>(pad.axis, static_cast<std::size_t>(axes)),
                                          std::span<const Web::DomGamepadButton>(buttons.data(),
                                                                                 static_cast<std::size_t>(buttonCount))));
        }
    }

    // -- size and frames -----------------------------------------------------------------------------------------

    /// Makes the render size follow the canvas as shown. False when there is nothing to render into.
    bool FollowCanvasSize()
    {
        if (!g_player.domAvailable)
        {
            return true; // the node smoke: the size from --size stays
        }
        double rect[4];
        if (!CanvasRect(rect))
        {
            return false;
        }
        const Web::RenderSize wanted = Web::FitRenderSize(rect[2], rect[3], emscripten_get_device_pixel_ratio(),
                                                        g_player.webgpu ? 2560 : MaxRenderWidth);
        if (wanted.width == 0)
        {
            return true;
        }
        Window &window = Application::GetInstance().GetWindow();
        if (wanted != g_player.size && window.SetRenderSize(wanted.width, wanted.height))
        {
            g_player.size = wanted;
            emscripten_set_canvas_element_size("#canvas", wanted.width, wanted.height);
        }
        // The DPI a ConstantPhysicalSize canvas uses (issue #478), in CSS inches: every frame, as the CSS size can change
        // without the render size (past the cap)
        if (Platform::IPlatformHost *host = window.GetPlatformHost())
        {
            Platform::SetReportedScreenDpi(*host, Web::RenderDpi(g_player.size.width, rect[2]));
        }
        return true;
    }

    void PresentFrame()
    {
        // Application::RunFrame already called Present on the GPU renderer.
        if (g_player.webgpu) return;
        auto *renderer = Application::GetInstance().GetWindow().GetRenderer();
        if (!renderer || g_player.size.width <= 0 || g_player.size.height <= 0)
        {
            return;
        }
        const std::size_t rowBytes = static_cast<std::size_t>(g_player.size.width) * 4;
        g_player.frame.resize(rowBytes * static_cast<std::size_t>(g_player.size.height));
        renderer->ReadFramebuffer(g_player.frame.data(), g_player.size.width, g_player.size.height);
        // ReadFramebuffer gives the bottom row first (as glReadPixels does); a canvas wants the top row first
        Renderer::Common::FlipRows(g_player.frame.data(), rowBytes, static_cast<std::size_t>(g_player.size.height));
        // The software renderer stores its alpha as written; the canvas premultiplies it, so show every pixel opaque
        for (std::size_t i = 3; i < g_player.frame.size(); i += 4)
        {
            g_player.frame[i] = 255;
        }
        n2_present(g_player.frame.data(), g_player.size.width, g_player.size.height);
    }

    void Stop()
    {
        if (g_player.ended)
        {
            return;
        }
        g_player.ended = true;
        emscripten_cancel_main_loop();
        if (g_player.smokeFrames > 0)
        {
            // The audio row of the engine's health, for the node smoke test (node has no WebAudio: it must be "failed", or
            // "disabled" with module=off in a build without the audio module, docs/project-modules.html)
            for (const SubsystemStatus &status : Application::GetInstance().GetHealth().subsystems)
            {
                if (status.name == "Audio")
                {
                    const char *state = status.state == SubsystemState::Running    ? "running"
                                        : status.state == SubsystemState::Failed   ? "failed"
                                        : status.state == SubsystemState::Disabled ? "disabled"
                                                                                   : "not-started";
                    std::printf("N2_WEB_AUDIO state=%s%s\n", state,
                                Audio::AudioSystem::IsInBuild() ? "" : " module=off");
                }
            }
        }
        UpdateProfile(true);
        Application::GetInstance().EndRun();
        if (g_player.smokeFrames > 0)
        {
            std::printf("N2_WEB_SMOKE_DONE frames=%d size=%dx%d\n", g_player.frames, g_player.size.width,
                        g_player.size.height);
        }
        n2_notify_stopped(g_player.frames);
    }

    /// One browser frame (emscripten_set_main_loop): the canvas size, the pointer, one engine frame, then the picture
    void Frame()
    {
        Application &application = Application::GetInstance();
        if (!application.IsFrameDue())
        {
            return; // over the game's maximum frame rate: the last picture stays, and the input waits for the next frame
        }
        if (g_player.webgpu)
        {
            const int status = n2_gpu_status();
            if (status == 0) return;
            if (status == 2)
            {
                auto *renderer = application.GetWindow().GetRenderer();
                if (!renderer || !renderer->Initialize(nullptr, g_player.size.width, g_player.size.height) ||
                    !renderer->SetRenderTargetSize(g_player.size.width, g_player.size.height))
                {
                    n2_notify_failed("The graphics device could not be restored. Reload with ?renderer=software.");
                    emscripten_cancel_main_loop();
                    return;
                }
            }
        }
        if (!FollowCanvasSize())
        {
            return; // no canvas yet or hidden: skip the frame, the loop goes on
        }
        if (auto *mouse = Input::Mouse::Get())
        {
            mouse->InjectPointer(g_player.pointer, g_player.buttons | g_player.pressedSinceSample);
            g_player.pressedSinceSample = 0;
        }
        if (g_player.domAvailable)
        {
            SampleGamepads(); // not under node: Emscripten's sampler assumes a navigator object
        }
        if (!application.RunFrame())
        {
            Stop(); // Quit() or a closed window: the game ended itself
            return;
        }
        ++g_player.frames;
        PresentFrame();
        UpdateProfile(false);
        if (g_player.smokeFrames > 0 && g_player.frames >= g_player.smokeFrames)
        {
            Stop();
        }
    }

    // -- startup -------------------------------------------------------------------------------------------------

    bool ParseSize(const std::string_view text, Web::RenderSize &out)
    {
        const auto x = text.find('x');
        if (x == std::string_view::npos)
        {
            return false;
        }
        const int width = std::atoi(std::string(text.substr(0, x)).c_str());
        const int height = std::atoi(std::string(text.substr(x + 1)).c_str());
        if (width <= 0 || height <= 0)
        {
            return false;
        }
        out = {width, height};
        return true;
    }

    int Fail(const std::string &message)
    {
        std::fprintf(stderr, "%s\n", message.c_str());
        n2_notify_failed(message.c_str());
        return 1;
    }

    /// The engine's warnings and errors on the browser's console, as console.warn and console.error (issue #478). A Release
    /// build has no other log output: Application::Init installs the debug console only in a Debug build, which already
    /// prints every line (to Module.print), so this is left out there. Info lines are not forwarded.
    void ForwardLogToConsole()
    {
#ifndef N2ENGINE_DEBUG
        static const std::size_t subscription =
            Logger::logEvent += [](const std::string_view message, const Logger::LogLevel level)
        {
            if (level == Logger::LogLevel::Error)
            {
                emscripten_console_error(std::string(message).c_str());
            }
            else if (level == Logger::LogLevel::Warn)
            {
                emscripten_console_warn(std::string(message).c_str());
            }
        };
        (void)subscription;
#endif
    }
}

int main(int argc, char *argv[])
{
    // First, so no line logged while the player starts is lost
    ForwardLogToConsole();
    std::filesystem::path projectDir = "/project";
    Web::RenderSize startSize{1280, 720};
    auto renderBackend = Config::ApplicationOptions::RenderBackend::SOFTWARE;
    std::optional<std::string> profile;
    for (int i = 1; i < argc; ++i)
    {
        const std::string_view arg = argv[i];
        const bool hasValue = i + 1 < argc;
        if (arg == "--project" && hasValue)
        {
            projectDir = argv[++i];
        }
        else if (arg == "--frames" && hasValue)
        {
            g_player.smokeFrames = std::max(0, std::atoi(argv[++i]));
            g_player.domAvailable = g_player.smokeFrames == 0;
        }
        else if (arg == "--profile" && hasValue)
        {
            profile = argv[++i];
        }
        else if (arg == "--size" && hasValue)
        {
            if (!ParseSize(argv[++i], startSize))
            {
                return Fail("--size needs WIDTHxHEIGHT");
            }
        }
        else if (arg == "--renderer")
        {
            if (!hasValue)
            {
                return Fail("--renderer needs a value (software or webgpu)");
            }
            const auto backend = Web::ParseWebRenderer(argv[++i]);
            if (!backend)
            {
                return Fail(backend.error());
            }
            renderBackend = *backend;
#if !N2ENGINE_RENDERER_WEBGPU
            if (renderBackend == Config::ApplicationOptions::RenderBackend::WEBGPU)
            {
                return Fail("--renderer webgpu: this package was built without the WebGPU renderer (build.modules.webgpu is "
                            "false), so it draws with the software renderer only");
            }
#endif
        }
        else
        {
            return Fail(std::format(
                "Unknown option '{}'. Usage: [--project DIR] [--frames N] [--size WxH] [--renderer software|webgpu] "
                "[--profile OPTIONS]", arg));
        }
    }

    // A package made from the game's pack (n2build; web/CMakeLists.txt's N2ENGINE_WEB_PACK) preloads one file,
    // /game.n2pack, instead of the project folder: it is mounted where the folder would be (docs/packs.html). A web pack
    // is a zip (stored, as the server compresses the download), so only the zip reader is in the player, and only in a
    // package built with a pack (N2_WEB_GAME_PACK): a folder-preloaded build carries no reader at all.
#ifdef N2_WEB_GAME_PACK
    {
        std::error_code error;
        const std::filesystem::path pack = "/game.n2pack";
        if (std::filesystem::is_regular_file(pack, error) && !std::filesystem::is_directory(projectDir, error))
        {
            auto mount = IO::Pack::OpenZip(pack);
            if (!mount)
            {
                return Fail("The game's pack can't be read: " + mount.error());
            }
            IO::Vfs::Instance().Mount(projectDir, std::move(*mount));
        }
    }
#endif

    g_player.webgpu = renderBackend == Config::ApplicationOptions::RenderBackend::WEBGPU;
    Application &application = Application::GetInstance();
    // Headless is the engine's windowless software path (Window::UsesNoWindow): no GLFW, frames read back and shown by
    // the page. On the web it does not send the sound to a loopback device: Application opens the browser's output
    // (Emscripten's OpenAL on WebAudio), so the game's sounds play from the page. That context is created here, inside
    // the Start button's click (callMain), and the loader resumes it on the first gesture if the browser kept it
    // suspended (web/n2-loader.js). With no WebAudio (node, a browser without it) audio stays off with one warning.
    const EngineHealth health = application.Init({
        .projectPath = projectDir.string(),
        .physicsBackend = Config::ApplicationOptions::PhysicsBackend::PHYSX,
        // The shell supplies the WebGPU device before selecting Window's no-window GPU path.
        .renderBackend = renderBackend,
        .isHeadless = true,
    });
    // A refused project (network.preset deterministic with unmet requirements) starts nothing: show why, not the
    // renderer's (empty) error
    if (const SubsystemStatus *network = health.Find("Network");
        network != nullptr && network->state == SubsystemState::Failed)
    {
        return Fail("The engine refused to start the project: " + network->detail);
    }
    if (!application.GetWindow().IsValid())
    {
        return Fail("The engine could not start (no renderer): " + application.GetWindow().GetInitError());
    }
    // The size frames render at, from here on: the canvas's (FollowCanvasSize), or --size without one
    if (!application.GetWindow().SetRenderSize(startSize.width, startSize.height))
    {
        return Fail("The renderer could not be sized");
    }
    g_player.size = startSize;
    if (g_player.domAvailable)
    {
        emscripten_set_canvas_element_size("#canvas", startSize.width, startSize.height);
    }

#ifdef N2ENGINE_SCRIPTING_ENABLED
    SceneManager::AddScene(Scene::Create("Web Scene"), true);
    SceneManager::ProcessAnyPendingSceneChange();
#endif

    // As lua_project/src/Main.cpp: scripts load through ResourceLoader, which resolves res:// under <project>/assets
#ifndef N2ENGINE_SCRIPTING_ENABLED
    std::string startupScene; // the project's, for the start below (docs/project-modules.html#scripting)
#endif
    if (const auto project = IO::ProjectFile::Load(projectDir); project)
    {
#ifndef N2ENGINE_SCRIPTING_ENABLED
        startupScene = project->startupScene;
#endif
#if N2ENGINE_PROFILER_ENABLED
        g_profileGame = project->name;
#endif
        IO::ResourceUUID::Initialize(project->projectId);
        IO::ResourceLoader::Instance().Initialize(projectDir, project->UserDataPath());
        for (const std::string &problem : ApplyProjectSettings(project->settings))
        {
            Logger::Warn("Project settings: " + problem);
        }
        // The project's native plugins (build.plugins), before any script runs: linked into this player when the
        // package was built (docs/scripting-lua.html#native-plugins-static). A plugin that is not there is logged as an
        // error, which ForwardLogToConsole puts on the browser's console
        (void)Plugins::LoadGamePlugins(*project, {.linked = Plugins::LinkedProjectPlugins()});
    }
    else
    {
        Logger::Warn(project.error() + "; running the folder without one");
        IO::ResourceUUID::Initialize(IO::ResourceUUID::NamespaceForProjectDir(projectDir));
        IO::ResourceLoader::Instance().Initialize(projectDir);
    }

#ifdef N2_WEB_LATE_PACKS
    // The folders this package fetches after the start (build.web.lateAssets; docs/web-build.html#late-packs): the build
    // wrote their list next to the project, and the loader mounts each pack through n2_mount_late_pack when it arrives
    {
        g_lateProjectDir = projectDir;
        const auto listed = IO::Vfs::Instance().ReadText(projectDir / "late-packs.json");
        const nlohmann::json packs = listed ? nlohmann::json::parse(*listed, nullptr, false) : nlohmann::json();
        if (!packs.is_object() || !packs.contains("packs") || !packs["packs"].is_array())
        {
            Logger::Warn("late-packs.json is missing or not readable: every file of the game is expected in the first download");
        }
        else
        {
            for (const nlohmann::json &pack : packs["packs"])
            {
                if (pack.is_object() && pack.contains("folder") && pack["folder"].is_string())
                {
                    IO::LatePacks::Register(projectDir / IO::PathFromUtf8(pack["folder"].get<std::string>()));
                }
            }
        }
    }
#endif

    // Before the game loads: without warm-up frames its loading is in the capture
#if N2ENGINE_PROFILER_ENABLED
    if (std::array<char, 512> text{}; !profile)
    {
        if (const int length = n2_profile_options(text.data(), static_cast<int>(text.size())); length >= 0)
        {
            profile = std::string(text.data(), static_cast<std::size_t>(length));
        }
    }
    if (profile)
    {
        g_profile.Begin(application, *profile, "/tmp/profile.n2prof");
    }
#else
    if (profile)
    {
        Logger::Error("--profile: this package has no recorder (build.profiler in the project)");
    }
#endif

    // Before the game's first script, which is where it picks its language
    if (Platform::IPlatformHost *host = application.GetWindow().GetPlatformHost())
    {
        Platform::SetReportedLanguages(*host, BrowserLanguages);
    }

#ifdef N2ENGINE_SCRIPTING_ENABLED
    if (!Scripting::LuaRuntime::Instance().RunFile(IO::ResourcePath("res://scene.lua")))
    {
        return Fail("The project's scene.lua failed to run (see the log)");
    }
#else
    // No scripting module in this build (docs/project-modules.html): the game is its project's startupScene
    {
        if (startupScene.empty())
        {
            return Fail("The project names no startupScene, and this build has no scripting module to run assets/scene.lua");
        }
        const auto file = IO::ResourceLoader::Instance().Load<SceneFile>(IO::ResourcePath(startupScene));
        if (file == nullptr)
        {
            return Fail("The startup scene could not be read (see the log)");
        }
        std::unique_ptr<Scene> scene = Scene::FromJSON(file->GetData(), true);
        if (scene == nullptr)
        {
            return Fail("The startup scene is not a valid scene (see the log)");
        }
        scene->SetUUID(file->GetUUID());
        SceneManager::AddScene(std::move(scene), true);
        SceneManager::ProcessAnyPendingSceneChange();
    }
#endif

    // Keys and mouse buttons come from the page's events, gamepads from the Gamepad API, not from a window
    Input::KeySource::Set(&g_player.keys);
    Input::GamepadSource::Set(&g_player.gamepads);
    if (g_player.domAvailable)
    {
        RegisterInput();
        n2_listen_for_pastes();
        g_player.pageFocused = (n2_page_state() & 1) != 0;
        g_player.pageVisible = (n2_page_state() & 2) != 0;
        ReportFocus();
        if (Platform::IPlatformHost *host = application.GetWindow().GetPlatformHost())
        {
            Platform::SetHeadlessClipboard(*host, {.read = PastedText, .write = [](const std::string &text) {
                                                       return n2_write_clipboard(text.c_str()) != 0;
                                                   }});
        }
    }

    if (!application.BeginRun())
    {
        return Fail("The engine could not start running");
    }
    // fps 0: the browser's own pacing (requestAnimationFrame, or a timer where there is none). simulate_infinite_loop:
    // main does not return while the loop runs, so the objects above stay alive.
    emscripten_set_main_loop(Frame, 0, EM_TRUE);
    return 0;
}
