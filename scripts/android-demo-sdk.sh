#!/usr/bin/env bash
# Compiles the made-up SDK of tests/projects/android_sdk into <project>/plugins/n2-ads/libs/demosdk.aar.
#   scripts/android-demo-sdk.sh <copy of the project>
# Needs a JDK on PATH and ANDROID_HOME with a platform.
set -euo pipefail
project="$(cd "${1:?usage: android-demo-sdk.sh <project>}" && pwd)"
platform="$ANDROID_HOME/platforms/$(ls "$ANDROID_HOME/platforms" | grep -E '^android-[0-9]+$' | sort -V | tail -1)/android.jar"
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT
mkdir -p "$work/classes" "$work/aar" "$project/plugins/n2-ads/libs"
javac --release 11 -classpath "$platform" -d "$work/classes" "$project"/sdk/java/com/example/demosdk/*.java
jar cf "$work/aar/classes.jar" -C "$work/classes" .
cp "$project/sdk/AndroidManifest.xml" "$work/aar/"
jar cfM "$project/plugins/n2-ads/libs/demosdk.aar" -C "$work/aar" .
