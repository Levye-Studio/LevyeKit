# Android ARM64 projects

Android tooling is optional for desktop builds. LevyeKit uses raylib's
NativeActivity backend on Android, links the existing game callbacks into
`libmain.so`, and keeps desktop dynamic loading and hot reload unchanged.

## Toolchain setup

Install CMake 3.20+, Ninja, and Bash. Automatic downloads also use `curl`.
On native Windows, install Git for Windows (including Git Bash and curl), native
CMake and Ninja, and a supported C++ compiler for the Levye CLI. Android builds
use the provisioned NDK compiler and Ninja regardless of the desktop compiler.
WSL, MSYS2, Python, and separate ZIP/Unzip utilities are not required. Archive
operations use CMake during JDK bootstrap and the resolved JDK during packaging.
Google host binaries target x86-64 Linux and Windows, and Intel and Apple silicon macOS.
On Apple silicon, install Rosetta if a pinned SDK tool requires it.

On Windows, the CLI discovers Git Bash through PATH, Git executable locations,
Git for Windows installation metadata, and standard installation directories.
It invokes Bash by absolute path and keeps nested provisioning commands in that
native environment without changing your permanent PATH. For a custom installation,
set `LEVYE_BASH` to the absolute path of its `bin/bash.exe` or `usr/bin/bash.exe`.
The override must identify a working Git for Windows installation; WSL aliases
are rejected. If Levye reports that compatible Git Bash was not found, install
Git for Windows or correct this override. macOS and Linux continue using Bash
from PATH.

Some third-party JDK 17 tools on Windows still decode command-line arguments
using the system code page. If such a tool reports corrupted non-ASCII paths,
use project, SDK, and signing-key paths representable in that code page. Levye's
Bash launcher and archive helper preserve Unicode paths.

