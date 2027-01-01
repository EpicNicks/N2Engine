#include "AndroidHost.hpp"

#include <algorithm>
#include <cstring>

#include <android/configuration.h>
#include <android/keycodes.h>
#include <android/native_window.h>
#include <android/window.h>
#include <game-activity/GameActivity.h>
#include <game-activity/native_app_glue/android_native_app_glue.h>

#include <engine/platform/Languages.hpp>

#if N2ENGINE_ANDROID_VULKAN
#define VK_USE_PLATFORM_ANDROID_KHR 1
#include <vulkan/vulkan.h>
#endif

namespace N2Engine::Android
{
    using Input::Key;

    namespace
    {
        /// An Android key code as an engine key (Back is Escape: a game's pause key), or Key::Unknown
        Key KeyOf(const int code)
        {
            if (code >= AKEYCODE_A && code <= AKEYCODE_Z)
            {
                return static_cast<Key>(static_cast<int>(Key::A) + (code - AKEYCODE_A));
            }
            if (code >= AKEYCODE_0 && code <= AKEYCODE_9)
            {
                return static_cast<Key>(static_cast<int>(Key::Key0) + (code - AKEYCODE_0));
            }
            switch (code)
            {
            case AKEYCODE_SPACE: return Key::Space;
            case AKEYCODE_ENTER: return Key::Enter;
            case AKEYCODE_ESCAPE:
            case AKEYCODE_BACK: return Key::Escape;
            case AKEYCODE_TAB: return Key::Tab;
            case AKEYCODE_DEL: return Key::Backspace;
            case AKEYCODE_FORWARD_DEL: return Key::Delete;
            case AKEYCODE_DPAD_UP: return Key::Up;
            case AKEYCODE_DPAD_DOWN: return Key::Down;
            case AKEYCODE_DPAD_LEFT: return Key::Left;
            case AKEYCODE_DPAD_RIGHT: return Key::Right;
            case AKEYCODE_SHIFT_LEFT: return Key::LeftShift;
            case AKEYCODE_SHIFT_RIGHT: return Key::RightShift;
            case AKEYCODE_CTRL_LEFT: return Key::LeftControl;
            case AKEYCODE_CTRL_RIGHT: return Key::RightControl;
            case AKEYCODE_ALT_LEFT: return Key::LeftAlt;
            case AKEYCODE_ALT_RIGHT: return Key::RightAlt;
            case AKEYCODE_COMMA: return Key::Comma;
            case AKEYCODE_PERIOD: return Key::Period;
            case AKEYCODE_MINUS: return Key::Minus;
            case AKEYCODE_EQUALS: return Key::Equal;
            case AKEYCODE_SLASH: return Key::Slash;
            case AKEYCODE_SEMICOLON: return Key::Semicolon;
            case AKEYCODE_APOSTROPHE: return Key::Apostrophe;
            case AKEYCODE_GRAVE: return Key::GraveAccent;
            default: return Key::Unknown;
            }
        }
    }

    // ---- input

    bool AndroidInputDevice::IsKeyDown(const Key key) const
    {
        const auto i = static_cast<std::size_t>(key);
        return key != Key::Unknown && i < KeyCount && (_keys[i] || _pressed[i]);
    }

    bool AndroidInputDevice::IsMouseButtonDown(const Input::MouseButton button) const
    {
        return button == Input::MouseButton::Left && _pointer.IsDown();
    }

    std::optional<Math::Vector2> AndroidInputDevice::CursorPosition() const
    {
        return _pointer.Position();
    }

    bool AndroidInputDevice::OnKey(const int device, const int androidKeyCode, const bool down, const unsigned int unicode)
    {
        bool used = _gamepads.OnKey(device, androidKeyCode, down);
        if (const Key key = KeyOf(androidKeyCode); key != Key::Unknown)
        {
            _keys[static_cast<std::size_t>(key)] = down;
            if (down)
            {
                _pressed[static_cast<std::size_t>(key)] = true;
            }
            used = true;
        }
        if (down && unicode >= 0x20 && _text)
        {
            _text(unicode);
            used = true;
        }
        return used;
    }

    void AndroidInputDevice::EndFrame()
    {
        _pressed.reset();
        _pointer.EndFrame();
        _gamepads.EndFrame();
    }

    // ---- the host

    AndroidHost::AndroidHost(android_app *app, Platform::HostPaths paths) : _app(app), _paths(std::move(paths)), _input(app->activity->vm)
    {
        _input.Gamepads().Scan();
    }

    bool AndroidHost::HasWindow() const
    {
        std::lock_guard lock(_windowMutex);
        return _app->window != nullptr;
    }

    bool AndroidHost::CreateSurface(const Platform::SurfaceOptions &)
    {
        if (!HasWindow())
        {
            _error = "No Android window yet (the engine starts on APP_CMD_INIT_WINDOW)";
            return false;
        }
        _lastWidth = SurfaceWidth();
        _lastHeight = SurfaceHeight();
        return true;
    }

