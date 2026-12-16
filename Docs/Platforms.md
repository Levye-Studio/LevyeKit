# Platforms

[LevyeKit](../README.md) · [Documentation](README.md)


LevyeKit is intended to provide a common foundation across desktop and mobile targets.

| Platform | Target | Status |
| -------- | ------ | ------ |
| macOS | Desktop | Build, run, hot reload and application export |
| Linux | Desktop | Build, run, hot reload and standalone export |
| Windows | Desktop | MSVC/MinGW build, run, hot reload and standalone export |
| Android | ARM64 | Build, run and signed APK/AAB export on all three desktop hosts |
| iOS | arm64 simulator | Build, run and portable source export on macOS; device signing requires Xcode |
| Web/HTML5 | Browser | Build, run and HTML/ZIP export on all three desktop hosts |

Start with `levye new MyGame` (or `--android`, `--ios`, or `--html`), then use
`levye build` and `levye run` with the stored default platform. Select a target
for one command with `--desktop`, `--android`, `--ios`, or `--html`; add `--release` for a
Release build. `levye export --desktop`, `--android`, `--ios`, and `--html`
provide their respective packaging or source-export workflows. The
[Android guide](../Platforms/Android/README.md) and
[iOS guide](../Platforms/iOS/README.md) cover platform-specific requirements.

Native code hot reloading is primarily intended for desktop development.


Mobile platforms may use a different development workflow because of platform restrictions around dynamically replacing executable code.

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
