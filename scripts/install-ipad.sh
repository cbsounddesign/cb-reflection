#!/bin/sh
# Build CB Reflection 2 for a connected iPad and install it (app + AUv3 extension).
#   scripts/install-ipad.sh <Apple development team id>
# Needs Xcode, CMake and a development team that may sign for the bundle id in plugin/CMakeLists.txt.
set -eu
TEAM="${1:?usage: scripts/install-ipad.sh <development team id>}"
cd "$(dirname "$0")/.."
cmake -S . -B build/ios -G Xcode -DCMAKE_SYSTEM_NAME=iOS -DCMAKE_OSX_DEPLOYMENT_TARGET=15.0 -DCBR2_BUILD_TESTS=OFF \
      -DCMAKE_XCODE_ATTRIBUTE_DEVELOPMENT_TEAM="$TEAM" -DCMAKE_XCODE_ATTRIBUTE_CODE_SIGN_STYLE=Automatic
cmake --build build/ios --config Release --target CBReflection_Standalone -- -allowProvisioningUpdates
APP="$(find build/ios -name 'CB Reflection 2.app' -path '*Release-iphoneos*' | head -1)"
[ -n "$APP" ] || { echo "The app was not built." >&2; exit 1; }
DEVICE="$(xcrun devicectl list devices 2>/dev/null | awk '/iPad/ && /connected|available/ { for (i = 1; i <= NF; ++i) if ($i ~ /^[0-9A-F-]{25,}$/) { print $i; exit } }')"
[ -n "$DEVICE" ] || { echo "No connected iPad found. Built: $APP" >&2; exit 1; }
xcrun devicectl device install app --device "$DEVICE" "$APP"
echo "Installed on $DEVICE."
