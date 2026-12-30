#!/usr/bin/env bash
# Compiles the made-up SDKs of tests/projects/ios_sdk for the arm64 simulator: DemoAds.xcframework (dynamic) and
# DemoStats.xcframework (static, with Swift and a bundle in it).
#   scripts/ios-demo-sdks.sh <copy of the project> <folder for them, which has none yet>
# Needs Xcode.
set -euo pipefail
project="$(cd "${1:?usage: ios-demo-sdks.sh <project> <folder>}" && pwd)"
mkdir -p "${2:?usage: ios-demo-sdks.sh <project> <folder>}"
out="$(cd "$2" && pwd)"
target=arm64-apple-ios16.3-simulator
sdk="$(xcrun --sdk iphonesimulator --show-sdk-path)"
work="$(mktemp -d)"

framework() { # name: the folder with its headers and Info.plist, for the binary to be added
  mkdir -p "$work/$1.framework/Headers"
  cp "$project/sdk/$1/$1.h" "$work/$1.framework/Headers/"
  cat > "$work/$1.framework/Info.plist" <<PLIST
<?xml version="1.0" encoding="UTF-8"?>
<plist version="1.0"><dict><key>CFBundleExecutable</key><string>$1</string><key>CFBundleIdentifier</key><string>com.example.$1</string><key>CFBundleName</key><string>$1</string><key>CFBundlePackageType</key><string>FMWK</string><key>CFBundleShortVersionString</key><string>1.0</string><key>CFBundleVersion</key><string>1</string><key>MinimumOSVersion</key><string>16.3</string></dict></plist>
PLIST
}

framework DemoAds
xcrun clang -target "$target" -isysroot "$sdk" -fobjc-arc -dynamiclib -install_name @rpath/DemoAds.framework/DemoAds \
  -framework UIKit -framework Foundation -o "$work/DemoAds.framework/DemoAds" "$project/sdk/DemoAds/DemoAds.m"

framework DemoStats
xcrun swiftc -target "$target" -sdk "$sdk" -module-name DemoStats -parse-as-library -emit-object -o "$work/Stats.o" "$project/sdk/DemoStats/Stats.swift"
xcrun clang -target "$target" -isysroot "$sdk" -fobjc-arc -c -o "$work/Category.o" "$project/sdk/DemoStats/Category.m"
xcrun libtool -static -o "$work/DemoStats.framework/DemoStats" "$work/Stats.o" "$work/Category.o"
mkdir "$work/DemoStats.framework/DemoStats.bundle"
echo "a resource of the static SDK" > "$work/DemoStats.framework/DemoStats.bundle/stats.txt"

for name in DemoAds DemoStats; do
  xcodebuild -create-xcframework -framework "$work/$name.framework" -output "$out/$name.xcframework"
done
