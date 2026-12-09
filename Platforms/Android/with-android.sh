#!/usr/bin/env bash
set -eo pipefail
set +x

script_dir="$(cd "$(dirname "$0")" && pwd -P)"
source "$script_dir/toolchain-versions.sh"

log() { printf '[Levye] %s\n' "$*" >&2; }
fail() { log "$*"; exit 2; }

mode="$1"
shift
install=false
if [[ "$mode" == install ]]; then
  install=true
  mode="$1"
  shift
fi

need_java=false need_sdk=false need_adb=false need_bundletool=false
case "$mode" in
  apk) need_java=true; need_sdk=true; need_adb=true ;;
  aab|all) need_java=true; need_sdk=true; need_adb=true; need_bundletool=true ;;
  java) need_java=true ;;
  adb) need_adb=true ;;
  bundletool) need_java=true; need_bundletool=true ;;
  *) fail "Unknown Android toolchain mode: $mode" ;;
esac

host="$(uname -s)"
arch="$(uname -m)"
exe=''
case "$host" in MINGW*|MSYS*|CYGWIN*) exe=.exe ;; esac

# Preserve the native shell through CMake's provisioning subprocess and nested scripts.
if [[ -n "$exe" ]]; then
  export LEVYE_NATIVE_BASH="$(cygpath -am "$BASH")"
  export PATH="$(dirname "$BASH"):$PATH"
fi

