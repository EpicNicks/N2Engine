#include "AndroidGamepads.hpp"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <optional>
#include <vector>

#include <android/api-level.h>
#include <android/input.h>
#include <android/keycodes.h>

namespace N2Engine::Android
{
    using Input::GamepadAxis;
    using Input::GamepadButton;

    namespace
    {
        /// The local references made while it lives are let go with it: the game's thread never returns to Java, which would
        /// do that. An exception ends with it too
        class LocalFrame
        {
        public:
            explicit LocalFrame(JNIEnv *env) : _env(env), _made(env->PushLocalFrame(32) == JNI_OK) {}
            ~LocalFrame()
            {
                _env->ExceptionClear();
                if (_made)
                {
                    _env->PopLocalFrame(nullptr);
                }
            }
            LocalFrame(const LocalFrame &) = delete;
            LocalFrame &operator=(const LocalFrame &) = delete;
            explicit operator bool() const { return _made; }

        private:
            JNIEnv *_env;
            bool _made;
        };

        /// Whether the last call threw; the exception is cleared
        bool Threw(JNIEnv *env)
        {
            const bool threw = env->ExceptionCheck() == JNI_TRUE;
            env->ExceptionClear();
            return threw;
        }

        jobject CallObject(JNIEnv *env, jobject on, const char *name, const char *signature, ...)
        {
            const jmethodID method = on == nullptr ? nullptr : env->GetMethodID(env->GetObjectClass(on), name, signature);
            if (Threw(env) || method == nullptr)
            {
                return nullptr;
            }
            va_list arguments;
            va_start(arguments, signature);
            const jobject result = env->CallObjectMethodV(on, method, arguments);
            va_end(arguments);
            return Threw(env) ? nullptr : result;
        }

        int CallInt(JNIEnv *env, jobject on, const char *name)
        {
            const jmethodID method = env->GetMethodID(env->GetObjectClass(on), name, "()I");
            if (Threw(env) || method == nullptr)
            {
                return 0;
            }
            const jint result = env->CallIntMethod(on, method);
            return Threw(env) ? 0 : result;
        }

        bool CallBool(JNIEnv *env, jobject on, const char *name)
        {
            const jmethodID method = env->GetMethodID(env->GetObjectClass(on), name, "()Z");
            if (Threw(env) || method == nullptr)
            {
                return false;
            }
            const jboolean result = env->CallBooleanMethod(on, method);
            return !Threw(env) && result == JNI_TRUE;
        }

        /// False when it threw
        bool CallVoid(JNIEnv *env, jobject on, const char *name, const char *signature, ...)
        {
            const jmethodID method = on == nullptr ? nullptr : env->GetMethodID(env->GetObjectClass(on), name, signature);
            if (Threw(env) || method == nullptr)
            {
                return false;
            }
            va_list arguments;
            va_start(arguments, signature);
            env->CallVoidMethodV(on, method, arguments);
            va_end(arguments);
            return !Threw(env);
        }

        jobject CallStaticObject(JNIEnv *env, const char *className, const char *name, const char *signature, ...)
        {
            const jclass type = env->FindClass(className);
            const jmethodID method = Threw(env) || type == nullptr ? nullptr : env->GetStaticMethodID(type, name, signature);
            if (Threw(env) || method == nullptr)
            {
                return nullptr;
            }
            va_list arguments;
            va_start(arguments, signature);
            const jobject result = env->CallStaticObjectMethodV(type, method, arguments);
            va_end(arguments);
            return Threw(env) ? nullptr : result;
        }

        std::vector<jint> Ints(JNIEnv *env, const jobject array)
        {
            if (array == nullptr)
            {
                return {};
            }
            const auto ints = static_cast<jintArray>(array);
            std::vector<jint> values(static_cast<std::size_t>(env->GetArrayLength(ints)));
            env->GetIntArrayRegion(ints, 0, static_cast<jsize>(values.size()), values.data());
            return Threw(env) ? std::vector<jint>{} : values;
        }

        jobject DeviceOf(JNIEnv *env, const int device)
        {
            return CallStaticObject(env, "android/view/InputDevice", "getDevice", "(I)Landroid/view/InputDevice;", static_cast<jint>(device));
        }

        std::string TextOf(JNIEnv *env, const jobject text)
        {
            if (text == nullptr)
            {
                return {};
            }
            const auto string = static_cast<jstring>(text);
            const char *characters = env->GetStringUTFChars(string, nullptr);
            if (characters == nullptr)
            {
                return {};
            }
            std::string result(characters);
            env->ReleaseStringUTFChars(string, characters);
            return result;
        }

