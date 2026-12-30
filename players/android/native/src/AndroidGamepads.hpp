#pragma once

#include <chrono>
#include <map>
#include <string>

#include <jni.h>

#include <engine/input/DeviceGamepads.hpp>

namespace N2Engine::Android
{
    /**
     * The system's gamepads (issue #606; docs/android.html#gamepads): android.view.InputDevice through JNI, with framework
     * classes only, so an app that embeds the player needs no Java of the engine's. On the game's thread, which RunPlayer
     * attaches to the Java VM.
     *
     * What counts as one: a device that is not virtual, says it is a gamepad and has a joystick's axes (a phone's fingerprint
     * sensor or a remote control can say the first two), or any device once it sends a gamepad's button.
     */
    class AndroidGamepads
    {
    public:
        explicit AndroidGamepads(JavaVM *vm) : _vm(vm) {}
        ~AndroidGamepads();
        AndroidGamepads(const AndroidGamepads &) = delete;
        AndroidGamepads &operator=(const AndroidGamepads &) = delete;

        /// Lets go of the gamepads that went, then takes the new ones
        void Scan();
        /// Scan, once a second
        void ScanNowAndThen();

        /// A gamepad key (AKEYCODE_BUTTON_*, or a D-pad key of a gamepad) went down or up; false for any other
        bool OnKey(int device, int androidKeyCode, bool down);

        /// A joystick motion event's axes, as Android has them
        struct Axes
        {
            float leftX = 0, leftY = 0, rightX = 0, rightY = 0;
            float leftTrigger = 0, rightTrigger = 0; // LTRIGGER and RTRIGGER, or BRAKE and GAS: 0..1
            float hatX = 0, hatY = 0;
        };
        void OnAxes(int device, const Axes &axes);

        /// Sets the motors of the gamepad at a slot; false when it has none
        bool Rumble(int slot, float lowFrequency, float highFrequency);

        /// The app no longer gets events: nothing stays pressed
        void ReleaseAll();
        void EndFrame() { _gamepads.EndFrame(); }

        [[nodiscard]] const Input::DeviceGamepads &Slots() const { return _gamepads; }

    private:
        /// What a gamepad has two ways of saying: a D-pad by keys or as a hat, a trigger by a key or as an axis
        struct Twofold
        {
            bool keyUp = false, keyDown = false, keyLeft = false, keyRight = false;
            float hatX = 0, hatY = 0;
            bool leftKey = false, rightKey = false;
            float leftTrigger = 0, rightTrigger = 0;
        };
        struct Known
        {
            Twofold twofold;
            /// A trigger with an axis goes by that alone: its key says pressed at the lightest touch
            bool leftAxis = false, rightAxis = false;
            /// Its Vibrator or VibratorManager (a global reference), kept from the first rumble on: Android stops a vibration only
            /// for the object that started it
            jobject vibrator = nullptr;
        };
        void Apply(int device, const Known &known);
        void Forget(int device);
        /// Takes the device in; anyKind: it sent a gamepad's button, whatever it says it is
        bool Take(JNIEnv *env, int device, bool anyKind);
        [[nodiscard]] JNIEnv *Env() const;

        JavaVM *_vm;
        Input::DeviceGamepads _gamepads;
        std::map<int, Known> _known; // the ones that have a slot
        std::chrono::steady_clock::time_point _nextScan{};
    };
}