absolute_path() {
  if [[ -n "$exe" ]]; then
    cygpath -am "$1"
  elif [[ "$1" = /* ]]; then
    printf '%s\n' "$1"
  else
    printf '%s/%s\n' "$PWD" "$1"
  fi
}

command -v cmake >/dev/null || fail 'Install CMake to resolve the Android toolchain.'
if "$need_sdk"; then
  command -v ninja >/dev/null || fail 'Install Ninja to build Android packages.'
fi
cache="$(cmake -P "$script_dir/toolchain-cache.cmake" | tr -d '\r')" ||
  fail 'Cannot resolve the Android toolchain cache. Check CMake and LEVYE_DEPENDENCY_CACHE.'
managed_sdk="$cache/sdk"
managed_java="$cache/jdk/java-$android_java_major"
managed_bundletool="$cache/bundletool/bundletool-$android_bundletool_version.jar"
legacy_bundletool="${HOME:-}/.levye/tools/android/bundletool.jar"
platform_package="platforms;android-$android_platform_api"
build_tools_package="build-tools;$android_build_tools_version"
ndk_package="ndk;$android_ndk_version"

sdk_roots=()
for root in "${ANDROID_HOME:-}" "${ANDROID_SDK_ROOT:-}"; do
  if [[ -d "$root" ]]; then sdk_roots+=("$(absolute_path "$root")"); fi
done
# A tool on PATH can identify a manually installed SDK root, including when
# Homebrew or another package manager exposes the tool through a symbolic link.
for tool in "adb$exe" sdkmanager sdkmanager.bat; do
  location="$(command -v "$tool" || true)"
  [[ -n "$location" ]] || continue
  for ((links = 0; links < 16; ++links)); do
    [[ -L "$location" ]] || break
    target="$(readlink "$location")" || break
    if [[ "$target" = /* || "$target" = [A-Za-z]:* ]]; then
      location="$target"
    else
      location="$(dirname "$location")/$target"
    fi
  done
  case "$location" in
    */platform-tools/*) sdk_roots+=("$(absolute_path "${location%/platform-tools/*}")") ;;
    */cmdline-tools/*) sdk_roots+=("$(absolute_path "${location%/cmdline-tools/*}")") ;;
  esac
done
case "$host" in
  Darwin) default_sdk="${HOME:-}/Library/Android/sdk" ;;
  Linux) default_sdk="${HOME:-}/Android/Sdk" ;;
  *) default_sdk="${LOCALAPPDATA:-}/Android/Sdk" ;;
esac
if [[ -d "$default_sdk" ]]; then sdk_roots+=("$(absolute_path "$default_sdk")"); fi

checksum_matches() {
  local digest
  [[ -s "$1" ]] || return 1
  digest="$(cmake -E sha256sum "$1")" || return 1
  [[ "${digest%% *}" == "$2" ]]
}

jdk_works() {
  local root="$1" version
  [[ -n "$root" && -x "$root/bin/java$exe" && -x "$root/bin/javac$exe" &&
     -x "$root/bin/keytool$exe" && -x "$root/bin/jarsigner$exe" ]] || return 1
  version="$("$root/bin/javac$exe" -version 2>&1)" || return 1
  [[ "$version" =~ (^|[[:space:]])javac[[:space:]]+([0-9]+)([.+-]|$) ]] &&
    (( BASH_REMATCH[2] >= android_java_major )) &&
    "$root/bin/java$exe" -version >/dev/null 2>&1
}

property() {
  local actual
  [[ -s "$1" ]] || return 1
  actual="$(awk -F= -v "key=$2" '
    { name=$1; gsub(/[[:space:]]/, "", name) }
    name == key { value=$2; gsub(/[[:space:]]/, "", value); print value; exit }
  ' "$1")"
  [[ "$actual" == "$3" ]]
}

jar_works() {
  [[ -n "$java_home" && -s "$1" ]] &&
    "$BASH" "$script_dir/archive.sh" "$java_home/bin/java$exe" validate "$1" >/dev/null 2>&1
}

platform_works() {
  property "$1/source.properties" AndroidVersion.ApiLevel "$android_platform_api" &&
    jar_works "$1/android.jar"
}


build_tools_work() {
  local directory="$1"

  [[ -n "$directory" && -d "$directory" ]] &&
    property "$directory/source.properties" \
      Pkg.Revision "$android_build_tools_version" &&
    [[ -x "$directory/aapt2$exe" &&
       -x "$directory/zipalign$exe" &&
       -s "$directory/lib/apksigner.jar" ]] &&
    "$directory/aapt2$exe" version >/dev/null 2>&1 &&
    "$java_home/bin/java$exe" \
      -jar "$directory/lib/apksigner.jar" version >/dev/null 2>&1
}



ndk_works() {
  local prebuilt
  property "$1/source.properties" Pkg.Revision "$android_ndk_version" &&
    [[ -s "$1/build/cmake/android.toolchain.cmake" ]] || return 1
  for prebuilt in "$1"/toolchains/llvm/prebuilt/*; do
    if [[ -x "$prebuilt/bin/clang$exe" &&
          -s "$prebuilt/sysroot/usr/lib/aarch64-linux-android/$android_min_api/libc.so" ]] &&
        "$prebuilt/bin/clang$exe" --version >/dev/null 2>&1; then
      return 0
    fi
  done
  return 1
}

adb_works() {
  local output
  [[ -x "$1" ]] && output="$("$1" version 2>/dev/null)" &&
    [[ "$output" == 'Android Debug Bridge version '* ]]
}

resolve() {
  local root java_from_path='' adb_from_path='' candidate
  java_home='' sdk_root='' adb='' platform_jar='' build_tools='' ndk_root='' bundletool=''
  packages=()
  if "$need_adb"; then
    adb_from_path="$(command -v "adb$exe" || true)"
    for root in "${sdk_roots[@]}" "$managed_sdk"; do
      candidate="$root/platform-tools/adb$exe"
      if adb_works "$candidate"; then adb="$candidate"; break; fi
    done
    if [[ "$adb" == "$managed_sdk/"* || -z "$adb" ]]; then
      if adb_works "$adb_from_path"; then adb="$(absolute_path "$adb_from_path")"; fi
    fi
    if [[ -z "$adb" ]]; then packages+=(platform-tools); fi
  fi
  # An adb-only launch still needs a JDK if platform-tools must be installed.
  java_required="$need_java"
  if [[ ${#packages[@]} -gt 0 ]]; then java_required=true; fi
  if "$java_required"; then
    if command -v "java$exe" >/dev/null; then
      java_from_path="$("java$exe" -XshowSettings:properties -version 2>&1 |
        awk '/^[[:space:]]*java.home = / { sub(/^[^=]*= /, ""); sub(/\r$/, ""); print }' || true)"
    fi
    for candidate in "${JAVA_HOME:-}" "$java_from_path" "$managed_java"; do
      [[ -n "$candidate" ]] || continue
      candidate="$(absolute_path "$candidate")"
      if jdk_works "$candidate"; then java_home="$candidate"; break; fi
    done
  fi
  if "$need_sdk"; then
    # Keep the legacy custom platform JAR override, including renamed copies.
    if jar_works "${ANDROID_PLATFORM_JAR:-}"; then
      platform_jar="$(absolute_path "$ANDROID_PLATFORM_JAR")"
    fi
    if build_tools_work "${ANDROID_BUILD_TOOLS:-}"; then
      build_tools="$(absolute_path "$ANDROID_BUILD_TOOLS")"
    fi
    if ndk_works "${ANDROID_NDK_HOME:-}"; then
      ndk_root="$(absolute_path "$ANDROID_NDK_HOME")"
    fi
    for root in "${sdk_roots[@]}" "$managed_sdk"; do
      if [[ -z "$platform_jar" ]] && platform_works "$root/platforms/android-$android_platform_api"; then
        platform_jar="$root/platforms/android-$android_platform_api/android.jar"
      fi
      if [[ -z "$build_tools" ]] && build_tools_work "$root/build-tools/$android_build_tools_version"; then
        build_tools="$root/build-tools/$android_build_tools_version"
      fi
      if [[ -z "$ndk_root" ]] && ndk_works "$root/ndk/$android_ndk_version"; then
        ndk_root="$root/ndk/$android_ndk_version"
      fi
      # Prefer the root of a complete SDK. Mixed installations use explicit component paths.
      if [[ -z "$sdk_root" && "$platform_jar" == "$root/"* &&
            "$build_tools" == "$root/"* && "$ndk_root" == "$root/"* ]]; then
        sdk_root="$root"
      fi
    done
    if [[ -z "$platform_jar" ]]; then packages+=("$platform_package"); fi
    if [[ -z "$build_tools" ]]; then packages+=("$build_tools_package"); fi
    if [[ -z "$ndk_root" ]]; then packages+=("$ndk_package"); fi
  fi
  if "$need_bundletool"; then
    if [[ -n "${LEVYE_ANDROID_BUNDLETOOL:-}" && -n "$java_home" ]]; then
      jar_works "$LEVYE_ANDROID_BUNDLETOOL" ||
        fail "Invalid LEVYE_ANDROID_BUNDLETOOL JAR: $LEVYE_ANDROID_BUNDLETOOL"
      bundletool="$(absolute_path "$LEVYE_ANDROID_BUNDLETOOL")"
    else
      for candidate in "$managed_bundletool" "$legacy_bundletool"; do
        if checksum_matches "$candidate" "$android_bundletool_sha"; then bundletool="$candidate"; break; fi
      done
    fi
  fi
}

ready() {
  { ! "$java_required" || [[ -n "$java_home" ]]; } &&
    [[ ${#packages[@]} -eq 0 ]] &&
    { ! "$need_bundletool" || [[ -n "$bundletool" ]]; }
}

download() {
  local url="$1" file="$2"
  command -v curl >/dev/null || fail 'Install curl to download Android tools.'
  curl --fail --location --show-error --progress-bar --proto '=https' --proto-redir '=https' \
    --retry 2 --connect-timeout 15 --max-time 900 --output "$file" "$url" ||
    fail "Download failed: $url. Check the network connection and retry."
}

download_verified() {
  download "$1" "$2"
  checksum_matches "$2" "$3" || fail "SHA-256 mismatch for $1. Retry the download."
}

# Sources are staged on the same filesystem. Keep the previous invalid copy
# inside staging until the replacement has been renamed into place.
publish() {
  local source="$1" destination="$2" previous="$stage/previous"
  local parent="${2%/*}"
  local directory="$parent"
  while [[ "$directory" != "$cache" ]]; do
    [[ ! -L "$directory" ]] || fail "Managed cache path is a symbolic link: $directory"
    directory="${directory%/*}"
  done
  mkdir -p "$parent"
  if [[ -e "$destination" || -L "$destination" ]]; then
    mv "$destination" "$previous"
  fi
  if ! mv "$source" "$destination"; then
    if [[ -e "$previous" || -L "$previous" ]]; then mv "$previous" "$destination"; fi
    fail "Cannot install $destination."
  fi
  rm -rf "$previous"
}

install_java() {
  local os cpu extension filename url sha candidate asset_url
  command -v curl >/dev/null || fail 'Install curl to download Temurin.'
  case "$host" in
    Linux) os=linux; extension=tar.gz ;;
    Darwin) os=mac; extension=tar.gz ;;
    MINGW*|MSYS*|CYGWIN*) os=windows; extension=zip ;;
    *) fail "Temurin JDK provisioning is unavailable on $host." ;;
  esac
  case "$arch" in
    x86_64|amd64) cpu=x64 ;;
    arm64|aarch64) cpu=aarch64 ;;
    *) fail "Temurin JDK provisioning is unavailable on $arch." ;;
  esac
  # Adoptium redirects to the official GA release asset and its published checksum.
  url="https://api.adoptium.net/v3/binary/latest/$android_java_major/ga/$os/$cpu/jdk/hotspot/normal/eclipse"
  filename="$stage/jdk.$extension"
  log "Downloading Eclipse Temurin JDK $android_java_major..."
  asset_url="$(curl --fail --silent --show-error --head --proto '=https' \
    --connect-timeout 15 --max-time 60 --output /dev/null --write-out '%{redirect_url}' "$url")" ||
    fail 'Could not locate an official Temurin JDK for this host. Set JAVA_HOME to a compatible JDK.'
  [[ "$asset_url" == https://github.com/adoptium/temurin*-binaries/releases/download/* ]] ||
    fail 'Adoptium returned an unexpected release URL.'
  download "$asset_url.sha256.txt" "$stage/jdk.sha256"
  sha="$(awk 'NR == 1 {print $1}' "$stage/jdk.sha256")"
  [[ "$sha" =~ ^[0-9a-fA-F]{64}$ ]] || fail 'Invalid published Temurin checksum.'
  download_verified "$asset_url" "$filename" "$sha"
  log 'Extracting JDK...'
  mkdir "$stage/jdk"
  (cd "$stage/jdk" && cmake -E tar xf "$filename") || fail 'Cannot extract the JDK archive.'
  for candidate in "$stage"/jdk/* "$stage"/jdk/*/Contents/Home; do
    if jdk_works "$candidate"; then
      publish "$candidate" "$managed_java"
      java_home="$managed_java"
      return
    fi
  done
  fail 'The downloaded JDK failed validation.'
}

use_java() {
  export JAVA_HOME="$java_home"
  local bin="$java_home/bin"
  if [[ -n "$exe" ]]; then bin="$(cygpath -u "$bin")"; fi
  export PATH="$bin:$PATH"
}

sdkmanager_jar() {
  [[ -s "$1/lib/sdkmanager-classpath.jar" ]] || return 1
  printf '%s\n' "$1/lib/sdkmanager-classpath.jar"
}

install_cmdline_tools() {
  local os sha filename
  # Google publishes these host-specific SHA-256 values at developer.android.com/studio.
  case "$host:$arch" in
    Linux:x86_64) os=linux; sha=4e4c464f145a7512b57d088ac6c278c03c9eea610886b35a5e0804e74eedf583 ;;
    Darwin:x86_64) os=mac_x86_64; sha=c5a6378ab5cf7e0d5701921405115befff13e9ff7417fb588389338f8bd050f3 ;;
    Darwin:arm64) os=mac_arm64; sha=835b62a26162b229b441d1f6d4680383815a270809eb33522c0d480fa5002c4e ;;
    MINGW*:x86_64|MSYS*:x86_64|CYGWIN*:x86_64)
      os=win; sha=90ae805d20434428bffcb699c290860f19bb5f66a67e6b330067e3de801fb04a ;;
    *) fail "Automatic Android SDK installation is unavailable for $host/$arch. Configure a compatible SDK manually." ;;
  esac
  filename="commandlinetools-$os-${android_cmdline_build}_latest.zip"
  log 'Downloading Android SDK Command-line Tools...'
  download_verified "https://dl.google.com/android/repository/$filename" "$stage/$filename" "$sha"
  log 'Extracting Android SDK Command-line Tools...'
  mkdir "$stage/cmdline"
  (cd "$stage/cmdline" && cmake -E tar xf "$stage/$filename") ||
    fail 'Cannot extract Android SDK Command-line Tools.'
  sdkmanager_jar "$stage/cmdline/cmdline-tools" >/dev/null ||
    fail 'Android SDK Command-line Tools archive is incomplete.'
  publish "$stage/cmdline/cmdline-tools" "$managed_cmdline"
}

