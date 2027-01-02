# Roadmap

[LevyeKit](README.md)


## v0.1.0 — Game Ready

* [x] Core application lifecycle
* [x] Native C++ game modules
* [x] Code hot reloading
* [x] Persistent game state
* [x] Input, audio, assets, shaders, fonts, screens, and time systems
* [x] Project configuration and generation
* [x] Debug and Release configurations
* [x] Levye CLI development workflow
* [x] Windows desktop builds and hot reload with MinGW-w64 and MSVC

## v0.2.0 — Modules & Serialization

* [x] Optional framework module system
* [x] YAML serialization module
* [x] Scalar serialization
* [x] Nested objects and arrays
* [x] Save and load YAML documents
* [x] Serialization persistence across game-module hot reloads

## v0.2.1 — Game Data & Mouse Input

* [x] Custom struct and class serialization
* [x] Nested custom types
* [x] `std::vector<T>` serialization
* [x] Nested vector serialization
* [x] Common raylib type serialization
  * [x] `Vector2`
  * [x] `Vector3`
  * [x] `Vector4`
  * [x] `Rectangle`
  * [x] `Color`
* [x] Default-preserving optional fields
* [x] Required serialization fields
* [x] Mouse button action bindings
* [x] Frame-sampled mouse movement
* [x] Frame-sampled mouse wheel input

## v0.3.0 — Dear ImGui Integration

* [x] Optional Dear ImGui module and shared context
* [x] ImGui UI survives game-module hot reload
* [x] Keyboard and mouse capture integration
* [x] Gamepad input remains available during ImGui capture
* [x] Final documentation and release preparation

## v0.4.0 — Animation

* [x] Host-owned skeletal playback and generation-safe handles
* [x] Interruptible crossfades and pose snapshots
* [x] Named states, priorities, and one-shot returns
* [x] Typed parameters and conditional transitions
* [x] Animation public API documentation
* [x] CLI module registry and generated-project integration for `animation`

## v0.4.5 — Animation Advancement

* [x] Editable poses, IK, contacts, locomotion, orientation, and kinematic stabilization implemented
* [x] v0.4.5 tagged

## v0.4.6 — CLI Code Generation

* [x] `levye generate` and `levye g` commands for classes, sources, headers, and folders
* [x] Nested paths under `Source/` and automatic `.cpp` registration in CMake
* [x] `--force` and `--no-cmake` options; validation of unsafe paths and existing files
* [x] Compatible legacy CMake project migration
* [x] Staged file transactions with rollback for recoverable failures
* [x] v0.4.6 tagged

## v0.4.7 — CLI Project Migration

* [x] `levye upgrade` for supported older project layouts
* [x] `levye convert` for constrained CMake C++ projects
* [x] v0.4.7 tagged

## v0.5.0 — Physics Module

* [x] Optional Jolt backend and host-owned Physics worlds
* [x] Static, dynamic, and kinematic rigid bodies
* [x] Primitive, convex hull, static triangle mesh, and compound shapes
* [x] Collision filters, sensors, contact events, and spatial queries
* [x] Virtual characters with slopes, stairs, jumping, and moving platforms
* [x] Fixed, point, hinge, and slider constraints with supported limits and motors
* [x] Pause, single-step, and diagnostics

## v0.6.0 — Cross-Platform & Framework Integration

* [x] Android ARM64 native host, OpenGL ES 3, automatic toolchain provisioning and signed APK/AAB exports
* [x] iOS arm64 simulator host and portable Xcode source export
* [x] Unified display configuration, orientation, scaling, safe areas and logical input
* [x] Platform-aware CLI defaults, manifest validation and project migration
* [x] Desktop packaging for macOS, Linux and Windows
* [x] Web/HTML5 build, run and HTML/ZIP export on macOS, Linux and Windows

## v0.6.1 — Integration Stability (Released)

* [x] Pin Dear ImGui and rlImGui dependency revisions
* [x] Correct host-owned ImGui font initialization
* [x] Optional docking support
* [x] Optional demo window support
* [x] macOS ARM64 Sandbox configuration regression
* [x] Initial LevyeForge integration
* [x] Linux and Windows regression validation
* [x] Stable release

## v0.6.5 — Raylib Conversion & Migration (In progress)

This update improves the existing converter and introduces an optional, read-only preview for more complex raylib projects. Full automatic migration is postponed to a future release.

* [x] Preserve original source files, selected assets, and recoverable backups
* [x] Detect unsupported native platform integrations and unsafe conversion paths
* [x] Improve strict conversion and rollback reliability
* [x] Add an experimental conversion preview (`--check` and `--dry-run`), disabled by default
* [x] Verify the CLI builds and converter behavior with the experimental option on and off on macOS
* [ ] Complete end-to-end regression testing of the release scope
* [ ] Verify graphics and hot reload on desktop
* [ ] Complete Linux and Windows validation and release preparation

## v0.6.6 — Cross-Platform Module Support (Planned)

* [ ] Extend optional module support across Android, iOS and Web
* [ ] Validate platform-specific module dependencies
* [ ] Improve module-aware build and export workflows

## v0.7.0 — Navigation (Planned)

* [ ] Backend-independent 2D/3D navigation and pathfinding API
* [ ] Initial Recast/Detour 3D backend

## v0.8.0 — ECS (Planned)

* [ ] Backend-independent entity-component-system API
* [ ] Initial EnTT backend

## v0.9.0 — Graphics (Planned)

* [ ] Higher-level graphics APIs over raylib, driven by concrete game requirements

## v0.10.0 — Model Import (Planned)

* [ ] Model import interface and validated asset pipeline
* [ ] Extend raylib-supported 3D formats, including FBX

## Future release — Automatic Raylib Migration (Deferred)

* [ ] Expand support for CMake project layouts and game lifecycles
* [ ] Generate and safely apply complete migrations to LevyeKit
* [ ] Finish and validate recovery and rollback for automatic migrations
* [ ] Validate migrated games across supported platforms before enabling automatic conversion

## Levye CLI

* [x] Desktop, Android, iOS and Web export workflows

## Platform & Framework

* [x] Unified display and platform-aware project configuration
* [ ] Improve failed-reload diagnostics
* [ ] Expand the framework only as real games require new reusable systems

LevyeKit intentionally does not plan to become a full editor-driven game engine.

See the [open issues][issues-url] for proposed features and reported bugs.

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