        bool HasJoystickAxis(JNIEnv *env, const jobject device, const int axis)
        {
            return CallObject(env, device, "getMotionRange", "(II)Landroid/view/InputDevice$MotionRange;", static_cast<jint>(axis),
                              static_cast<jint>(AINPUT_SOURCE_JOYSTICK)) != nullptr;
        }

        /// A vibration of this strength (0..1, not 0) that goes on until it is cancelled
        jobject Vibration(JNIEnv *env, const float strength)
        {
            const jlongArray timings = env->NewLongArray(2);
            const jintArray amplitudes = env->NewIntArray(2);
            if (Threw(env) || timings == nullptr || amplitudes == nullptr)
            {
                return nullptr;
            }
            // Before Android 12 a gamepad's vibrator takes the timings alone, as off, on, off...: so the first is an off of 0 ms
            const jlong times[] = {0, 1000};
            const jint strengths[] = {0, std::clamp(static_cast<jint>(std::lround(strength * 255.0f)), 1, 255)};
            env->SetLongArrayRegion(timings, 0, 2, times);
            env->SetIntArrayRegion(amplitudes, 0, 2, strengths);
            return CallStaticObject(env, "android/os/VibrationEffect", "createWaveform", "([J[II)Landroid/os/VibrationEffect;", timings, amplitudes,
                                    static_cast<jint>(0));
        }

        std::optional<GamepadButton> ButtonOf(const int code)
        {
            switch (code)
            {
            case AKEYCODE_BUTTON_A: return GamepadButton::South;
            case AKEYCODE_BUTTON_B: return GamepadButton::East;
            case AKEYCODE_BUTTON_X: return GamepadButton::West;
            case AKEYCODE_BUTTON_Y: return GamepadButton::North;
            case AKEYCODE_BUTTON_L1: return GamepadButton::LeftBumper;
            case AKEYCODE_BUTTON_R1: return GamepadButton::RightBumper;
            case AKEYCODE_BUTTON_SELECT: return GamepadButton::Back;
            case AKEYCODE_BUTTON_START: return GamepadButton::Start;
            case AKEYCODE_BUTTON_MODE: return GamepadButton::Guide;
            case AKEYCODE_BUTTON_THUMBL: return GamepadButton::LeftThumb;
            case AKEYCODE_BUTTON_THUMBR: return GamepadButton::RightThumb;
            default: return std::nullopt;
            }
        }

        bool *TwofoldKey(auto &twofold, const int code)
        {
            switch (code)
            {
            case AKEYCODE_DPAD_UP: return &twofold.keyUp;
            case AKEYCODE_DPAD_DOWN: return &twofold.keyDown;
            case AKEYCODE_DPAD_LEFT: return &twofold.keyLeft;
            case AKEYCODE_DPAD_RIGHT: return &twofold.keyRight;
            case AKEYCODE_BUTTON_L2: return &twofold.leftKey;
            case AKEYCODE_BUTTON_R2: return &twofold.rightKey;
            default: return nullptr;
            }
        }
    }

    JNIEnv *AndroidGamepads::Env() const
    {
        JNIEnv *env = nullptr;
        return _vm != nullptr && _vm->GetEnv(reinterpret_cast<void **>(&env), JNI_VERSION_1_6) == JNI_OK ? env : nullptr;
    }

    AndroidGamepads::~AndroidGamepads()
    {
        while (!_known.empty())
        {
            Forget(_known.begin()->first);
        }
    }

    void AndroidGamepads::Forget(const int device)
    {
        _gamepads.Disconnect(device);
        if (const auto known = _known.find(device); known != _known.end())
        {
            if (JNIEnv *env = Env(); env != nullptr && known->second.vibrator != nullptr)
            {
                env->DeleteGlobalRef(known->second.vibrator);
            }
            _known.erase(known);
        }
    }