The first Android build, run, or export checks for a compatible JDK and SDK.
Confirm the proposed installation, then review and accept any required licenses
in Google's SDK Manager. Levye continues the command after setup. Project
creation leaves the toolchain untouched, and Android Studio, Gradle, and the
emulator are optional. Java, SDK, and NDK environment variables do not need to be
set when using automatic provisioning. Setup does not require administrator privileges.
[Google SDK Manager documentation](https://developer.android.com/tools/sdkmanager)

Levye installs missing tools into `~/.cache/levye/tools/android`, or
`$XDG_CACHE_HOME/levye/tools/android` when set. On Windows the default is
`%LOCALAPPDATA%/levye/tools/android`, with an existing `$HOME/.cache/levye`
dependency cache taking precedence. If you set `LEVYE_DEPENDENCY_CACHE`, tools
go in its `tools/android` subdirectory. Choose a cache outside your projects
and the LevyeKit checkout. Signing keys stay in their existing
locations outside the cache. Builds can run offline once the Android tools and
the project's ordinary CMake dependencies are available locally.

For a manual installation, set `JAVA_HOME` or put a JDK 17 or later on `PATH`.
Point `ANDROID_HOME` or `ANDROID_SDK_ROOT` at an SDK with platform-tools, Android
Platform 35, Build Tools 36.0.0, and NDK 27.0.12077973. Levye also checks the
standard SDK location, tools on `PATH`, and its cache. `ANDROID_NDK_HOME`,
`ANDROID_BUILD_TOOLS`, and `ANDROID_PLATFORM_JAR` select individual components.
Levye reuses compatible components and writes missing packages only to its cache.

For CI, set `LEVYE_ANDROID_PROVISION=1` to allow downloads without a terminal.
Use an SDK with licenses already accepted via `sdkmanager --licenses`, or
reuse a Levye cache prepared in an interactive session. Google SDK Manager
checks those acceptance records during installation.

```sh
levye new MyGame --android
cd MyGame
levye project
levye build
levye run
levye build --android --release
levye run --android --release
```

The generated `levye.project` contains `[android] package` and
`[platform] default = "android"`. Optional launcher metadata can be added:

```toml
[display]
orientation = "portrait" # portrait or landscape on Android
logical_width = 720
logical_height = 1280
scale_mode = "fit"
filter = "linear"
target_fps = 60
vsync = false
safe_area = "inset"
```

```toml
[android]
package = "com.example.mygame"
app_name = "My Game"
version_name = "1.2.0"
version_code = 12
icon = "Icons/launcher.png"
adaptive_icon_foreground = "Icons/foreground.png"
adaptive_icon_background = "#202A44"
```

Image paths are relative to `[paths] assets` and must remain inside it. PNG
and JPEG are accepted; an invalid explicit image fails packaging. The adaptive
background may also be an image path. Hex colors use `#RRGGBB` or `#AARRGGBB`.
The packager generates five launcher densities and adaptive icon resources for
Android 8+. Omitted values use the target as label, version `1.0`/`1`, and a
generated LevyeKit icon. Inspect metadata with `aapt2 dump badging GAME.apk`.
The JDK must support Java source-file execution.

Android is the default for `build` and
`run`; `--desktop` and `--android` override it for one command. Use
`levye project --set-default desktop|android` to change it. Android runs rebuild
the APK before installing and launching it, so changed assets are included.
Android is core-only at present, so projects with enabled optional modules
cannot select Android as their default.
Desktop commands never look for Android tools. Android Debug and Release use
`Build/android-Debug` and `Build/android-Release`, with corresponding
`Targets/android-Debug` and `Targets/android-Release`, and one local development signing key in the
framework's ignored `Build/` directory. Normal Debug and Release APKs use that
development key. To sign a Release APK with your own key, add:

```toml
[android.signing]
keystore = "../private-keys/my-game-release.p12"
alias = "my-game"
```

Relative keystore paths resolve from the project directory. Absolute paths are
also accepted. The keystore must already exist; it may be outside `Assets/`.
Only `keystore` and `alias` are supported in `[android.signing]`. Keep the
keystore outside Git when possible. If it is inside a project, add its path
or patterns such as `*.jks` and `*.p12` to that project's `.gitignore` before
creating it. Never put passwords in `levye.project`.

Create a key with the JDK. For PKCS12, use the same password for the store and
key. In Bash, read it without echo rather than typing a literal password into
a shell command:

```bash
read -r -s -p 'Keystore password: ' LEVYE_ANDROID_STORE_PASSWORD; printf '\n'
LEVYE_ANDROID_KEY_PASSWORD="$LEVYE_ANDROID_STORE_PASSWORD"
export LEVYE_ANDROID_STORE_PASSWORD LEVYE_ANDROID_KEY_PASSWORD
mkdir -p ../private-keys
keytool -genkeypair -keystore ../private-keys/my-game-release.p12 \
  -storetype PKCS12 -alias my-game -keyalg RSA -keysize 3072 \
  -validity 10000 -dname 'CN=My Game,O=My Studio,C=CA' \
  -storepass:env LEVYE_ANDROID_STORE_PASSWORD \
  -keypass:env LEVYE_ANDROID_KEY_PASSWORD
levye build --android --release --sign
```

`--sign` requires Android Release. The CLI reads
`LEVYE_ANDROID_STORE_PASSWORD` and `LEVYE_ANDROID_KEY_PASSWORD`; if either is
absent, it prompts without echo in an interactive terminal. Noninteractive
builds must provide both variables. Passwords are passed to `apksigner` by
environment variable, never as command arguments. The packager verifies the
signed and 16 KiB aligned APK before publishing it at
`Targets/android-Release/bin/NAME.apk`. Verify independently with:

```sh
apksigner verify --print-certs Targets/android-Release/bin/NAME.apk
zipalign -c -P 16 4 Targets/android-Release/bin/NAME.apk
```

Back up the keystore, its alias, both passwords, and the certificate fingerprint
in secure storage. Losing the signing key can prevent updates to an installed
app. Android will not install a differently signed APK over an existing app
with the same package name; use a separate test package or preserve app data
before replacing an installation signed with the development key.

## Production exports

```sh
levye export --android          # APK (default)
levye export --android --apk    # APK
levye export --android --aab    # Android App Bundle
levye export --android --all    # APK and AAB
```

Exports always use production signing; no additional `--sign` flag is needed.
Use `build --android --release --sign` instead when you need only a signed APK
in `Targets/`, without versioned publication. Ordinary builds and runs use
development signing, even in Release.

If signing is not configured, an interactive export offers to generate a key
under `~/.levye/signing/<package>/` or import an existing key. It adds only an
`[android.signing]` section to `levye.project`; other manifest text is retained.
In noninteractive builds, configure `keystore` and `alias` first and provide
both password environment variables shown above. Back up any new signing key
before distribution. Packaging rejects keystore files in the asset directory
and removes signing paths and aliases from the packaged project manifest.

Exports use the following layout (only the selected formats are generated):

```text
Exports/Android/<version_name>/<target>-v<version_name>-<version_code>.apk
Exports/Android/<version_name>/<target>-v<version_name>-<version_code>.aab
```

For export filenames, `version_name` must begin with a letter or digit and
otherwise contain only letters, digits, `.`, `_`, `+`, or `-`.
Re-exporting a version replaces the selected artifacts after successful
packaging and validation; other versions remain available. `--all` shares a
native build, asset preparation and signing credential sequence. Both artifacts
are staged before publication. Packaging failures preserve previous exports;
publication rollback is best-effort, not a crash-atomic two-file transaction.
Increase `version_code` for each distributed update. Concurrent exports of the
same project are rejected. After an interrupted export, remove
`.levye-android-export.lock` only after confirming no export is still running;
inspect any retained recovery files before deleting them. `Exports/` is ignored
by generated projects.

## App Bundle tooling and verification

AAB and combined exports use the JDK's `jarsigner` and bundletool. Levye downloads
pinned bundletool 1.18.3 on demand, verifies its SHA-256, and stores it in the
`bundletool` subdirectory of the Android tool cache. A previously verified
bundletool at `~/.levye/tools/android/bundletool.jar` can also be reused.

`LEVYE_ANDROID_BUNDLETOOL` overrides the JAR path; an invalid explicit path
fails without downloading a replacement. Custom JARs are the developer's
responsibility. `LEVYE_ANDROID_BUNDLE_AAPT2` optionally overrides the AAPT2
used for protobuf resources; the default is the SDK build-tools AAPT2.
APK-only exports do not need bundletool. The AAB packager assembles protobuf
resources and native libraries, signs with `jarsigner`, validates with
bundletool and verifies the JAR signature before publication.

Set `BUNDLETOOL_JAR` to the path to your bundletool JAR, then substitute the
actual bundle filename below.

```sh
java -jar "$BUNDLETOOL_JAR" validate --bundle=GAME.aab
jarsigner -verify GAME.aab
java -jar "$BUNDLETOOL_JAR" dump config --bundle=GAME.aab
```

The bundle configuration requests `PAGE_ALIGNMENT_16K` for uncompressed native
libraries. To test an AAB on a connected device, generate and install APKs with
bundletool (use your configured key and alias if explicitly signing the APKs):

```sh
java -jar "$BUNDLETOOL_JAR" build-apks \
  --bundle=GAME.aab --output=GAME.apks --overwrite
java -jar "$BUNDLETOOL_JAR" install-apks --apks=GAME.apks
```

Without explicit signing options, bundletool uses its debug signing workflow;
these APKs may not update an existing production-signed installation. For Google
Play distribution, upload the signed AAB and configure Play App Signing. An
upload key and the app signing key used by Google Play can be different.

The bundle requests 16 KiB ZIP alignment for native libraries. Distribution also requires compatible ELF segment alignment and device support. Google Play acceptance depends on the application and its current distribution requirements.

## Project configuration and runtime

`levye build --android` configures the shared `Platforms/Android/AndroidMain.cpp` for an existing generated
desktop project if it is missing. An existing entry point is left intact.
For iOS simulator builds and source export, see [the iOS guide](../iOS/README.md).
The packaging script also accepts a custom configuration name and writes to
`Build/android-<name>` and `Targets/android-<name>`. The CLI currently selects
Debug or Release; invoke the script directly for other configurations.
When building offline, point `LEVYE_RAYLIB_SOURCE_DIR` and
`LEVYE_TOMLPLUSPLUS_SOURCE_DIR` at verified local dependency sources. An
existing Android build cache can be reused without these overrides.

Place files under the generated project's `Assets/` tree. Subdirectories and
filename case are preserved in the APK. Host-managed resources use the same
logical paths on both platforms:

```cpp
auto texture = Levye::Assets::LoadTexture("Textures/player.png");
auto sound = Levye::Audio::LoadSound("Audio/beep.wav");
```

For arbitrary text or binary files, raylib's `LoadFileText` and `LoadFileData`
can read `Assets/Data/file.txt` on both platforms. Release their returned data
with `UnloadFileText` or `UnloadFileData`. The Android asset root is read-only;
runtime writes require a separate writable application data path. File
watchers remain a desktop development feature; rebuild the APK after changing
Android assets.
Font and shader handles use the same relative paths through their existing
LevyeKit APIs. For models, which currently use raylib directly, use a path such
as `Assets/Models/robot.glb` on both platforms.

Android currently accepts core LevyeKit projects. If Serialization, ImGui,
Animation, or Physics is enabled, Android configuration reports the unsupported
module rather than dropping it. Desktop `levye new --with` and `levye add`
continue to work. A generated project uses its existing `Source/Game.cpp` and
any sources listed in `Source/CMakeLists.txt`; no Android gameplay copy is made.

Packages target `arm64-v8a`, use OpenGL ES 3.0, and require Android 10 (API 29) or later.
The packaging script signs and checks the APK and aligns its libraries and ZIP
entries for 16 KiB pages.
Enable USB debugging and authorize your computer for a physical device, or
start an emulator with compatible ARM64 support. Set `ANDROID_SERIAL` if more
than one compatible device is connected. Check connections with `adb devices`.
For platform diagnostics, inspect `adb logcat`.
Portrait and landscape layouts use the shared display viewport; the generated
Android logical resolution is 720x1280. Set `[display].orientation = "landscape"`
and choose a landscape logical size to lock the activity. Android builds reject
`auto` because raylib 6.2 retains stale drawable dimensions after rotation,
which visibly stretches the frame. `inset`
reports Android display-cutout safe insets for UI while game rendering uses
the drawable area. `edge_to_edge` exposes the entire visible area for UI.

The repository Sandbox remains a separate interactive example:

```sh
bash Platforms/Android/with-android.sh apk bash Platforms/Android/package-sandbox.sh Debug
bash Platforms/Android/with-android.sh adb bash Platforms/Android/run-project.sh \
  Targets/android-Debug/bin/Sandbox.apk com.levyekit.sandbox
```

Its Android package intentionally includes only the core scenes; the script
reports that desktop optional modules are omitted. Generated projects use
`package-project.sh` through `levye build --android` and package their Assets
automatically.