    void AndroidHost::DestroySurface()
    {
        _lastWidth = 0;
        _lastHeight = 0;
    }

    Platform::NativeSurface AndroidHost::Surface() const
    {
        std::lock_guard lock(_windowMutex);
        if (_app->window == nullptr)
        {
            return {};
        }
        return {Platform::NativeSurface::Kind::AndroidWindow, _app->window, nullptr, ANativeWindow_getWidth(_app->window),
                ANativeWindow_getHeight(_app->window)};
    }

    Renderer::Common::Surface AndroidHost::RenderSurface() const
    {
        Renderer::Common::Surface surface;
        std::lock_guard lock(_windowMutex);
        if (_app->window == nullptr)
        {
            return surface;
        }
        surface.kind = Renderer::Common::Surface::Kind::AndroidWindow;
        surface.handle = _app->window;
        // The window comes and goes (the background): each frame looks it up again rather than keeping this one
        surface.presentPixels = [this](const std::uint8_t *rgba, const int width, const int height) { Present(rgba, width, height); };
        surface.framebufferSize = [this] { return std::pair<int, int>{SurfaceWidth(), SurfaceHeight()}; };
#if N2ENGINE_ANDROID_VULKAN
        // The Vulkan renderer (stage 12) makes its VkSurfaceKHR on the window of the moment: after the app comes back
        // from the background that is a new ANativeWindow (Window hands the renderer this Surface again: OnSurfaceRecreated)
        surface.vulkanInstanceExtensions = [] {
            return std::vector<const char *>{VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_ANDROID_SURFACE_EXTENSION_NAME};
        };
        surface.createVulkanSurface = [this](void *instance, void *surfaceOut) {
            std::lock_guard windowLock(_windowMutex);
            if (_app->window == nullptr)
            {
                return static_cast<int>(VK_ERROR_SURFACE_LOST_KHR);
            }
            VkAndroidSurfaceCreateInfoKHR info{};
            info.sType = VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR;
            info.window = _app->window;
            return static_cast<int>(vkCreateAndroidSurfaceKHR(static_cast<VkInstance>(instance), &info, nullptr,
                                                              static_cast<VkSurfaceKHR *>(surfaceOut)));
        };
#endif
        return surface;
    }

    void AndroidHost::Present(const std::uint8_t *rgba, const int width, const int height) const
    {
        std::lock_guard lock(_windowMutex);
        ANativeWindow *window = _app->window;
        if (window == nullptr || width <= 0 || height <= 0)
        {
            return; // in the background: the frame is dropped
        }
        // The buffer is the frame's size; the compositor scales it to the window
        ANativeWindow_setBuffersGeometry(window, width, height, AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM);
        ANativeWindow_Buffer buffer;
        if (ANativeWindow_lock(window, &buffer, nullptr) != 0)
        {
            return;
        }
        const int rows = std::min(height, buffer.height);
        const auto rowBytes = static_cast<std::size_t>(std::min(width, buffer.width)) * 4;
        auto *bits = static_cast<std::uint8_t *>(buffer.bits);
        for (int y = 0; y < rows; ++y)
        {
            // The frame's rows are bottom to top; the window's top to bottom
            const std::uint8_t *source = rgba + static_cast<std::size_t>(height - 1 - y) * width * 4;
            std::memcpy(bits + static_cast<std::size_t>(y) * buffer.stride * 4, source, rowBytes);
        }
        ANativeWindow_unlockAndPost(window);
    }

    int AndroidHost::SurfaceWidth() const
    {
        std::lock_guard lock(_windowMutex);
        return _app->window ? ANativeWindow_getWidth(_app->window) : 0;
    }

    int AndroidHost::SurfaceHeight() const
    {
        std::lock_guard lock(_windowMutex);
        return _app->window ? ANativeWindow_getHeight(_app->window) : 0;
    }

    float AndroidHost::ContentScale() const
    {
        const int density = AConfiguration_getDensity(_app->config);
        return density > 0 ? static_cast<float>(density) / 160.0f : 1.0f;
    }

    float AndroidHost::ScreenDpi() const
    {
        // The configuration's density (issue #478): the display's density bucket in dots per inch (120, 160, 213, 240,
        // 320, 480, 640, ...), which is what Android offers without Java; DisplayMetrics.xdpi, the panel's measured value,
        // would need JNI. ANY and NONE are not densities
        const int density = AConfiguration_getDensity(_app->config);
        return density > 0 && density != ACONFIGURATION_DENSITY_ANY && density != ACONFIGURATION_DENSITY_NONE
                   ? static_cast<float>(density)
                   : 0.0f;
    }

