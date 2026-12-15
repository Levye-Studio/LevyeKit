# Changelog

All notable changes to LevyeKit are documented here.

## [0.6.1] — Integration Stability

### Added
- Optional Dear ImGui docking support through `LEVYE_WITH_IMGUI_DOCKING`.
- Optional demo window compilation through `LEVYE_WITH_IMGUI_DEMO`.
- Sandbox demonstrations for docking and the Dear ImGui demo window.

### Improved
- Pinned Dear ImGui 1.93.1 standard and docking revisions.
- Pinned rlImGui dependency revision.
- Independent docking and demo configuration with invalid-option validation.
- Integration support for external desktop applications such as LevyeForge.

### Fixed
- ImGui default-font initialization assertion encountered on macOS ARM64.
- Font initialization uses the supported rlImGui callback without modifying fetched dependency sources.
- Fixed Windows CLI module addition failing during atomic project configuration replacement.

### Compatibility
- Game API remains v17.
- ImGui API remains v1.
- Project template schema remains version 2.
- ImGui, docking and demo support remain optional.
- Rebuild the host and game module together when changing ImGui variants.

### Validation and Known Limitations
- Desktop Debug and Release configuration validation passed on macOS ARM64, Linux x86_64 and Windows x86_64 (MinGW-w64 GCC/UCRT64).
- Standard ImGui, docking, demo and combined docking/demo configurations compiled successfully on all three desktop platforms.
- Sandbox runtime, ImGui runtime, hot reload and generated external project smoke tests passed on all three desktop platforms.
- Windows CLI module addition and repeated-add regression tests passed.
- Initial LevyeForge integration is working on macOS ARM64.
- MSVC validation is outside the completed Windows test matrix.
- Multi-viewport support is not enabled by docking.
- Optional modules on Android, iOS and Web remain outside this release's scope.

## [0.6.0] — Cross-Platform & Framework Integration

### Added
- Android ARM64 native host, automatic Android toolchain provisioning, and signed APK/AAB exports.
- iOS arm64 simulator build/run and portable Xcode source export.
- Web/HTML5 build, run, and HTML/ZIP exports with managed Emscripten tooling.
- Standalone desktop exports for macOS, Linux, and Windows.
- Unified display scaling, orientation, safe areas, and logical mouse/touch input.
- Platform-aware project defaults and CLI commands, manifest validation, and legacy project migration.

### Improved
- Native Windows Git Bash discovery, Android archive handling, and Web toolchain provisioning.
- Windows multi-configuration output layouts, project upgrade, and cleanup.
- Shared toolchain caches, Web path handling, and export error propagation.
- Android OpenGL ES 3.0 integration and Linux desktop launcher and dependency resolution.
- Project information includes enabled modules and default configuration.

### Compatibility
- Game API v17; rebuild hosts and game modules together when upgrading from incompatible versions.
- Project template schema remains version 2.
- Android, iOS and Web currently support core projects without optional modules.
- iOS device deployment requires local Apple signing; Android automatic rotation is unsupported with raylib 6.2.

## [0.5.0] — Physics Module

### Added
- Optional Jolt Physics backend with host-owned simulation worlds.
- Rigid bodies supporting static, dynamic, and kinematic motion.
- Box, sphere, capsule, convex hull, static triangle mesh, and compound collision shapes.
- Collision layers, masks, sensors, contact events, and collision queries.
- Virtual character controllers supporting movement, jumping, slopes, stairs, ground snapping, and moving platforms.
- Fixed, point-to-point, hinge, and slider constraints, including supported limits and motors.
- Physics configuration, pause and single-step controls, and runtime diagnostics.
- Physics Sandbox demonstrations and debugging controls.

### Improved
- Fixed-step simulation integration and physics lifecycle management.
- Moving-platform stability and character momentum inheritance.
- Physics-enabled and Physics-disabled build compatibility.
- CLI project migration support for the Physics module.

### Compatibility
- Physics API v7 introduces descriptor layout changes. Existing Physics v6 game modules must be rebuilt.
- The host rejects incompatible Physics API versions.
- Game API and HostServices interfaces remain unchanged by the v0.5.0 Physics changes.

### Known Limitations
- Triangle mesh collision shapes support static bodies only.
- Virtual characters do not collide with other virtual characters.

