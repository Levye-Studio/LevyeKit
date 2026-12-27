# Levye CLI

[LevyeKit](../README.md) · [Documentation](README.md)


LevyeKit includes a small command-line tool for the normal game-development workflow.

```text
levye new <name> [options]
levye add <module>
levye generate <type> <name> [options]
levye g <type> <name> [options]
levye build [options]
levye run [options]
levye export [options]
levye clean [options]
levye project
levye upgrade [--dry-run|--check]
levye convert [path] [--dry-run|--check|--rollback] [--assets <relative-path>]

levye --help
levye --version
```

## Create

```sh
levye new MyGame
```

Optional Git integration:

```sh
levye new MyGame --git
levye new MyGame --commit
```

## Optional Modules

Enable optional modules when creating a project:

```sh
levye new MyGame --with imgui
levye new MyGame --with serialization --with imgui
levye new MyGame --with animation
levye new MyGame --with physics
```

Or enable a module in an existing project:

```sh
levye add imgui
levye add serialization
levye add animation
levye add physics
```

The CLI records enabled modules in `levye.project`:

```toml
[modules]
serialization = false
imgui = true
animation = true
physics = true
```

The generated project's CMake configuration reads these settings. Modules are
opt-in; projects without a module do not need its API in their game code.

The CLI records module choices in `levye.project`, and CMake reads them during configuration. Reconfigure after changing modules in an existing build directory.

## Build

Debug is the default configuration:

```sh
levye build
```

For Release:

```sh
levye build --release
```

## Run

Run an existing Debug build:

```sh
levye run
```

Or Release:

```sh
levye run --release
```

Desktop `levye run` uses the existing build. Android and iOS `levye run` rebuild
before installing so updated source and assets are packaged.
For generated-project Android builds, asset packaging, and the Sandbox emulator
workflow, see the [Android guide](../Platforms/Android/README.md). The
[iOS guide](../Platforms/iOS/README.md) covers simulator builds and source export.

## iOS simulator

On macOS with Xcode and an iOS simulator runtime installed:

```sh
levye new MyGame --ios
levye build --ios
levye run --ios
levye build --ios --release
levye run --ios --release
levye export --ios
```

The app is written to `Targets/ios-Debug/bin/<target>.app` or
`Targets/ios-Release/bin/<target>.app`. The CLI reads the asset directory from
`levye.project`, embeds the project manifest, assets, and ANGLE frameworks, and
installs the app on a booted simulator (or boots an available one). iOS builds
currently require `Source/Game.cpp` and have no optional modules. Source export
contains an independently configurable Xcode project; device builds require
local Apple signing. See the [iOS guide](../Platforms/iOS/README.md).

## Web browser

On macOS, Linux, or native Windows, Levye provisions Emscripten 4.0.20 when needed. Windows requires Git, CMake and Ninja; macOS and Linux require a compatible Python 3 installation:

```sh
levye new MyWebGame --html
cd MyWebGame
levye project
levye build
levye run --port 8080
levye build --release
levye export
levye export --zip
levye clean
```

`--html` selects Web for one build, run, clean, or export command;
`levye project --set-default web` makes it persistent. Web builds currently require
`Source/Game.cpp` and do not support optional modules. Exports contain `index.html`, `index.js`, `index.wasm`, and `index.data`. Serve them through an HTTP server rather than opening the HTML file directly.

## Desktop exports

```sh
levye export --desktop
```

Desktop exports package a Release application for the current host: a macOS `.app`, a Linux directory with `Launch.sh`, or a Windows directory containing the executable and bundled libraries. Output is under `Exports/Desktop/`.

## Android production builds and exports