    Platform::SafeAreaInsets AndroidHost::Insets() const
    {
        ARect rect{};
        GameActivity_getWindowInsets(_app->activity, GAMECOMMON_INSETS_TYPE_SYSTEM_BARS, &rect);
        ARect cutout{};
        GameActivity_getWindowInsets(_app->activity, GAMECOMMON_INSETS_TYPE_DISPLAY_CUTOUT, &cutout);
        return {std::max(rect.left, cutout.left), std::max(rect.top, cutout.top), std::max(rect.right, cutout.right),
                std::max(rect.bottom, cutout.bottom)};
    }

    std::vector<std::string> AndroidHost::PreferredLanguages() const
    {
        // The player's thread is attached for as long as it runs (RunPlayer)
        JNIEnv *env = nullptr;
        if (_app->activity->vm->GetEnv(reinterpret_cast<void **>(&env), JNI_VERSION_1_6) != JNI_OK || env->PushLocalFrame(16) != 0)
        {
            return {};
        }
        // The method's object result, or null when it threw
        const auto call = [env](const jobject on, const char *name, const char *signature, const auto... arguments) -> jobject
        {
            const jmethodID method = on == nullptr ? nullptr : env->GetMethodID(env->GetObjectClass(on), name, signature);
            const jobject result = method != nullptr ? env->CallObjectMethod(on, method, arguments...) : nullptr;
            const bool threw = env->ExceptionCheck() == JNI_TRUE;
            env->ExceptionClear();
            return threw ? nullptr : result;
        };
        std::vector<std::string> reported;
        // Not the configuration's list: Android moves the language that the app's own resources fit best to its front
        const jclass type = env->FindClass("android/os/LocaleList");
        const jmethodID getDefault = type != nullptr ? env->GetStaticMethodID(type, "getDefault", "()Landroid/os/LocaleList;") : nullptr;
        const jobject locales = getDefault != nullptr ? env->CallStaticObjectMethod(type, getDefault) : nullptr;
        env->ExceptionClear();
        const jmethodID size = locales != nullptr ? env->GetMethodID(env->GetObjectClass(locales), "size", "()I") : nullptr;
        const jint count = size != nullptr ? env->CallIntMethod(locales, size) : 0;
        for (jint i = 0; i < count; ++i)
        {
            const jobject locale = call(locales, "get", "(I)Ljava/util/Locale;", i);
            const auto tag = static_cast<jstring>(call(locale, "toLanguageTag", "()Ljava/lang/String;"));
            if (const char *const characters = tag != nullptr ? env->GetStringUTFChars(tag, nullptr) : nullptr; characters != nullptr)
            {
                reported.emplace_back(characters);
                env->ReleaseStringUTFChars(tag, characters);
            }
            env->DeleteLocalRef(tag);
            env->DeleteLocalRef(locale);
        }
        env->ExceptionClear();
        env->PopLocalFrame(nullptr);
        return Platform::TidyLanguages(reported);
    }

    void AndroidHost::SetTextInputActive(const bool active)
    {
        if (active)
        {
            GameActivity_showSoftInput(_app->activity, GAMEACTIVITY_SHOW_SOFT_INPUT_IMPLICIT);
        }
        else
        {
            GameActivity_hideSoftInput(_app->activity, 0);
        }
    }

    void AndroidHost::SetKeepScreenOn(const bool on)
    {
        if (on)
        {
            GameActivity_setWindowFlags(_app->activity, AWINDOW_FLAG_KEEP_SCREEN_ON, 0);
        }
        else
        {
            GameActivity_setWindowFlags(_app->activity, 0, AWINDOW_FLAG_KEEP_SCREEN_ON);
        }
    }

    void AndroidHost::OnWindowChanged()
    {
        const int width = SurfaceWidth();
        const int height = SurfaceHeight();
        if (width > 0 && height > 0 && (width != _lastWidth || height != _lastHeight))
        {
            _lastWidth = width;
            _lastHeight = height;
            if (_resize)
            {
                _resize(width, height);
            }
        }
    }

    void AndroidHost::OnWindowFocus(const bool focused)
    {
        _windowFocused = focused;
        if (!focused)
        {
            _input.Gamepads().ReleaseAll();
        }
    }

    void AndroidHost::OnLifecycle(const Platform::LifecycleEvent event)
    {
        if (event == Platform::LifecycleEvent::QuitRequested)
        {
            _closeRequested = true;
        }
        else if (event == Platform::LifecycleEvent::Paused || event == Platform::LifecycleEvent::Resumed)
        {
            _active = event == Platform::LifecycleEvent::Resumed;
            if (_active)
            {
                _input.Gamepads().Scan(); // one may have come or gone meanwhile
            }
            else
            {
                _input.Gamepads().ReleaseAll(); // the events that would let go go elsewhere now
            }
        }
        if (_lifecycle)
        {
            _lifecycle(event);
        }
    }
}