## [0.4.7] — CLI Project Migration (Release candidate)

### Added
- `levye upgrade` for supported older LevyeKit project layouts.
- `levye convert` for a constrained subset of CMake C++ projects.

## [0.4.6] — CLI Code Generation

### Added
- `levye generate` command with `levye g` shorthand.
- C++ class generation with `.hpp` and `.cpp` files.
- Standalone source and header generation.
- Directory generation under `Source/`.
- Nested paths for organizing generated code.
- Automatic CMake registration for generated source files.
- `--force` option for overwriting existing files.
- `--no-cmake` option for skipping CMake registration.
- Transaction-based file generation with rollback on recoverable failures.
- Dedicated generator help documentation.

### Improved
- Automatic migration of supported legacy project CMake layouts.
- Deterministic, duplicate-free generated source registration.
- Validation of generated file paths and existing destinations.
- Protection against generation through symbolic links.
- Compatibility with existing LevyeKit game projects.

### Known Limitations
- Transaction recovery is not guaranteed after a process crash or power loss.
- Concurrent generation operations are not supported.


## [0.4.5] - Release candidate (unpublished)

### Added
- Editable host-owned skeletal poses and local/model bone access.
- Weighted, constrained, and multi-chain Two-Bone IK with explicit pole continuity and per-chain outcomes.
- Caller-owned contact targeting, procedural locomotion, end-effector orientation, and kinematic body stabilization.
- Sandbox animation scenes F8–F11.

### Fixed
- Game-module loading checks the API version prefix before copying the full callback table.
- Replacing or unloading an active game module destroys its persistent state while the old code remains loaded.
- Scene 10 terrain samples match visible geometry, touchdown footprints remain fixed during contact acquisition, and body tilt pivots around the body center.

### Compatibility
- Game API remains v15; Animation API is v15. Animation remains optional.

## [0.4.0] - 2026-10-29

### Added
- Optional host-owned skeletal Animation module (`ANIMATION_API_VERSION = 9`) with generation-safe handles for clips and controllers.
- Animation playback controls for looping, pause/resume, playback speed, and restart.
- Interruptible crossfades with cached-pose transitions to reduce visible discontinuities.
- Named animation states with priorities, one-shot playback, automatic return states, and state-machine controls.
- Conditional state transitions using Boolean, float, integer, and trigger parameters.
- Seven Sandbox animation demonstration modes covering playback, crossfades, states, conditions, one-shots, gameplay, and resource lifecycle/reload.
- Platformer3D integration demo in LevyeKit-Examples, exercising Animation, ImGui, YAML serialization, and hot reload together.

### Improved
- Animation controllers, clips, playback state, and transition data remain host-owned across compatible game-module hot reloads.
- Animation public API documentation.
- Portable LevyeKit checkout resolution for the Platformer3D example instead of a machine-specific absolute path.

### Fixed
- yaml-cpp 0.8.0 compilation with newer GCC versions by ensuring `<cstdint>` is included during dependency compilation; avoids the `uint16_t` build error encountered on Arch Linux.
- CMake dependency integration preserves the `yaml-cpp::yaml-cpp` target when applying the compiler compatibility workaround.

### Compatibility
- Game API version: `15`.
- Serialization API version: `6`.
- ImGui API version: `1`.
- Animation API version: `9`.
- Animation, Serialization, and ImGui remain optional modules.

## [0.3.0] - 2026-10-09

### Added
- Optional Dear ImGui integration using rlImGui.
- Host-owned ImGui context and frame lifecycle.
- Dear ImGui support across game-module hot reloads.
- ImGui module API (`IMGUI_API_VERSION = 1`).
- `levye new --with imgui` and `levye add imgui` support.
- ImGui configuration in generated project templates.
- Keyboard and mouse input-capture integration.

### Improved
- Input handling when Dear ImGui captures keyboard or mouse input.
- Input transition handling to prevent artificial press and release events during capture changes.
- Gamepad input remains available while ImGui captures keyboard or mouse input.
- Documentation for optional modules, input capture, and ImGui integration.

### Fixed
- Windows MSVC DLL linking for Dear ImGui by exporting symbols from `LevyeDearImGui`.

### Compatibility
- Game API version remains `15`.
- Serialization API version remains `6`.
- ImGui API version is `1`.
- Dear ImGui remains optional and disabled by default.
