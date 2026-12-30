#include "IosGamepads.hpp"

#import <CoreHaptics/CoreHaptics.h>
#import <GameController/GameController.h>

#include <algorithm>

using N2Engine::Input::GamepadAxis;
using N2Engine::Input::GamepadButton;
using N2Engine::Input::GamepadIdentity;
using N2Engine::Input::GamepadState;
using N2Engine::Input::GamepadType;

// One motor: a haptic engine for one place of a controller, and the vibration that it plays while it is on. Core Haptics
// stops an engine by itself (the app went to the background, the controller to sleep): it is then made anew when next needed
@interface N2Motor : NSObject
- (instancetype)initWithController:(GCController *)controller locality:(GCHapticsLocality)locality;
- (BOOL)setStrength:(float)strength;
@end

@implementation N2Motor
{
    __weak GCController *_controller;
    GCHapticsLocality _locality;
    CHHapticEngine *_engine;
    id<CHHapticPatternPlayer> _player;
    BOOL _on;
}

- (instancetype)initWithController:(GCController *)controller locality:(GCHapticsLocality)locality
{
    if ((self = [super init]))
    {
        _controller = controller;
        _locality = locality;
    }
    return self;
}

- (void)dealloc
{
    [_engine stopWithCompletionHandler:nil];
}

- (void)lose:(CHHapticEngine *)engine
{
    if (_engine != engine) return;
    _engine = nil;
    _player = nil;
    _on = NO;
}

- (BOOL)start
{
    if (_player != nil) return YES;
    CHHapticEngine *engine = [_controller.haptics createEngineWithLocality:_locality];
    if (engine == nil) return NO;
    engine.playsHapticsOnly = YES;
    // Both come on a thread of Core Haptics
    __weak N2Motor *weakSelf = self;
    __weak CHHapticEngine *weakEngine = engine;
    engine.stoppedHandler = ^(CHHapticEngineStoppedReason reason) {
        (void)reason;
        dispatch_async(dispatch_get_main_queue(), ^{ [weakSelf lose:weakEngine]; });
    };
    engine.resetHandler = ^{
        dispatch_async(dispatch_get_main_queue(), ^{ [weakSelf lose:weakEngine]; });
    };
    NSError *error = nil;
    if (![engine startAndReturnError:&error]) return NO;
    // At full strength without an end; the strength is then set while it plays
    CHHapticEventParameter *full = [[CHHapticEventParameter alloc] initWithParameterID:CHHapticEventParameterIDHapticIntensity value:1.0f];
    CHHapticEvent *event = [[CHHapticEvent alloc] initWithEventType:CHHapticEventTypeHapticContinuous
                                                         parameters:@[ full ]
                                                       relativeTime:0
                                                           duration:GCHapticDurationInfinite];
    CHHapticPattern *pattern = [[CHHapticPattern alloc] initWithEvents:@[ event ] parameters:@[] error:&error];
    id<CHHapticPatternPlayer> player = pattern == nil ? nil : [engine createPlayerWithPattern:pattern error:&error];
    if (player == nil)
    {
        [engine stopWithCompletionHandler:nil];
        return NO;
    }
    _engine = engine;
    _player = player;
    _on = NO;
    return YES;
}

- (BOOL)setStrength:(float)strength
{
    NSError *error = nil;
    if (strength <= 0.0f)
    {
        if (_on) [_player stopAtTime:0 error:&error];
        _on = NO;
        return YES;
    }
    if (![self start]) return NO;
    CHHapticDynamicParameter *intensity = [[CHHapticDynamicParameter alloc] initWithParameterID:CHHapticDynamicParameterIDHapticIntensityControl
                                                                                           value:strength
                                                                                    relativeTime:0];
    if (![_player sendParameters:@[ intensity ] atTime:0 error:&error]) return NO;
    if (!_on) _on = [_player startAtTime:0 error:&error];
    return _on;
}
@end

// A controller with its motors, made when it first rumbles
@interface N2Controller : NSObject
@property(nonatomic, strong, readonly) GCController *controller;
- (instancetype)initWithController:(GCController *)controller;
- (BOOL)rumbleLow:(float)low high:(float)high;
@end

@implementation N2Controller
{
    NSArray<N2Motor *> *_motors; // the heavy and the light one, or one for both; nil: not asked for yet
}

- (instancetype)initWithController:(GCController *)controller
{
    if ((self = [super init])) _controller = controller;
    return self;
}

- (BOOL)rumbleLow:(float)low high:(float)high
{
    GCDeviceHaptics *haptics = _controller.haptics;
    if (haptics == nil) return NO;
    if (_motors == nil)
    {
        if (low <= 0.0f && high <= 0.0f) return YES; // never rumbled
        const auto motor = [&](GCHapticsLocality locality) { return [[N2Motor alloc] initWithController:_controller locality:locality]; };
        NSSet<GCHapticsLocality> *places = haptics.supportedLocalities;
        const bool both = [places containsObject:GCHapticsLocalityLeftHandle] && [places containsObject:GCHapticsLocalityRightHandle];
        _motors = both ? @[ motor(GCHapticsLocalityLeftHandle), motor(GCHapticsLocalityRightHandle) ] : @[ motor(GCHapticsLocalityDefault) ];
    }
    if (_motors.count == 1) return [_motors[0] setStrength:std::max(low, high)];
    const BOOL left = [_motors[0] setStrength:low];
    const BOOL right = [_motors[1] setStrength:high];
    return left && right;
}
@end

namespace N2Engine::Ios
{
    namespace
    {
        using Controllers = NSMutableDictionary<NSNumber *, N2Controller *>;

