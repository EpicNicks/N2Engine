# Hands-on checklist: what only a person with the hardware can check (December 2026)

For issues #606 (gamepads), #422 (web player) and #149 (editor against a live host). Everything a script could check was run first;
the results are in a comment on each issue. This list is what is left. It replaces the open boxes of
`user-verification-checklist.md` and `live-host-verification-149.md` for these three issues; those files keep the details.

Report per line: pass, fail or not tried, with the device, system and browser. File an issue for each failure.

## 1. Gamepads on a PC (#606), about 30 minutes

Copy `tests/projects/android_gamepad` somewhere and replace its `assets/scripts/ReportGamepad.lua` with the script at the end of
this file. It logs every gamepad and every button and axis of all four, and rumbles the pad that was pressed: South a short one,
East the heavy motor, North until West is pressed. A Release player shows the log when it is started with `--console-log`. (The
script was run in the engine with made-up pads only.)

For each of an Xbox pad, a DualShock 4 or DualSense and a Switch Pro Controller, over USB and then over Bluetooth:

- [ ] Its name and type (`xbox`, `playstation`, `switch`).
- [ ] The face buttons by position: South is the lowest one on every pad (A, Cross, and B on the Switch Pro).
- [ ] The sticks, the D-pad and the triggers. The Switch Pro's triggers are only on or off.
- [ ] Rumble: it shakes this pad and no other, with two pads connected as well.

Then, with any pad:

- [ ] Unplug it while a button is held: the game lets go of the button. Plug it in again: it has its number back.
- [ ] Under Steam Input: which type it reports (Steam usually shows every pad as an Xbox one; that is expected).

## 2. Gamepads on phones (#606), about 20 minutes

CI plugs a virtual pad into an Android emulator. No real pad and no iPhone has been tried. Use the same project; for a phone, add
`"arm64-v8a"` to `abis` in its `project.n2proj`. The log is in `adb logcat` on Android and in Xcode's console on iOS.

- [ ] Android phone, pad over Bluetooth and over USB: name, type, face buttons by position, D-pad, both sticks, both triggers from a
  light touch to fully pressed, rumble.
- [ ] iPhone or iPad with an Xbox, PlayStation or Switch pad: the same. **On the Nintendo pad check South and East**: whether iOS
  reports its buttons by position or by letter could not be settled without one.
- [ ] Press North, then go to the home screen while the pad rumbles: it stops, and stays off when you come back.
- [ ] A pad without a motor: `rumble false` is logged (before Android 12 it may say true), and the phone itself does not
  vibrate.
- [ ] Android TV or a keyboard: its arrow keys no longer act as a gamepad's D-pad. That is intended; say so if a game needs it.

## 3. Web player (#422), about 40 minutes

`docs/web-checklist.html` has each step in full. Edge, Chromium, Firefox and Playwright's WebKit passed the scripted parts.

- [ ] Safari on a Mac and on an iPhone or iPad: steps 1 to 6.
- [ ] A phone (Chrome on Android, Safari on iOS): a tap presses a button; two fingers are two touches; dragging neither scrolls nor
  zooms the page; the page survives the 500 boxes of step 9.
- [ ] A real gamepad in Chrome or Edge, and in Firefox (step 3). The scripts only faked one.
- [ ] Sound by ear (step 8): the loop has no gap, a sound moves from left to right, a hidden tab is silent and comes back.
- [ ] A real static host, such as GitHub Pages: it loads, compressed or not (step 5).
- [ ] The browser's zoom and a second display with another scaling.
- [ ] A lost graphics device while playing (Chrome: `about:gpucrash` in another tab): the picture comes back.
- [ ] `samples/features-445`: the wave moves smoothly; a gamepad moves the selection, and a tap presses a button.

## 4. The editor and a live host (#149), about 30 minutes

Passed by script on 2026-12-30: opening, editing, undo, saving, Play, Pause, Step and Stop with the OpenGL host; ssh, TLS with a
pinned certificate, the roles, Remote Play and adding plugins on a remote host. Left:

