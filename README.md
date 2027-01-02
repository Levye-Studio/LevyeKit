<a id="readme-top"></a>

<!-- PROJECT SHIELDS -->

[![Contributors][contributors-shield]][contributors-url]
[![Forks][forks-shield]][forks-url]
[![Stargazers][stars-shield]][stars-url]
[![Issues][issues-shield]][issues-url]

<!-- PROJECT LOGO -->

<br />

<div align="center">
  <a href="https://github.com/Levye-Studio/LevyeKit">
    <img src="images/logo.png" alt="LevyeKit logo" width="80" height="80">
  </a>

  <h3 align="center">LevyeKit</h3>

  <p align="center">
    A lightweight C++ game framework built on raylib for Levye Studio games.
    <br />
    <a href="Docs/README.md"><strong>Explore the docs »</strong></a>
    <br />
    <br />
    <a href="#getting-started">Get Started</a>
    &middot;
    <a href="https://github.com/Levye-Studio/LevyeKit/issues/new?labels=bug">Report Bug</a>
    &middot;
    <a href="https://github.com/Levye-Studio/LevyeKit/issues/new?labels=enhancement">Request Feature</a>
  </p>
</div>

<!-- TABLE OF CONTENTS -->

<details>
  <summary>Table of Contents</summary>
  <ol>
    <li><a href="#about-the-project">About The Project</a></li>
    <li><a href="#showcase">Showcase</a></li>
    <li><a href="#getting-started">Getting Started</a></li>
    <li><a href="#levye-cli">Levye CLI</a></li>
    <li><a href="#optional-modules">Optional Modules</a></li>
    <li><a href="#platforms">Platforms</a></li>
    <li><a href="#documentation">Documentation</a></li>
    <li><a href="#roadmap">Roadmap</a></li>
    <li><a href="#contributing">Contributing</a></li>
    <li><a href="#license">License</a></li>
    <li><a href="#contact">Contact</a></li>
    <li><a href="#acknowledgments">Acknowledgments</a></li>
  </ol>
</details>

<!-- ABOUT THE PROJECT -->

## About The Project

