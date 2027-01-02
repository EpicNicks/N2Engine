#!/usr/bin/env bash
# Runs games on an emulator whose memory pages are 16 KB (docs/android.html#ci-16kb), with Android's compatibility mode for
# libraries laid out for 4 KB turned off: it would hide the fault this looks for.
#
#   scripts/android-16kb-check.sh <package folder> <text the game must log> [<package folder> <text>]...
#
# Needs adb on PATH and one running emulator with a google_apis_ps16k image, which lets adb be root.
set -euo pipefail

test $# -ge 2 || { echo "usage: android-16kb-check.sh <package folder> <text> [<package folder> <text>]..."; exit 2; }
smoke="$(dirname "$0")/android-emulator-smoke.sh"
adb wait-for-device
# An emulator that has just booted may drop the connection ("unable to connect for root: closed")
for attempt in 1 2 3 4 5; do
  if adb root; then break; fi
  if [ "$attempt" = 5 ]; then echo "::error::adb could not become root in 5 attempts"; exit 1; fi
  sleep 3
  adb wait-for-device
done
sleep 3
adb wait-for-device
size="$(adb shell getconf PAGE_SIZE | tr -d '\r')"
test "$size" = 16384 || { echo "::error::The emulator's pages are $size bytes, not 16384"; exit 1; }
adb shell setprop bionic.linker.16kb.app_compat.enabled false
adb shell setprop pm.16kb.app_compat.disabled true
echo "pages of $size bytes; compatibility mode: linker $(adb shell getprop bionic.linker.16kb.app_compat.enabled), disabled for packages $(adb shell getprop pm.16kb.app_compat.disabled)"
while [ $# -ge 2 ]; do
  if ! bash "$smoke" "$1" 90 "$2"; then
    # Just after the start of the emulator its audio service may not know an app yet that was installed a moment ago, and
    # refuses it a sound output. Only that, by its own message, is tried again, and once
    log="$(adb logcat -d -v brief)"
    grep -q "N2Engine.*Failed to create OpenAL context" <<< "$log" && grep -q "audioserver.*uid not found" <<< "$log" || exit 1
    echo "The audio service did not know the app yet (the error above): once more in 20 seconds"
    sleep 20
    bash "$smoke" "$1" 90 "$2"
  fi
  shift 2
done