install_packages() {
  local root candidate manager='' package relative fresh="$stage/sdk" licenses record
  use_java
  mkdir -p "$fresh/licenses" "$stage/android-user"
  # SDK Manager owns package downloads, repository checksum verification and licenses.
  # SDK package identifiers contain semicolons. These Java arguments already use
  # native absolute paths on Windows, so exclude conversion for this process only.
  local -a native_arguments=()
  if [[ -n "$exe" ]]; then native_arguments+=("MSYS2_ARG_CONV_EXCL=*"); fi
  local -a manager_command=(env "${native_arguments[@]}" "ANDROID_HOME=$fresh" "ANDROID_SDK_ROOT=$fresh"
                            "ANDROID_USER_HOME=$stage/android-user"
                            java)
  managed_cmdline="$managed_sdk/cmdline-tools/$android_cmdline_build"
  # Prefer a working user's sdkmanager, while directing all writes to staging.
  for root in "${sdk_roots[@]}" "$managed_sdk"; do
    for candidate in "$root/cmdline-tools/latest" "$root"/cmdline-tools/*; do
      if manager="$(sdkmanager_jar "$candidate")" && jar_works "$manager" &&
          "${manager_command[@]}" -cp "$manager" com.android.sdklib.tool.sdkmanager.SdkManagerCli \
            --sdk_root="$fresh" --version </dev/null >/dev/null 2>&1; then
        break 2
      fi
      manager=''
    done
  done
  if [[ -z "$manager" ]]; then
    install_cmdline_tools
    manager="$(sdkmanager_jar "$managed_cmdline")"
  fi

  # Copy only existing acceptance records. Never modify an external SDK.
  for root in "$managed_sdk" "${sdk_roots[@]}"; do
    for licenses in "$root"/licenses/*; do
      if [[ -f "$licenses" ]]; then
        record="$fresh/licenses/${licenses##*/}"
        if [[ -f "$record" ]]; then
          awk 'NF && !seen[$0]++' "$record" "$licenses" > "$stage/merged-license"
          mv -f "$stage/merged-license" "$record"
        else
          cp "$licenses" "$record"
        fi
      fi
    done
  done
  if [[ -t 0 ]]; then
    log 'Google SDK Manager will display any licenses you need to review and accept.'
  fi
  
  local -a sdkmanager=(
    "${manager_command[@]}"
    -cp "$manager"
    com.android.sdklib.tool.sdkmanager.SdkManagerCli
    "--sdk_root=$fresh"
  )

  local status=0

  for package in "${packages[@]}"; do
    log "Installing $package..."
    status=0

    if [[ -t 0 ]]; then
      "${sdkmanager[@]}" --install "$package" || status=$?
    else
      "${sdkmanager[@]}" --install "$package" </dev/null || status=$?
    fi

    # Preserve explicitly accepted SDK licenses.
    for licenses in "$fresh"/licenses/*; do
      if [[ -s "$licenses" ]]; then
        publish "$licenses" \
          "$managed_sdk/licenses/${licenses##*/}"

        cp "$managed_sdk/licenses/${licenses##*/}" "$licenses"
      fi
    done

    if [[ "$status" != 0 ]]; then
      fail "SDK Manager failed to install $package (exit code $status)."
    fi

    relative="${package/;/\/}"

    case "$package" in
      platform-tools)
        adb_works "$fresh/$relative/adb$exe" || status=1
        ;;
      "$platform_package")
        platform_works "$fresh/$relative" || status=1
        ;;
      "$build_tools_package")
        build_tools_work "$fresh/$relative" || status=1
        ;;
      "$ndk_package")
        ndk_works "$fresh/$relative" || status=1
        ;;
    esac

    if [[ "$status" != 0 ]]; then
      fail "SDK package missing or invalid after installation: $package"
    fi

    publish "$fresh/$relative" "$managed_sdk/$relative"

    log "Installed $package."
  done

}

