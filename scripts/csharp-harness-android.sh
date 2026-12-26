#!/usr/bin/env bash
# Runs the tests of plugins/csharp (docs/testing.html#csharp-plugin) on Android: copies the harness and the plugin that were
# built with the NDK's toolchain to the one running device or emulator, and runs them there without an app.
#
#   scripts/csharp-harness-android.sh <build folder of tests/csharp-plugin>
set -euo pipefail

build="${1:?usage: csharp-harness-android.sh <build folder>}"
folder=/data/local/tmp/n2-csharp-harness
adb wait-for-device
adb shell rm -rf "$folder"
adb shell mkdir -p "$folder"
adb push "$build/csharp_harness" "$build/plugin/libn2cstest.so" "$folder/"
adb shell chmod 755 "$folder/csharp_harness"
for mode in "" refused; do
  # adb gives back the exit code of what ran
  adb shell "cd $folder && ./csharp_harness ./libn2cstest.so $mode" | tee harness-android.txt
  grep -Eq "^(C# plugin|refused): ok" harness-android.txt
done
adb shell rm -rf "$folder"
