#!/usr/bin/env bash
# A gamepad on Android without one (issue #606; docs/android.html#gamepads): Android's `hid` command makes the kernel see a USB
# gamepad with Microsoft's vendor number, and the game (tests/projects/android_gamepad) must log it with its slot, name and
# type, what is pressed on it, and that it went. Its buttons, hat, sticks and triggers arrive as a real one's do; it has no
# motor, so rumble is not checked.
#
#   scripts/android-gamepad-check.sh [app id]
#
# The game must be installed. Needs adb on PATH and one running device or emulator.
set -euo pipefail

app="${1:-com.n2engine.gamepad}"
# A gamepad: 16 buttons, a hat (0 is up, clockwise; 8 is let go), two sticks (X, Y, Z, Rz) and two triggers (brake, accelerator)
descriptor="5,1,9,5,161,1, 5,9,25,1,41,16,21,0,37,1,117,1,149,16,129,2, 5,1,9,57,21,0,37,7,53,0,70,59,1,101,20,117,4,149,1,129,66,
  101,0,69,0,117,4,149,1,129,3, 9,48,9,49,9,50,9,53,21,129,37,127,117,8,149,4,129,2, 5,2,9,197,9,196,21,0,38,255,0,117,8,149,2,129,2, 192"
report() { echo "{\"id\":1,\"command\":\"report\",\"report\":[$1]}"; echo '{"id":1,"command":"delay","duration":400}'; }
events="$(mktemp)"
{
  echo "{\"id\":1,\"command\":\"register\",\"name\":\"N2 Test Pad\",\"vid\":1118,\"pid\":1,\"bus\":\"usb\",\"descriptor\":[$descriptor]}"
  echo '{"id":1,"command":"delay","duration":4000}'
  report "0,0,8,0,0,0,0,0,0"
  report "1,0,8,0,0,0,0,0,0"     # South
  report "0,0,8,0,0,0,0,0,0"
  report "16,0,8,0,0,0,0,0,0"    # North
  report "0,0,6,0,0,0,0,0,0"     # the hat to the left
  report "0,0,8,0,0,127,0,0,0"   # the right stick to the right
  report "0,0,8,0,0,0,0,0,255"   # the right trigger
  report "0,0,8,0,0,0,0,0,0"
} > "$events"

adb shell am force-stop "$app"
adb logcat -c
adb shell am start -W -n "$app/com.n2engine.player.N2Activity" > /dev/null
said() { adb logcat -d -v brief | grep -qF -- "android_gamepad: $1"; }
await() {
  for _ in $(seq 1 "$2"); do
    if said "$1"; then return 0; fi
    sleep 1
  done
  echo "::error::The game did not log 'android_gamepad: $1'"
  adb logcat -d -v brief | grep -E "N2Engine|InputReader|EventHub|InputDevice" | tail -40 || true
  exit 1
}
await "ready" 60
if said "gamepads:"; then
  echo "::error::The game sees a gamepad where there is none"
  adb logcat -d -v brief | grep -F "android_gamepad:"
  exit 1
fi
# The command ends with its input, and the gamepad with it
adb shell hid - < "$events"
await "gamepads: 0 N2 Test Pad xbox" 10
for what in "South" "rumble" "North on the one used last" "DpadLeft" "RightX" "RightTrigger" "gamepads: none"; do
  await "$what" 10
done
adb logcat -d -v brief | grep -F "android_gamepad:"
adb shell am force-stop "$app"
echo "The gamepad was found, read and let go"