    bool AndroidGamepads::Take(JNIEnv *env, const int device, const bool anyKind)
    {
        const jobject found = DeviceOf(env, device);
        if (found == nullptr)
        {
            // Gone since it sent its event, or no device at all (an event that a test makes up)
            if (!anyKind || _gamepads.Connect(device, "Android gamepad") < 0)
            {
                return false;
            }
            _known[device] = {};
            return true;
        }
        const auto sources = static_cast<std::uint32_t>(CallInt(env, found, "getSources"));
        constexpr std::uint32_t Gamepad = AINPUT_SOURCE_GAMEPAD; // every bit: a keyboard has some of them
        const bool is = (sources & Gamepad) == Gamepad && !CallBool(env, found, "isVirtual") &&
                        (HasJoystickAxis(env, found, AMOTION_EVENT_AXIS_X) || HasJoystickAxis(env, found, AMOTION_EVENT_AXIS_HAT_X));
        if (!is && !anyKind)
        {
            return false;
        }
        const Input::GamepadIdentity identity{.vendor = static_cast<std::uint16_t>(CallInt(env, found, "getVendorId")),
                                              .product = static_cast<std::uint16_t>(CallInt(env, found, "getProductId"))};
        if (_gamepads.Connect(device, TextOf(env, CallObject(env, found, "getName", "()Ljava/lang/String;")), identity) < 0)
        {
            return false;
        }
        Known &known = _known[device];
        known.leftAxis = HasJoystickAxis(env, found, AMOTION_EVENT_AXIS_LTRIGGER) || HasJoystickAxis(env, found, AMOTION_EVENT_AXIS_BRAKE);
        known.rightAxis = HasJoystickAxis(env, found, AMOTION_EVENT_AXIS_RTRIGGER) || HasJoystickAxis(env, found, AMOTION_EVENT_AXIS_GAS);
        return true;
    }

    void AndroidGamepads::Scan()
    {
        _nextScan = std::chrono::steady_clock::now() + std::chrono::seconds(1);
        JNIEnv *env = Env();
        if (env == nullptr)
        {
            return;
        }
        std::vector<jint> devices;
        {
            const LocalFrame frame(env);
            const jobject ids = frame ? CallStaticObject(env, "android/view/InputDevice", "getDeviceIds", "()[I") : nullptr;
            if (ids == nullptr)
            {
                return; // not known: nothing goes
            }
            devices = Ints(env, ids);
        }
        // First the ones that went: a gamepad plugged in again is a new device, and gets its slot back, in the next frame
        for (int slot = 0; slot < Input::MaxGamepads; ++slot)
        {
            if (const auto device = _gamepads.DeviceAt(slot); device && std::ranges::find(devices, static_cast<jint>(*device)) == devices.end())
            {
                Forget(static_cast<int>(*device));
                _nextScan = {};
            }
        }
        for (const jint device : devices)
        {
            if (_gamepads.SlotOf(device) < 0)
            {
                const LocalFrame frame(env);
                if (frame)
                {
                    Take(env, device, false);
                }
            }
        }
    }

    void AndroidGamepads::ScanNowAndThen()
    {
        if (std::chrono::steady_clock::now() >= _nextScan)
        {
            Scan();
        }
    }

    bool AndroidGamepads::OnKey(const int device, const int androidKeyCode, const bool down)
    {
        const auto button = ButtonOf(androidKeyCode);
        const bool isGamepads = button || androidKeyCode == AKEYCODE_BUTTON_L2 || androidKeyCode == AKEYCODE_BUTTON_R2;
        if (_gamepads.SlotOf(device) < 0)
        {
            // The D-pad keys of a keyboard or a remote control are arrow keys only
            if (!isGamepads || !down)
            {
                return false;
            }
            Scan();
            if (_gamepads.SlotOf(device) < 0)
            {
                JNIEnv *env = Env();
                if (env == nullptr)
                {
                    return false;
                }
                const LocalFrame frame(env);
                if (!frame || !Take(env, device, true))
                {
                    return false;
                }
            }
        }
        if (button)
        {
            _gamepads.SetButton(device, *button, down);
            return true;
        }
        Known &known = _known[device];
        bool *key = TwofoldKey(known.twofold, androidKeyCode);
        if (key == nullptr)
        {
            return false;
        }
        *key = down;
        Apply(device, known);
        return true;
    }

    void AndroidGamepads::OnAxes(const int device, const Axes &axes)
    {
        if (_gamepads.SlotOf(device) < 0)
        {
            ScanNowAndThen(); // not for every event of a joystick that is no gamepad
            if (_gamepads.SlotOf(device) < 0)
            {
                return;
            }
        }
        _gamepads.SetAxis(device, GamepadAxis::LeftX, axes.leftX);
        _gamepads.SetAxis(device, GamepadAxis::LeftY, axes.leftY);
        _gamepads.SetAxis(device, GamepadAxis::RightX, axes.rightX);
        _gamepads.SetAxis(device, GamepadAxis::RightY, axes.rightY);
        Known &known = _known[device];
        Twofold &twofold = known.twofold;
        twofold.hatX = axes.hatX;
        twofold.hatY = axes.hatY;
        twofold.leftTrigger = axes.leftTrigger;
        twofold.rightTrigger = axes.rightTrigger;
        Apply(device, known);
    }

