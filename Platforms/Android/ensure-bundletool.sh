#!/usr/bin/env bash
set -euo pipefail
set +x

exec "$BASH" "$(dirname "$0")/with-android.sh" bundletool printenv LEVYE_ANDROID_BUNDLETOOL
