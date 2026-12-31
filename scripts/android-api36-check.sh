#!/usr/bin/env bash
# What Android 16 (API 36) changes for an app that targets it (docs/android.html#ci-api36): the game must turn with the
# device, get Back twice as Escape and keep running, and come back from the background in the same process. Then, on a
# screen as wide as a tablet's, a game that allows one landscape direction must still get a landscape window: Android gives
# apps that are not games the whole screen in any shape. The display itself does not turn for either.
#
#   scripts/android-api36-check.sh <package folder of tests/projects/android_window> <that of tests/projects/android_gamepad>
#
# Needs adb on PATH and one running emulator of API 36 or newer. Changes the emulator's rotation and density settings and
# sets them back.
set -euo pipefail

window="${1:?usage: android-api36-check.sh <android_window package> <android_gamepad package>}"
locked="${2:?usage: android-api36-check.sh <android_window package> <android_gamepad package>}"
app=com.n2engine.window
activity=com.n2engine.player.N2Activity

# A fault is noted with what the device says, and the steps after it still run: one run of CI shows them all
failures=0
fail() {
  failures=$((failures + 1))
  echo "::error::$1"
  echo "-- rotation settings: lock $(adb shell settings get system accelerometer_rotation), user $(adb shell settings get system user_rotation)"
  adb shell dumpsys window displays | grep -E "cur=|mRotation=|mUserRotation|mLastOrientation=|mCurrentFocus|mFocusedApp" | head -20 || true
  adb shell dumpsys window windows | grep -F -A 30 "$app/" | grep -E "Window #|Requested w=|Frames|frame=|mGlobalConfig|mFullConfiguration" | head -12 || true
  adb logcat -d -v brief | grep -E "N2Engine|AndroidRuntime|DEBUG|OnBackInvoked|ActivityTaskManager" | tail -40 || true
}
count() { adb logcat -d -v brief | grep -cF -- "$1" || true; }
# await <text> <times> <seconds>: the log holds the text that many times
await() {
  for _ in $(seq 1 "$3"); do
    if [ "$(count "$1")" -ge "$2" ]; then return 0; fi
    sleep 1
  done
  fail "The game did not log '$1' $2 time(s)"
}
display() { adb shell dumpsys window displays | grep -oE 'cur=[0-9]+x[0-9]+' | head -1 | cut -d= -f2; }
# turn <user rotation> <landscape|portrait>: turns the display itself, which is not yet the game following it
turn() {
  adb shell wm user-rotation lock "$1"
  local now=
  for _ in $(seq 1 20); do
    now="$(display)"
    if [ "$2" = landscape ] && [ "${now%x*}" -gt "${now#*x}" ]; then echo "the display is $now"; return 0; fi
    if [ "$2" = portrait ] && [ "${now%x*}" -lt "${now#*x}" ]; then echo "the display is $now"; return 0; fi
    sleep 1
  done
  fail "The emulator did not turn its display to $2 ($now)"
}
restore() {
  adb shell wm density reset || true
  adb shell settings put system user_rotation 0 || true
}
trap restore EXIT

adb wait-for-device
for _ in $(seq 1 60); do
  if adb shell pm path android > /dev/null 2>&1; then break; fi
  sleep 2
done
sdk="$(adb shell getprop ro.build.version.sdk | tr -d '\r')"
test "$sdk" -ge 36 || { echo "::error::This device has API $sdk; the check needs 36"; exit 1; }
adb shell settings put secure immersive_mode_confirmations confirmed
adb shell settings put system accelerometer_rotation 0
adb shell settings put system user_rotation 0
adb install -r "$window"/*.apk
adb install -r "$locked"/*.apk
adb shell dumpsys package "$app" | grep -F "targetSdk=36" || fail "The app does not target API 36"

echo "== start and turn"
adb logcat -c
adb shell am start -W -n "$app/$activity"
await "android_window: portrait" 1 90
turn 1 landscape
await "android_window: landscape" 1 20
turn 0 portrait
await "android_window: portrait" 2 20
pid="$(adb shell pidof "$app" | tr -d '\r' || true)"

echo "== Back"
for n in 1 2; do
  adb shell input keyevent KEYCODE_BACK
  await "android_window: back $n" 1 10
done
sleep 2
test "$(adb shell pidof "$app" | tr -d '\r' || true)" = "$pid" || fail "Back ended the game"
adb shell dumpsys activity activities | grep "ResumedActivity" | grep -F "$app" || fail "Back left the game"
test "$(count "android_window: back 3")" = 0 || fail "One Back reached the game twice"
adb logcat -d -v brief | grep -F "android_window:" || true

echo "== the background and back"
bash "$(dirname "$0")/android-resume-check.sh" "$app" || fail "The game did not come back from the background"
adb shell am force-stop "$app"

echo "== one landscape direction on a large screen"
size="$(adb shell wm size | tr -d '\r' | grep -oE '[0-9]+x[0-9]+' | tail -1)"
narrow=$(( ${size%x*} < ${size#*x} ? ${size%x*} : ${size#*x} ))
# 640 dp on the narrow side: a large screen starts at 600, and wm refuses a density below 72 (this one is 320 pixels wide)
adb shell wm density $(( narrow * 160 / 640 ))
sleep 5
adb logcat -c
app=com.n2engine.gamepad
adb shell am start -W -n "$app/$activity"
await "android_gamepad: ready" 1 90
# The game's window as it last logged it, once it has settled
window_of_game() {
  sleep 5
  adb logcat -d -v brief | grep -oE "android_gamepad: window [0-9]+x[0-9]+" | tail -1 | grep -oE "[0-9]+x[0-9]+" || true
}
held="$(window_of_game)"
echo "the display is $(display), the game's window $held"
test "${held%x*}" -gt "${held#*x}" || fail "A landscape game got a window of $held on a large screen held upright"
turn 1 landscape
turned="$(window_of_game)"
echo "the game's window is $turned"
test "$turned" = "$(display)" || fail "A landscape game does not fill a large screen that was turned ($turned)"
adb shell am force-stop "$app"
test "$failures" = 0 || { echo "::error::$failures fault(s), see above"; exit 1; }
echo "The game turns, gets Back, resumes and keeps its orientation on API $sdk"