show_component() {
  local state=Missing
  if [[ -n "$2" ]]; then state=Found; fi
  printf '  %-25s %s\n' "$1" "$state" >&2
}

provision() {
  log 'Android toolchain setup'
  if "$java_required"; then show_component "JDK $android_java_major or later" "$java_home"; fi
  if "$need_sdk" || "$need_adb"; then show_component 'Android Platform Tools' "$adb"; fi
  if "$need_sdk"; then
    show_component "Android Platform $android_platform_api" "$platform_jar"
    show_component "Build Tools $android_build_tools_version" "$build_tools"
    show_component "NDK $android_ndk_version" "$ndk_root"
  fi
  if "$need_bundletool"; then show_component "Bundletool $android_bundletool_version" "$bundletool"; fi
  log "Installation directory: $cache"
  if [[ -t 0 ]]; then
    local answer
    printf 'Install missing Android development tools? [Y/n]: ' >&2
    if ! IFS= read -r answer || [[ ! "$answer" =~ ^([Yy]([Ee][Ss])?)?$ ]]; then
      fail 'Setup cancelled. Rerun the command to install the tools or configure a compatible JDK and SDK.'
    fi
  elif [[ "${LEVYE_ANDROID_PROVISION:-}" != 1 ]]; then
    fail 'Android tools are missing. Run interactively, configure a compatible SDK, or set LEVYE_ANDROID_PROVISION=1 for CI with previously accepted SDK licenses.'
  fi
  umask 077
  [[ ! -L "$cache/downloads" ]] || fail "Managed downloads path is a symbolic link: $cache/downloads"
  mkdir -p "$cache/downloads"
  stage="$cache/downloads/.staging"
  rm -rf "$stage"
  mkdir "$stage"
  trap 'rm -rf "$stage"' EXIT
  if "$java_required" && [[ -z "$java_home" ]]; then install_java; resolve; fi
  if [[ ${#packages[@]} -gt 0 ]]; then install_packages; fi
  if "$need_bundletool" && [[ -z "$bundletool" ]]; then
    log "Downloading bundletool $android_bundletool_version..."
    local release="https://github.com/google/bundletool/releases/download/$android_bundletool_version"
    download_verified "$release/bundletool-all-$android_bundletool_version.jar" \
      "$stage/bundletool.jar" "$android_bundletool_sha"
    publish "$stage/bundletool.jar" "$managed_bundletool"
  fi
  log 'Android toolchain ready.'
}

resolve
if "$install"; then
  if ! ready; then provision; fi
  exit 0
fi
if ! ready; then
  if [[ ! -t 0 && "${LEVYE_ANDROID_PROVISION:-}" != 1 ]]; then
    provision   # Prints the missing components and exits before writing to the cache.
  fi
  cmake "-Dinstall_mode=$mode" -P "$script_dir/toolchain-cache.cmake" || exit 2
  resolve
  ready || fail 'Android toolchain validation failed after setup.'
fi

if [[ -n "$java_home" ]]; then use_java; fi
if "$need_sdk"; then
  export ANDROID_HOME="${sdk_root:-$managed_sdk}" ANDROID_SDK_ROOT="${sdk_root:-$managed_sdk}"
  export ANDROID_BUILD_TOOLS="$build_tools" ANDROID_PLATFORM_JAR="$platform_jar"
  export ANDROID_NDK_HOME="$ndk_root"
fi
if [[ -n "$adb" ]]; then export LEVYE_ANDROID_ADB="$adb"; fi
if [[ -n "$bundletool" ]]; then export LEVYE_ANDROID_BUNDLETOOL="$bundletool"; fi
exec "$@"