    void AndroidGamepads::Apply(const int device, const Known &known)
    {
        const Twofold &twofold = known.twofold;
        _gamepads.SetButton(device, GamepadButton::DpadUp, twofold.keyUp || twofold.hatY < -0.5f);
        _gamepads.SetButton(device, GamepadButton::DpadDown, twofold.keyDown || twofold.hatY > 0.5f);
        _gamepads.SetButton(device, GamepadButton::DpadLeft, twofold.keyLeft || twofold.hatX < -0.5f);
        _gamepads.SetButton(device, GamepadButton::DpadRight, twofold.keyRight || twofold.hatX > 0.5f);
        // Android's triggers are 0..1; the engine's rest at -1 and are +1 fully pressed (GLFW's convention). A key without an
        // axis is a trigger that is only on or off (the Switch Pro Controller's)
        const auto trigger = [](const bool hasAxis, const float axis, const bool key) { return (hasAxis || !key ? axis : 1.0f) * 2.0f - 1.0f; };
        _gamepads.SetAxis(device, GamepadAxis::LeftTrigger, trigger(known.leftAxis, twofold.leftTrigger, twofold.leftKey));
        _gamepads.SetAxis(device, GamepadAxis::RightTrigger, trigger(known.rightAxis, twofold.rightTrigger, twofold.rightKey));
    }

    void AndroidGamepads::ReleaseAll()
    {
        _gamepads.ReleaseAll();
        for (auto &[device, known] : _known)
        {
            known.twofold = {};
        }
    }

    bool AndroidGamepads::Rumble(const int slot, const float lowFrequency, const float highFrequency)
    {
        const auto device = _gamepads.DeviceAt(slot);
        JNIEnv *env = device ? Env() : nullptr;
        if (env == nullptr)
        {
            return false;
        }
        const LocalFrame frame(env);
        if (!frame)
        {
            return false;
        }
        const bool hasManager = android_get_device_api_level() >= 31;
        jobject &vibrator = _known[static_cast<int>(*device)].vibrator;
        if (vibrator == nullptr)
        {
            const jobject found = DeviceOf(env, static_cast<int>(*device));
            const jobject its = hasManager ? CallObject(env, found, "getVibratorManager", "()Landroid/os/VibratorManager;")
                                           : CallObject(env, found, "getVibrator", "()Landroid/os/Vibrator;");
            vibrator = its == nullptr ? nullptr : env->NewGlobalRef(its);
            if (vibrator == nullptr)
            {
                return false;
            }
        }
        const bool stop = lowFrequency <= 0.0f && highFrequency <= 0.0f;
        const float strongest = std::max(lowFrequency, highFrequency);
        if (!hasManager)
        {
            // One vibrator, which is there even for a gamepad without a motor, and is only on or off
            if (!CallBool(env, vibrator, "hasVibrator"))
            {
                return false;
            }
            if (stop)
            {
                return CallVoid(env, vibrator, "cancel", "()V");
            }
            const jobject effect = Vibration(env, strongest);
            return effect != nullptr && CallVoid(env, vibrator, "vibrate", "(Landroid/os/VibrationEffect;)V", effect);
        }

        const std::vector<jint> motors = Ints(env, CallObject(env, vibrator, "getVibratorIds", "()[I"));
        if (motors.empty())
        {
            return false;
        }
        if (stop)
        {
            return CallVoid(env, vibrator, "cancel", "()V");
        }
        // Two motors: the heavy one is the first
        jobject all = CallStaticObject(env, "android/os/CombinedVibration", "startParallel", "()Landroid/os/CombinedVibration$ParallelCombination;");
        const auto add = [&](const jint motor, const float strength) {
            if (strength > 0.0f)
            {
                const jobject effect = Vibration(env, strength);
                all = effect == nullptr ? nullptr
                                        : CallObject(env, all, "addVibrator", "(ILandroid/os/VibrationEffect;)Landroid/os/CombinedVibration$ParallelCombination;",
                                                     motor, effect);
            }
        };
        if (motors.size() == 1)
        {
            add(motors[0], strongest);
        }
        else
        {
            add(motors[0], lowFrequency);
            add(motors[1], highFrequency);
        }
        const jobject vibration = CallObject(env, all, "combine", "()Landroid/os/CombinedVibration;");
        return vibration != nullptr && CallVoid(env, vibrator, "vibrate", "(Landroid/os/CombinedVibration;)V", vibration);
    }
}