LevyeKit is a lightweight C++ game development framework built on top of [raylib](https://www.raylib.com/) and developed by **Levye Studio**.

It provides reusable game infrastructure without hiding raylib or requiring a dedicated editor.

### Features

* Native C++ hot reload with persistent game state
* Cross-platform development and standalone exports
* CLI-driven project creation, migration and development
* Input, audio, assets, shaders, fonts, screens and time systems
* Optional Serialization, Dear ImGui, Animation and Physics modules

> **Latest release:** [v0.6.1 — Integration Stability](https://github.com/Levye-Studio/LevyeKit/releases/tag/v0.6.1)

### Built With

* [![C++][C++-shield]][C++-url]
* [raylib](https://www.raylib.com/)
* [CMake](https://cmake.org/)

### Design Philosophy

Keep the framework small, keep raylib accessible, and add reusable systems only when games need them.

<p align="right">(<a href="#readme-top">back to top</a>)</p>

<!-- SHOWCASE -->

## Showcase

### CLI Demo

![LevyeKit v0.1.0 Sandbox demo](images/levyekit-v0.1.0-demo.gif)

### Hot Reload Demo

![LevyeKit code hot-reload demo](images/levyekit-hot-reload-demo.gif)

### Platformer3D Integration Demo

[Platformer3D](https://github.com/Levye-Studio/LevyeKit-Examples/tree/main/Demos/Platformer3D) demonstrates skeletal animation, Dear ImGui debugging, manual and Archive-based YAML serialization, and game-module hot reload together in a 3D platformer.

<p align="right">(<a href="#readme-top">back to top</a>)</p>

## Getting Started

### Prerequisites

* Git
* CMake
* A C++20-compatible compiler

### Installation

```bash
git clone https://github.com/Levye-Studio/LevyeKit.git
cd LevyeKit
cmake -S . -B Build/Debug -DCMAKE_BUILD_TYPE=Debug
cmake --build Build/Debug
```

See the [Getting Started guide](Docs/GettingStarted.md) for platform-specific requirements and CLI setup.

### Create a Game

With the Levye CLI available on your PATH:

```bash
levye new MyGame
cd MyGame
levye build
levye run
```

<p align="right">(<a href="#readme-top">back to top</a>)</p>

## Levye CLI

| Command | Description |
|---|---|
| `levye new` | Create a game project |
| `levye add` | Add an optional module |
| `levye generate` | Generate source files and classes |
| `levye build` | Build a project |
| `levye run` | Run a project |
| `levye export` | Export a standalone game |
| `levye clean` | Clean build artifacts |
| `levye project` | Manage project configuration |
| `levye upgrade` | Upgrade an existing LevyeKit project |
| `levye convert` | Conservatively convert supported CMake/raylib projects with backup and rollback |

See the [CLI reference](Docs/CLI.md) for options, examples and limitations.
The v0.6.5 converter work remains in development; native platform integrations
and custom game lifecycles require manual adaptation.

### Experimental semantic preview

`LEVYE_WITH_EXPERIMENTAL_CONVERTER` defaults to `OFF`. To enable it for the CLI:

```sh
cmake -S . -B Build/Debug -DCMAKE_BUILD_TYPE=Debug -DLEVYE_WITH_EXPERIMENTAL_CONVERTER=ON
cmake --build Build/Debug --target levye
Targets/Debug/bin/levye convert /path/to/project --check
Targets/Debug/bin/levye convert /path/to/project --dry-run
```

Strict conversion stays first. The experimental path checks one literal nested
C++20 raylib executable with one translation unit, registered local headers and
a supported frame loop. It recognizes the reviewed CMake 3.20 FetchContent
layout for raylib 5.5 and needs Clang 16–25 and cached LevyeKit raylib 6.2
headers. It does not run project CMake or fetch dependencies.

Preview uses temporary output outside the project. An eligible check exits 2,
a successful dry run exits 0, and refusal exits 1. Use `--assets <relative-path>`
to select an existing asset directory. Preview leaves project files unchanged.
Automatic semantic conversion and publication are deferred. The CLI supports
strict rollback and refuses semantic backup execution in either build.

<p align="right">(<a href="#readme-top">back to top</a>)</p>

## Optional Modules

| Module | Description |
|---|---|
| [Serialization](Docs/Serialization.md) | YAML serialization and game data |
| [Dear ImGui](Docs/ImGui.md) | Debugging UI, docking and demo support |
| [Animation](Docs/Animation.md) | Skeletal animation, poses and state machines |
| [Physics](Docs/Physics.md) | Jolt Physics, collisions and constraints |

```bash
levye new MyGame --with physics
```

Optional modules currently target desktop platforms.

<p align="right">(<a href="#readme-top">back to top</a>)</p>

## Platforms

| Platform | Development | Export |
|---|---|---|
| macOS | Native | Desktop |
| Linux | Native | Desktop |
| Windows | Native | Desktop |
| Android | ARM64 | APK / AAB |
| iOS | Simulator | Xcode project |
| Web | HTML5 | HTML / ZIP |

Native code hot reload is supported on desktop.

See the [platform documentation](Docs/Platforms.md) for host requirements and platform-specific limitations.

<p align="right">(<a href="#readme-top">back to top</a>)</p>

## Documentation

Explore the complete [LevyeKit documentation](Docs/README.md).

| Guide | Description |
|---|---|
| [Getting Started](Docs/GettingStarted.md) | Installation and project setup |
| [CLI Reference](Docs/CLI.md) | Commands and workflows |
| [Game API](Docs/GameAPI.md) | Public API and lifecycle |
| [Architecture](Docs/Architecture.md) | Framework internals |
| [Hot Reload](Docs/HotReload.md) | Code reloading and state preservation |
| [Input](Docs/Input.md) | Input systems and mappings |
| [Platforms](Docs/Platforms.md) | Cross-platform development |

<p align="right">(<a href="#readme-top">back to top</a>)</p>

## Roadmap

| Version | Milestone | Status |
|---|---|---|
| v0.6.0 | Cross-Platform & Framework Integration | Released |
| v0.6.1 | Integration Stability | Released |
| v0.6.5 | Raylib Conversion & Migration | In progress |
| v0.6.6 | Cross-Platform Module Support | Planned |
| v0.7.0 | Navigation | Planned |
| v0.8.0 | ECS | Planned |
| v0.9.0 | Graphics | Planned |
| v0.10.0 | Model Import | Planned |

See the [full roadmap](ROADMAP.md) and [changelog](CHANGELOG.md) for development history.

<p align="right">(<a href="#readme-top">back to top</a>)</p>

<!-- CONTRIBUTING -->

## Contributing

LevyeKit is still evolving, so focused contributions and bug reports are welcome.

1. Fork the project.
2. Create a branch for your change.
3. Build the Sandbox.
4. Keep changes focused on LevyeKit's lightweight design.
5. Avoid unnecessary abstractions when raylib already provides a suitable solution.
6. Open a pull request against `main`.

For bugs, include steps to reproduce the issue and describe the platform and build configuration used.

<p align="right">(<a href="#readme-top">back to top</a>)</p>

<!-- LICENSE -->

## License

LevyeKit is licensed under the Apache License, Version 2.0.

You are free to use, modify, and distribute LevyeKit, including in commercial projects, under the terms of the Apache 2.0 license.

See the LICENSE file for the full license text.

Third-party libraries used by LevyeKit retain their respective licenses.

<p align="right">(<a href="#readme-top">back to top</a>)</p>

<!-- CONTACT -->

## Contact

[Levye Studio](https://github.com/Levye-Studio)

Project: [LevyeKit](https://github.com/Levye-Studio/LevyeKit)

For bugs and feature requests, use the [issue tracker][issues-url].

<p align="right">(<a href="#readme-top">back to top</a>)</p>

<!-- ACKNOWLEDGMENTS -->

## Acknowledgments

* [raylib](https://www.raylib.com/) and its contributors
* [CMake](https://cmake.org/)
* The maintainers of LevyeKit's third-party dependencies
* [Best-README-Template](https://github.com/othneildrew/Best-README-Template) for the README layout
* [Shields.io](https://shields.io/) for the badges

<p align="right">(<a href="#readme-top">back to top</a>)</p>

<!-- MARKDOWN LINKS & IMAGES -->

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
