# Dear ImGui

[LevyeKit](../README.md) · [Documentation](README.md)


Dear ImGui is an optional development/debugging UI module built with rlImGui.
Enable it when creating a game, or add it later:

```sh
levye new MyGame --with imgui
# Or, from an existing game project:
levye add imgui
levye build
```

The generated project links the shared `LevyeDearImGui` library when ImGui is
enabled. The stable application host owns the ImGui frame lifecycle and context,
so an ImGui window can remain functional while the game module hot reloads.

Game code can include Dear ImGui only when the module is enabled:

```cpp
#if defined(LEVYE_WITH_IMGUI) && LEVYE_WITH_IMGUI
#include <imgui.h>
#endif
```

Inside the game's existing draw callback, after its normal raylib drawing:

```cpp
#if defined(LEVYE_WITH_IMGUI) && LEVYE_WITH_IMGUI
ImGui::Begin("Game Debug");
ImGui::Text("Hello from LevyeKit!");
ImGui::End();
#endif
```

The host handles `BeginFrame`/`EndFrame`; game code should not create a separate
ImGui context or begin another ImGui frame.

## Docking and Demo Support

Dear ImGui provides two independent, optional CMake features.

| CMake option | Default | Description |
|---|---|---|
| `LEVYE_WITH_IMGUI` | `OFF` | Enable Dear ImGui |
| `LEVYE_WITH_IMGUI_DOCKING` | `OFF` | Enable the docking branch and host docking configuration |
| `LEVYE_WITH_IMGUI_DEMO` | `OFF` | Compile the Dear ImGui demo window |

Docking and demo support require `LEVYE_WITH_IMGUI=ON`.
Neither feature is required for ordinary ImGui usage.

Configure the Sandbox with both features:

```sh
cmake -S . -B Build/Docking \
  -DCMAKE_BUILD_TYPE=Debug \
  -DLEVYE_BUILD_EXAMPLES=ON \
  -DLEVYE_WITH_IMGUI=ON \
  -DLEVYE_WITH_IMGUI_DOCKING=ON \
  -DLEVYE_WITH_IMGUI_DEMO=ON

cmake --build Build/Docking
```

On macOS and Linux, launch from the repository root:

```sh
./Targets/Docking/bin/Sandbox
```

Applications own their UI layout. Inside the existing ImGui draw callback:

```cpp
#if defined(LEVYE_WITH_IMGUI_DOCKING)
ImGui::DockSpaceOverViewport(
    0,
    ImGui::GetMainViewport(),
    ImGuiDockNodeFlags_PassthruCentralNode);
#endif

#if defined(LEVYE_WITH_IMGUI_DEMO)
ImGui::ShowDemoWindow();
#endif
```

The host continues to own the shared ImGui context and frame lifecycle.
Docking does not enable multi-viewport support.

## Dependency Revisions

| Dependency | Pinned revision |
|---|---|
| Dear ImGui 1.93.1 | `1ddd7ee13d12cf2663ca175141e38398fab39711` |
| Dear ImGui 1.93.1 Docking | `144727fad6ded3055d388dadc4072c9c25ee1891` |
| rlImGui | `5c17e70e98ae9f50ca94bdcad0e3b3536b46a203` |

LevyeKit initializes its default font through the rlImGui font-loading
callback using explicit vector-font selection. Fetched dependency
sources do not require manual modifications.

Use separate build directories for different ImGui configurations.
When changing ImGui revisions or docking options, stop the application
and rebuild the host, shared ImGui library and game module together.
Do not hot-swap different ImGui library configurations.

Previously populated dependencies can be reused with CMake's
`FETCHCONTENT_FULLY_DISCONNECTED=ON` option. This requires all necessary
dependency sources to be available locally.

## Input Capture

When ImGui requests keyboard or mouse input, LevyeKit suppresses the matching
gameplay input. For example, typing into an active ImGui text field should not
trigger a keyboard-bound game action. Mouse movement and wheel queries are also
suppressed while ImGui captures the mouse. Gamepad bindings remain available.

ImGui window focus alone does not imply keyboard capture: an active text input
can request keyboard capture even when merely focusing the window does not.
Capture changes should not create artificial press or release events.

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