Android build, run, and export reuse compatible SDK and JDK tools. On first use,
Levye offers to install missing tools in `~/.cache/levye/tools/android` on
Linux and macOS or `%LOCALAPPDATA%/levye/tools/android` on Windows. Google SDK
Manager prompts for license acceptance. With the toolchain and dependencies
available locally, builds work offline. Android packages require an ARM64
device or compatible emulator running Android 10 or later. See the Android
guide for host prerequisites, cache overrides, manual setup, and CI.
[Android toolchain setup](../Platforms/Android/README.md#toolchain-setup)

```sh
levye build --android --release --sign
levye export --android
levye export --android --apk
levye export --android --aab
levye export --android --all
```

`--sign` is an explicit production-signing option for Android Release builds;
it writes an APK to `Targets/android-Release/bin/`. Ordinary builds and runs
use development signing, including Release. Configure an existing signing key
before using `build --sign`.

Exports always use production signing, with APK as the default format.
`--aab` produces an Android App Bundle and `--all` produces both formats with
one native build and one signing credential sequence. Interactive exports can
configure a new or existing signing key. Output is versioned under
`Exports/Android/<version_name>/`. AAB exports automatically install and verify
pinned bundletool 1.18.3 when needed; APK exports do not require it.

See the [Android guide](../Platforms/Android/README.md) for signing, tooling,
verification and distribution limitations.

## Clean

Clean Debug output:

```sh
levye clean
```

Clean Release:

```sh
levye clean --release
```

Clean all generated build configurations:

```sh
levye clean --all
```

## Project

Display information about the current project:

```sh
levye project
```

`levye new --android`, `--ios`, or `--html` stores the selected platform as the
project default; `levye new` and `levye new --desktop` store Desktop. Bare
`levye build`, `levye run`, `levye clean`, and `levye export` use that default.
`--desktop`, `--android`, `--ios`, or `--html` overrides it for one
command without changing `levye.project`. To change the persistent default:

```sh
levye project --set-default android
levye project --set-default desktop
levye project --set-default ios
levye project --set-default web
```

The project command checks platform requirements before selecting a default.
Legacy manifests without `[platform] default` continue to use Desktop.

The CLI searches parent directories for `levye.project`, allowing commands to be used from directories inside a game project.

## Upgrade an existing project

Run `levye upgrade --dry-run` to inspect proposed file changes, then `levye upgrade`
to apply them. `levye upgrade --check` is read-only and returns 0 when current,
2 when an upgrade is needed, or 1 for an unsupported project or error.

The upgrader recognizes the current source manifest and older literal
`add_library(Game SHARED Source/...)` source lists. It preserves source order,
custom CMake settings, game code, assets, project settings, and existing IDE
files. It adds the shared module configuration, generator markers, compile
commands export, missing IDE files, and a `project.template_version` schema
marker. This schema version is separate from the LevyeKit release version.
The upgrader also converts the known older `Targets/<configuration>` CMake
output block to `Targets/<build directory name>` while preserving settings
outside that block. Custom build directory names and CMake configurations work.
Older serialization-only projects and projects with an Android target before
the Game target are handled without changing their gameplay sources. The
source manifest is loaded before either target when both need it.

Projects with computed or ambiguous Game source lists, unrecognized custom
module configuration, missing ImGui linkage, different host or unknown output layouts, or newer template
schema versions require manual migration. The command performs structural
validation and rolls back on a
validation failure; it does not run a full build.

## Convert a CMake C++ project

Run `levye convert [path] --dry-run` to review the conversion plan. `levye convert
[path] --check` makes no changes and exits 0 for an existing LevyeKit project, 2
when conversion is available, or 1 for an unsupported project or error. Run
`levye convert [path]` to apply the plan. The path defaults to the current
directory.

Use `--assets <relative-path>` when the project uses a differently named asset
directory or contains more than one candidate. The path must be an existing
project-relative directory without symlinks.

Automatic conversion supports one CMake target: a C++17 or C++20 static/shared
library with literal source files, or a C++20 raylib executable
with literal window settings and static drawing calls. The raylib converter moves
validated drawing calls into `GameAPI.OnDraw`; the host takes over the window
and frame loop. Additional C++ sources without raylib lifecycle calls are
compiled into the Game module. Literal C++ source lists in a CMake `set()`
variable are supported. It leaves the original sources untouched. For libraries,
the converter keeps the original target and creates a starter
game module. Assets and existing `.gitignore` contents are preserved. The
original CMake file is saved as `CMakeLists.levye-original.txt`. Applied
conversions also keep a `.levye-convert-backup` directory containing a SHA-256
manifest and copies of replaced files. `levye convert --rollback`
restores those files and removes generated files only when the generated files
still match their recorded hashes. An interrupted rollback can be repeated;
the backup remains available afterward. Keep it until the converted project
has been verified.

Complex game loops, additional lifecycle owners, external dependencies, and computed
CMake expressions require manual adaptation. The analyzer inspects quoted
project-local headers and headers found through validated target include
directories. It follows transitive includes without following symlinks or
leaving the project. Inspection stops at 32 include levels, 512 files, or 8 MiB
of source text; incomplete or unsafe inspection blocks conversion. Unresolved
local includes and nonstandard angle includes need review. Platform directories
and preprocessor macros alone are informational; native platform headers and
native lifecycle ownership block automatic conversion. This lexical inspection
does not evaluate CMake or preprocess conditional C++ code.

The CLI explains why it declined conversion. Generated CMake uses `LEVYE_ROOT`
from `levye build`, or from a user-supplied CMake variable/environment variable
when invoking CMake directly.
Conversion validates generated structure and rolls back failed writes; build
and runtime behavior still require project-specific verification.
Read-only analysis reports detected assets, build targets, dependencies, and platform
integrations. These findings do not imply that a complex project can be
converted automatically.
Static discovery can inspect bounded literal `add_subdirectory` paths and report
project declarations, target kinds, C++ standards, raylib revisions, platform
conditions, and CMake commands that may have side effects. It does not run CMake,
resolve computed values, follow symlinks, or make nested targets eligible for
automatic conversion. `--check` and `--dry-run` remain non-executing and do not
modify the inspected project. A future configured-discovery workflow using the
CMake File API would require explicit authorization and review of project scripts:
CMake configuration can execute processes, download dependencies, and modify files.
In particular, a project that disables TLS verification during FetchContent must
be reviewed before configuration. For an **already configured** build directory,
`levye convert <path> --check --cmake-build-dir <build-path>` reads existing
codemodel-v2 replies without running CMake, writing a query file, or changing
conversion eligibility. It reports configured projects, targets, sources, compile
groups, standards, and dependencies separately from static candidates. A matching
source/build path only checks reply provenance; it does not prove the reply is
fresh or that the earlier CMake configuration was trustworthy. Missing, malformed,
unsafe, or mismatched replies cause an error. The option is valid only with
`--check`; `--dry-run` remains static and non-executing.

The backup records SHA-256 fingerprints of planned outputs and saved originals.
Rollback checks these before modifying files and refuses user edits or corrupt
backups. It can resume an interrupted rollback, but conversion and rollback are
not crash-atomic and do not support concurrent project writers. Keep the backup
until build and runtime behavior have been verified.

Command-specific help is also available:

```sh
levye new --help
levye add --help
levye generate --help
levye g --help
levye build --help
levye run --help
levye clean --help
levye project --help
levye upgrade --help
levye convert --help
```

## Code Generation

LevyeKit includes a built-in C++ code generator for creating classes, source files, headers, and folders directly inside a game project.

### Generate a class

```bash
levye generate class Player
```

Creates:

```text
Source/
├── Player.hpp
└── Player.cpp
```

Nested paths are supported:

```bash
levye generate class Systems/Physics
```

Creates `Source/Systems/Physics.hpp` and `Source/Systems/Physics.cpp`.

### Other generation commands

```bash
levye generate source Gameplay/Combat
levye generate header Core/Constants
levye generate folder Levels
```

The shorter `g` alias is also supported:

```bash
levye g class Player
```

### Generator options

| Option | Description |
|---|---|
| `--force` | Overwrite existing generated files |
| `--no-cmake` | Skip CMake source registration |

Generated `.cpp` files are automatically registered in `Source/CMakeLists.txt`, allowing them to be included in the game's next build. This manifest is included by the generated project's root `CMakeLists.txt`.

Existing files are protected by default. The generator also supports migration of compatible older LevyeKit project CMake layouts. File generation is staged and can roll back recoverable errors; it does not guarantee recovery from a process crash or power loss, and concurrent generation is not supported.

For the full command reference:

```bash
levye generate --help
```

[contributors-shield]: https://img.shields.io/github/contributors/Levye-Studio/LevyeKit.svg?style=for-the-badge
[contributors-url]: https://github.com/Levye-Studio/LevyeKit/graphs/contributors
[forks-shield]: https://img.shields.io/github/forks/Levye-Studio/LevyeKit.svg?style=for-the-badge
[forks-url]: https://github.com/Levye-Studio/LevyeKit/forks
[stars-shield]: https://img.shields.io/github/stars/Levye-Studio/LevyeKit.svg?style=for-the-badge
[stars-url]: https://github.com/Levye-Studio/LevyeKit/stargazers
[issues-shield]: https://img.shields.io/github/issues/Levye-Studio/LevyeKit.svg?style=for-the-badge
[issues-url]: https://github.com/Levye-Studio/LevyeKit/issues
[C++-shield]: https://img.shields.io/badge/C%2B%2B-00599C?style=for-the-badge&logo=cplusplus&logoColor=white
[C++-url]: https://isocpp.org/
