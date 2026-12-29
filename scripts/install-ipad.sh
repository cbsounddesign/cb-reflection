#!/bin/sh
# Build CB Reflection 2 for a connected iPad and install it (app + AUv3 extension).
#   scripts/install-ipad.sh <Apple development team id> [device identifier]
# Without an identifier the only reachable iPad is used; with several, choose one from the printed list.
# Needs Xcode, CMake and a development team that may sign for the bundle id in plugin/CMakeLists.txt.
set -eu
TEAM="${1:?usage: scripts/install-ipad.sh <development team id>}"
cd "$(dirname "$0")/.."
cmake -S . -B build/ios -G Xcode -DCMAKE_SYSTEM_NAME=iOS -DCMAKE_OSX_DEPLOYMENT_TARGET=15.0 -DCBR2_BUILD_TESTS=OFF \
      -DCMAKE_XCODE_ATTRIBUTE_DEVELOPMENT_TEAM="$TEAM" -DCMAKE_XCODE_ATTRIBUTE_CODE_SIGN_STYLE=Automatic
cmake --build build/ios --config Release --target CBReflection_Standalone -- -allowProvisioningUpdates
APP="$(find build/ios/plugin/CBReflection_artefacts -type d -name 'CB Reflection 2.app' -path '*Release*' -prune | head -1)"
[ -n "$APP" ] || { echo "The app was not built." >&2; exit 1; }
DEVICE="${2:-}"
if [ -z "$DEVICE" ]; then
  # Real, reachable iPads only: simulators are listed as "simulated", absent devices as "unavailable".
  # The identifier is a UDID (8-16 hex digits) or, with older Xcode versions, a UUID.
  FOUND="$(xcrun devicectl list devices 2>/dev/null | awk '/iPad/ && !/unavailable/ && !/simulated/ && /connected|available/ { for (i = 1; i <= NF; ++i) if ((length($i) == 25 || length($i) == 36) && $i ~ /^[0-9A-Fa-f-]+$/) { print $i; break } }')"
  COUNT="$(printf '%s' "$FOUND" | grep -c . || true)"
  [ "$COUNT" -gt 0 ] || { echo "No reachable iPad found. Built: $APP" >&2; exit 1; }
  [ "$COUNT" -eq 1 ] || { echo "Several iPads are reachable, pass one identifier as second argument:" >&2; echo "$FOUND" >&2; exit 1; }
  DEVICE="$FOUND"
fi
xcrun devicectl device install app --device "$DEVICE" "$APP"
echo "Installed on $DEVICE."