        bool Says(GCController *controller, NSString *what)
        {
            return [controller.productCategory rangeOfString:what options:NSCaseInsensitiveSearch].location != NSNotFound;
        }

        /// GameController tells no USB numbers, only a category
        GamepadIdentity IdentityOf(GCController *controller)
        {
            GamepadIdentity identity;
            if (Says(controller, @"Xbox"))
            {
                identity.type = GamepadType::Xbox;
            }
            else if (Says(controller, @"DualShock") || Says(controller, @"DualSense"))
            {
                identity.type = GamepadType::PlayStation;
            }
            else if (Says(controller, @"Switch") || Says(controller, @"Joy-Con"))
            {
                identity.type = GamepadType::Switch;
            }
            return identity; // else the name decides (GamepadTypeOf)
        }

        GamepadState StateOf(GCController *controller)
        {
            GCExtendedGamepad *pad = controller.extendedGamepad;
            GamepadState state = Input::DeviceGamepads::AtRest();
            const auto button = [&state](const GamepadButton which, GCControllerButtonInput *input) {
                state.buttons[static_cast<std::size_t>(which)] = input != nil && input.pressed;
            };
            const auto axis = [&state](const GamepadAxis which, const float value) { state.axes[static_cast<std::size_t>(which)] = value; };
            // The engine names buttons by where they are. GameController does too, but for a Switch Pro Controller and a pair of
            // Joy-Cons, which it reads by their labels (A is the right one)
            const bool byLabel = Says(controller, @"Switch Pro") || Says(controller, @"Joy-Con (L/R)");
            button(GamepadButton::South, byLabel ? pad.buttonB : pad.buttonA);
            button(GamepadButton::East, byLabel ? pad.buttonA : pad.buttonB);
            button(GamepadButton::West, byLabel ? pad.buttonY : pad.buttonX);
            button(GamepadButton::North, byLabel ? pad.buttonX : pad.buttonY);
            button(GamepadButton::LeftBumper, pad.leftShoulder);
            button(GamepadButton::RightBumper, pad.rightShoulder);
            button(GamepadButton::Back, pad.buttonOptions);
            button(GamepadButton::Start, pad.buttonMenu);
            button(GamepadButton::Guide, pad.buttonHome);
            button(GamepadButton::LeftThumb, pad.leftThumbstickButton);
            button(GamepadButton::RightThumb, pad.rightThumbstickButton);
            button(GamepadButton::DpadUp, pad.dpad.up);
            button(GamepadButton::DpadRight, pad.dpad.right);
            button(GamepadButton::DpadDown, pad.dpad.down);
            button(GamepadButton::DpadLeft, pad.dpad.left);
            // Up is +1 here and -1 in the engine; triggers are 0..1 here and rest at -1 in the engine
            axis(GamepadAxis::LeftX, pad.leftThumbstick.xAxis.value);
            axis(GamepadAxis::LeftY, -pad.leftThumbstick.yAxis.value);
            axis(GamepadAxis::RightX, pad.rightThumbstick.xAxis.value);
            axis(GamepadAxis::RightY, -pad.rightThumbstick.yAxis.value);
            axis(GamepadAxis::LeftTrigger, pad.leftTrigger.value * 2.0f - 1.0f);
            axis(GamepadAxis::RightTrigger, pad.rightTrigger.value * 2.0f - 1.0f);
            return state;
        }
    }

    IosGamepads::IosGamepads() : _controllers((__bridge_retained void *)[Controllers dictionary]) {}

    IosGamepads::~IosGamepads()
    {
        Controllers *known = (__bridge_transfer Controllers *)_controllers;
        for (N2Controller *controller in known.allValues) controller.controller.extendedGamepad.valueChangedHandler = nil;
    }

    void IosGamepads::Update()
    {
        Controllers *known = (__bridge Controllers *)_controllers;
        NSArray<GCController *> *present = GCController.controllers;
        // First the ones that went, so that one connected again gets its slot back (in the next frame)
        for (NSNumber *number in known.allKeys)
        {
            if (![present containsObject:known[number].controller])
            {
                known[number].controller.extendedGamepad.valueChangedHandler = nil;
                _gamepads.Disconnect(number.longLongValue);
                [known removeObjectForKey:number];
            }
        }
        for (GCController *controller in present)
        {
            if (controller.extendedGamepad == nil) continue;
            NSNumber *number = nil;
            for (NSNumber *candidate in known)
            {
                if (known[candidate].controller == controller) number = candidate;
            }
            if (number == nil)
            {
                NSString *name = controller.vendorName ?: controller.productCategory;
                const auto device = _nextNumber;
                if (_gamepads.Connect(device, name == nil ? "Game controller" : name.UTF8String, IdentityOf(controller)) < 0) continue;
                ++_nextNumber;
                number = @(device);
                known[number] = [[N2Controller alloc] initWithController:controller];
                // Between two frames too, on the main thread: a short press is not missed
                Input::DeviceGamepads *gamepads = &_gamepads;
                controller.extendedGamepad.valueChangedHandler = ^(GCExtendedGamepad *changed, GCControllerElement *element) {
                    (void)element;
                    GCController *its = changed.controller;
                    if (its != nil) gamepads->SetState(device, StateOf(its));
                };
            }
            _gamepads.SetState(number.longLongValue, StateOf(controller));
        }
    }

    bool IosGamepads::Rumble(const int slot, const float lowFrequency, const float highFrequency)
    {
        const auto device = _gamepads.DeviceAt(slot);
        N2Controller *controller = device ? ((__bridge Controllers *)_controllers)[@(*device)] : nil;
        return controller != nil && [controller rumbleLow:lowFrequency high:highFrequency];
    }
}
