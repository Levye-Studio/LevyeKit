#!/usr/bin/env bash
set -eo pipefail

source "$(dirname "$0")/toolchain-versions.sh"
adb="$LEVYE_ANDROID_ADB"
apk="$1"
package="$2"

# Query each authorized, online device before selecting one. ANDROID_SERIAL
# keeps its usual meaning for callers with more than one connected device.
devices="$("$adb" devices | tr -d '\r')" || {
  echo '[Levye] adb could not enumerate devices. Check the adb server and USB connection.' >&2
  exit 2
}
compatible=()
while read -r serial state _; do
  [[ "$state" == device && ( -z "${ANDROID_SERIAL:-}" || "$serial" == "$ANDROID_SERIAL" ) ]] ||
    continue
  api="$("$adb" -s "$serial" shell getprop ro.build.version.sdk | tr -d '\r')" || continue
  abis="$("$adb" -s "$serial" shell getprop ro.product.cpu.abilist | tr -d '\r')" || continue
  if [[ "$api" =~ ^[0-9]+$ && "$api" -ge "$android_min_api" && ",$abis," == *,arm64-v8a,* ]]; then
    compatible+=("$serial")
  fi
done <<< "$devices"

if [[ ${#compatible[@]} -eq 0 ]]; then
  printf '[Levye] Connect an ARM64 device with Android API %s or later, enable USB debugging and authorize this computer, or start a compatible emulator.\n' "$android_min_api" >&2
  if [[ -n "${ANDROID_SERIAL:-}" ]]; then
    printf '[Levye] ANDROID_SERIAL selects %s. Check the serial or unset it to select another device.\n' "$ANDROID_SERIAL" >&2
  fi
  printf '%s\n' "$devices" >&2
  exe=''
  case "$(uname -s)" in MINGW*|MSYS*|CYGWIN*) exe=.exe ;; esac
  for emulator in "${ANDROID_HOME:-}/emulator/emulator$exe" "${ANDROID_SDK_ROOT:-}/emulator/emulator$exe" \
      "$(dirname "$(dirname "$adb")")/emulator/emulator$exe" "$(command -v "emulator$exe" || true)"; do
    if [[ -x "$emulator" ]]; then
      avds="$("$emulator" -list-avds 2>/dev/null)" || continue
      if [[ -n "$avds" ]]; then
        printf '[Levye] Available virtual devices (start one with emulator -avd NAME):\n%s\n' "$avds" >&2
        break
      fi
    fi
  done
  exit 2
fi

if [[ ${#compatible[@]} -gt 1 ]]; then
  printf '[Levye] Set ANDROID_SERIAL to one of the compatible devices: %s\n' "${compatible[*]}" >&2
  exit 2
fi

device="${compatible[0]}"
if ! "$adb" -s "$device" install -r "$apk"; then
  printf '[Levye] Android install failed on %s. Check adb output and the device connection.\n' "$device" >&2
  exit 2
fi
MSYS2_ARG_CONV_EXCL='*' "$adb" -s "$device" shell am start -n "$package/android.app.NativeActivity"