- [ ] With the mouse: picking, dragging a gizmo, Esc during a drag (nothing is changed), the camera.
- [ ] In a running game: a real keyboard and a real gamepad.
- [ ] The game's sound, by ear, locally and from a remote host.
- [ ] **Build and reload** a C# plugin in a scene with unsaved changes: they are kept.
- [ ] The #445 fields: edit them in the inspector, undo and redo, change `u_Tint` in the shader section, save and open the scene again.
- [ ] Prefabs: change a field of an instance, add a component and a child; the marks for overrides, then save and open again.
- [ ] A second computer over a real line: connect over ssh (the editor needs frontend #130 or later), then Remote Play. Note the delay
  and how the picture holds up.
- [ ] A host with Emscripten: build a web game there and open it through the editor's ssh connection (frontend #105).
- [ ] On Windows, who may read the TLS key file and a tokens file: only on Linux and macOS does the host restrict the key it makes
  and check the tokens file.
- [ ] `samples/features-445` on a Mac, an iPhone or iPad and a real Android device: 14/14, and the pictures look right.
  With `ConstantPhysicalSize`, a canvas set to 1 inch measures about an inch.

## 5. Plugins on devices (#627, #614), when you have a real SDK

CI builds and runs test libraries on the Android emulator and in the iOS simulator's player. No ad or purchase SDK was used.

- [ ] A game with a real Android SDK (for example AdMob with its test ids) on a phone: the ad shows, `closed` arrives in Lua after it.
- [ ] The same on an iPhone with the SDK's `.xcframework`, signed with your own account.

## 6. The profiler on phones (#644), about 20 minutes

`docs/profiler.html#web-mobile` has the commands. The game needs `"build": {"profiler": true}`; `samples/profiler` will do.

- [ ] Android phone: start it with `--es n2.profile`, `adb pull` the file, `n2build profile report` names `Radar.lua OnUpdate`. The GPU
  has times, as one scope `Scene` on an Arm or Qualcomm GPU.
- [ ] iPhone or iPad, signed for development: the launch arguments in the Xcode scheme, the file out of the app's container. The
  `devicectl` commands on the page were written from Apple's documentation and never run.
- [ ] Safari on a Mac and on an iPhone: `?profile=--frames+300` downloads the file. The page says how the browser rounds its clock.

## 7. Large fonts on a phone (#654), about 15 minutes

A project with a Japanese font and about 2,000 kanji in its `.meta`'s `extraChars` (`docs/text.html#stored-atlases`), packaged twice: as
it is, and with `"build": {"fontAtlases": false}`. The log has a line for each font: `Font ...: N glyphs, atlas from the package in X ms`,
or `atlas drawn in X ms`.

- [ ] Android phone: both times, from `adb logcat`. The goal is well under a second with the stored atlas.
- [ ] Safari on an iPhone: the game starts and the text is right; how long the start takes with and without the atlas (a web release
  build doesn't print the line).

## 8. Arabic and Persian on devices (#656), about 10 minutes

A project with an Arabic font (Vazirmatn has Latin letters too) with `"charset": "arabic"` in its `.meta`, and a few sentences with
numbers, a Latin word and brackets (`docs/text.html#arabic`).

- [ ] Android phone and iPhone: letters joined, lines from the right, numbers and Latin from the left. Best read by someone who knows
  the language.
- [ ] Safari: the same.

## The gamepad script

```lua
-- Logs every gamepad with its name and type, and each button and axis of all four.
-- South: a short rumble. East: the heavy motor. North: rumble until West.
local Pads = {}
Pads.__index = Pads
local buttons = { "South", "East", "West", "North", "LeftBumper", "RightBumper", "Back", "Start", "LeftThumb", "RightThumb",
    "DpadUp", "DpadRight", "DpadDown", "DpadLeft" }
local axes = { "LeftX", "LeftY", "RightX", "RightY", "LeftTrigger", "RightTrigger" }

function Pads:OnAttach()
    self.pads, self.last, self.list = {}, {}, ""
    for id = 0, 3 do
        local actions = {}
        for _, b in ipairs(buttons) do actions[b] = { { type = "GamepadButton", button = b, gamepadId = id } } end
        for _, a in ipairs(axes) do actions[a] = { { type = "GamepadAxis", axis = a, gamepadId = id } } end
        self.pads[id] = Input.CreateActionMap("Pad" .. id, actions)
        Input.LoadActionMap("Pad" .. id)
    end
end

function Pads:OnUpdate()
    local list = {}
    for _, g in ipairs(Input.GetConnectedGamepads()) do list[#list + 1] = g.id .. ": " .. g.name .. " (" .. g.type .. ")" end
    local text = #list == 0 and "none" or table.concat(list, ", ")
    if text ~= self.list then self.list = text; Debug.Log("gamepads: " .. text) end
    for id = 0, 3 do
        local pad = self.pads[id]
        for _, b in ipairs(buttons) do
            local key, down = id .. " " .. b, pad[b]:GetBoolValue()
            if down ~= (self.last[key] or false) then
                self.last[key] = down
                Debug.Log(key .. (down and " down" or " up"))
                if down and b == "South" then Debug.Log("rumble " .. tostring(Input.SetGamepadRumble(0.5, 1, 0.3, id))) end
                if down and b == "East" then Input.SetGamepadRumble(1, 0, 0.5, id) end
                if down and b == "North" then Input.SetGamepadRumble(1, 1, nil, id) end
                if down and b == "West" then Input.StopGamepadRumble(id) end
            end
        end
        for _, a in ipairs(axes) do
            local key, value = id .. " " .. a, math.floor(pad[a]:GetFloatValue() * 10 + 0.5) / 10
            if value ~= (self.last[key] or 0) then self.last[key] = value; Debug.Log(key .. " " .. value) end
        end
    end
end

return Pads
```
