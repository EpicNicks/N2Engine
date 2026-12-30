# Hands-on checklist: what only a person with the hardware can check (December 2026)

For issues #606 (gamepads), #422 (web player) and #149 (editor against a live host). Everything a script could check was run first;
the results are in a comment on each issue. This list is what is left. It replaces the open boxes of
`user-verification-checklist.md` and `live-host-verification-149.md` for these three issues; those files keep the details.

Report per line: pass, fail or not tried, with the device, system and browser. File an issue for each failure.

## 1. Gamepads on a PC (#606), about 30 minutes

Use a Windows build of a project that shows `Input.GetConnectedGamepads()` (name and type) and calls `Input.SetGamepadRumble`.
`tests/projects/android_gamepad` does both and writes to the log; press South (the lower face button) for a rumble.

For each of an Xbox pad, a DualShock 4 or DualSense and a Switch Pro Controller, over USB and then over Bluetooth:

- [ ] Its name and type (`xbox`, `playstation`, `switch`).
- [ ] The face buttons by position: South is the lowest one on every pad (A, Cross, and B on the Switch Pro).
- [ ] The sticks, the D-pad and the triggers. The Switch Pro's triggers are only on or off.
- [ ] Rumble: it shakes this pad and no other, with two pads connected as well.

Then, with any pad:

- [ ] Unplug it while a button is held: the game lets go of the button. Plug it in again: it has its number back.
- [ ] Under Steam Input: which type it reports (Steam usually shows every pad as an Xbox one; that is expected).

## 2. Gamepads on phones (#606), about 20 minutes

CI plugs a virtual pad into an Android emulator. No real pad and no iPhone has been tried.

- [ ] Android phone, pad over Bluetooth and over USB: name, type, face buttons by position, D-pad, both sticks, both triggers from a
  light touch to fully pressed, rumble.
- [ ] iPhone or iPad with an Xbox, PlayStation or Switch pad: the same. **On the Nintendo pad check South and East**: whether iOS
  reports its buttons by position or by letter could not be settled without one.
- [ ] Go to the home screen while the pad rumbles: it stops, and stays off when you come back.
- [ ] A pad without a motor: `SetGamepadRumble` returns false, and the phone itself does not vibrate.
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
- [ ] `samples/features-445`: the wave moves smoothly; a gamepad and a finger move the selection.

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
- [ ] On Windows, who may read the TLS key file and a tokens file: the host checks this only on Linux and macOS.
- [ ] `samples/features-445` on a Mac, an iPhone or iPad and a real Android device: 14/14, and the pictures look right.
  With `ConstantPhysicalSize`, a canvas set to 1 inch measures about an inch.

## 5. Plugins on devices (#627, #614), when you have a real SDK

CI builds and runs test libraries on the Android emulator and in the iOS simulator's player. No ad or purchase SDK was used.

- [ ] A game with a real Android SDK (for example AdMob with its test ids) on a phone: the ad shows, `closed` arrives in Lua after it.
- [ ] The same on an iPhone with the SDK's `.xcframework`, signed with your own account.
