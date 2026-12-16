# Input

[LevyeKit](../README.md) · [Documentation](README.md)


Register bindings through the public `Levye::Input` API in `OnLoad()`. The
host owns the input map; reloadable modules access it only through
`HostServices`.

```cpp
// Keyboard, mouse, and controller inputs can represent the same action.
Levye::Input::BindKey("Action", KEY_SPACE);
Levye::Input::BindMouseButton("Action", MOUSE_BUTTON_LEFT);
Levye::Input::BindGamepadButton(
    "Action",
    0,
    GAMEPAD_BUTTON_RIGHT_FACE_DOWN
);

// WASD, arrow keys, and the first controller's left stick.
Levye::Input::BindKeyAxis("MoveX", KEY_A, KEY_D);
Levye::Input::BindKeyAxis("MoveX", KEY_LEFT, KEY_RIGHT);
Levye::Input::BindKeyAxis("MoveY", KEY_W, KEY_S);
Levye::Input::BindKeyAxis("MoveY", KEY_UP, KEY_DOWN);
Levye::Input::BindGamepadAxis(
    "MoveX",
    0,
    GAMEPAD_AXIS_LEFT_X,
    0.15f
);
Levye::Input::BindGamepadAxis(
    "MoveY",
    0,
    GAMEPAD_AXIS_LEFT_Y,
    0.15f
);
```

Actions use the combined state of every bound keyboard key, mouse button, and gamepad button:

- `IsDown()` is true while at least one binding is held.
- `IsPressed()` is true only when the action changes from up to down.
- `IsReleased()` is true only when the last held binding is released.

For W and UP bound to the same action: pressing W triggers one press, pressing
UP while W is held does not trigger another, releasing W while UP is held does
not release the action, and releasing UP finally triggers a release. A gamepad
button participates in exactly the same way. Disconnecting a gamepad removes
its contribution; reconnecting a held button may produce a new press.

The host calls `InputMap::Update()` once per frame, after raylib's event polling
and before reload callbacks, `OnUpdate`, fixed updates, and drawing. Queries
read one snapshot and never consume transitions. Repeated reads in the same
frame return the same result, including across a module reload. Handle one-shot
actions in `OnUpdate`; queue gameplay commands if fixed simulation needs them,
rather than handling the same edge in every fixed step. New bindings take
effect on the next host sample. Input remains active while game time is paused.

```cpp
void OnUpdate(void* state, float deltaTime)
{
    if (Levye::Input::IsPressed("Jump"))
    {
        // Queue one jump for the simulation.
    }
    const float horizontal = Levye::Input::GetAxis("MoveX");
    // Apply horizontal movement using deltaTime.
}
```

Keyboard axes combine directions across **all** bindings, without adding
multiple keys in the same direction:

| Keys | MoveX |
| --- | --- |
| A or Left | -1 |
| D or Right | +1 |
| A + Right | 0 |
| D + Left | 0 |
| A + Left | -1 |
| A + Left + Right | 0 |

After combining keyboard directions, the value with the greatest absolute
magnitude wins between that keyboard result and each available gamepad axis.
Ties prefer the keyboard, then the first registered gamepad binding. Thus A
beats a +0.7 stick value, while A + Right cancels the keyboard and allows +0.7
from the stick. Analog magnitudes below the deadzone are zero; other values
retain their magnitude without rescaling and are clamped to [-1, 1]. The default
deadzone is 0.15. Deadzones are clamped to [0, 1], with non-finite values replaced
by 0.15; non-finite analog samples are ignored. Disconnected controllers
contribute zero.

Bindings, axis values, and action history survive hot reload. `OnLoad` runs only
at startup, so bindings need not be recreated in `OnAfterReload`. Re-registering
an identical key, mouse button, key pair, or gamepad button is a no-op and does not reset held
state. Re-registering a gamepad axis updates its deadzone without adding a
second binding. Changed registrations can be applied in `OnAfterReload`, but
adding a replacement does not automatically remove an old binding.

```cpp
const Vector2 mouseDelta = Levye::Input::GetMouseDelta();
const float mouseWheel = Levye::Input::GetMouseWheel();

Levye::Input::ClearAction("Jump"); // Remove action bindings and state immediately.
Levye::Input::Clear();             // Remove all actions, axes, and cached values.
```

Mouse movement and wheel input are sampled once per host frame alongside actions and axes. `GetMouseDelta()` uses logical game coordinates when Display is enabled and raw raylib window coordinates otherwise; `GetMouseWheel()` retains raw wheel movement. These values are intentionally not exposed as named axes because LevyeKit's named axes are normalized to `[-1, 1]`, while pointer delta and wheel movement preserve their magnitude.

Clearing does not synthesize release events. `ClearAction` leaves a same-named
axis intact; there is currently no individual-axis removal function. A cleared
action starts fresh when rebound, so a held input generates a press on its next
sample. Do not call `Clear()` on every reload. Null action/axis names and calls
without bound services are safe no-ops (queries return false or zero).

The Sandbox uses WASD/arrows or the left stick to move, Enter/controller A to
start, Escape/controller B to return to the menu, and Space/controller A for a
sound. `P` pauses game time, `M` pauses music, and `R` resumes music.

Touch input is sampled once per host frame, immediately after the action and
axis snapshot and before hot reload callbacks. `GetTouchCount()` and
`GetTouch(index, point)` enumerate active touches. IDs remain stable when the
platform changes touch order; use `FindTouch(id, point)` to follow one finger.
`GetTouchEventCount()` and `GetTouchEvent(index, point)` also enumerate `Ended`
and `Cancelled` records for one frame. Reads never consume events, so update,
fixed update, drawing, and reload callbacks see the same snapshot. A lost
window focus cancels active touches. On desktop, holding the left mouse button
simulates one touch when raylib reports no native touches; native touch input
takes precedence. The Sandbox game screen draws touch markers.

```cpp
for (int i = 0; i < Levye::Input::GetTouchEventCount(); ++i) {
    Levye::TouchPoint touch;
    if (!Levye::Input::GetTouchEvent(i, touch)) continue;
    if (Levye::Input::IsTouchPressed(touch)) { /* begin gesture */ }
    if (Levye::Input::IsTouchReleased(touch)) { /* finish or cancel gesture */ }
}
```

Set `ApplicationConfig::useLogicalDisplay = true` and provide
`ApplicationConfig::display.logical` and `.scaling` to render the game through
one host-owned logical render texture. `Fit` keeps the entire frame visible
with letterboxing, `Fill` preserves aspect ratio while cropping, and `Stretch`
fills the window. `Integer` uses a whole-number Fit scale when possible and
falls back to fractional Fit on smaller screens. `Expand` enlarges the logical
canvas on wider or taller screens, revealing more game space; its render target
is resized when the drawable size changes. The Sandbox enables a 1280×720
logical frame; resize its window and press **F12** to cycle through its modes.

Generated desktop hosts can enable the same viewport from `levye.project`:

```toml
[display]
orientation = "portrait"
logical_width = 720
logical_height = 1280
scale_mode = "fit"
filter = "linear"
target_fps = 60
vsync = false
fullscreen = false
safe_area = "inset"

[desktop]
window_width = 540
window_height = 960
resizable = true
```

The desktop size sets the initial physical window; the display size keeps game
coordinates at 720×1280. An absent `[display]` section preserves the legacy
raw-window behavior. `fit` centers the complete playfield as the window is
resized, and mouse and touch positions are mapped into logical coordinates.
Frame pacing is configured with `[display].target_fps` and `[display].vsync`;
older `[window]` values remain supported and `levye upgrade` migrates them.
Recognized keys with invalid types fail loading. Unknown keys produce a warning
with a suggested spelling when one is close; custom sections remain permitted.
Use `scale_mode = "integer"` and `filter = "nearest"` for pixel art. Landscape
mobile games use `orientation = "landscape"`. iOS permits `auto` rotation;
Android builds reject `auto` with raylib 6.2 because its drawable dimensions
can remain stale after rotation.
Android and iOS packaging read orientation from `[display]`. `safe_area =
"inset"` reports native cutout bounds through `Display::GetSafeArea()`, while
the world renders across the drawable. `edge_to_edge` gives UI the entire
visible drawable. On desktop, `fullscreen = true` requests a full-screen
window. The physical drawable can differ from the logical size on high-DPI
and mobile screens.

`Levye::Display` exposes logical/window/framebuffer sizes, the framebuffer and
window viewports, orientation, safe area, scaling mode, and coordinate
conversion. `Display::SetScaling()` applies on the next host frame so drawing
and pointer snapshots always use the same viewport. `GetViewport()` uses
physical framebuffer pixels; `GetWindowViewport()` uses raylib window
coordinates. In Fill mode these rectangles can extend beyond the framebuffer
or window because the outer part is cropped. Safe insets supplied to the host manager are framebuffer pixels;
`GetSafeArea()` returns their clipped intersection with the visible game in
logical coordinates. If logical rendering is disabled, coordinate conversions
are identity operations and mouse/touch input retains raw raylib window
coordinates.

For an older project, run `levye upgrade` to migrate `viewport_width`,
`viewport_height`, `viewport_mode`, mobile orientation, and desktop window size
into the unified sections. The upgrade checks conflicting values and keeps
custom source and asset files. Replaced files are copied to a numbered
`.levye-upgrade-backup` directory before the transaction. `levye build` only initializes a missing
platform section; it does not perform a full template upgrade.

When enabled, the host converts raylib mouse and touch positions from window
coordinates to framebuffer pixels using the measured framebuffer/window size
ratio, then maps through the viewport into logical coordinates. This ratio
handles Retina scaling and framebuffer rounding without applying DPI scaling
twice. `Input::GetMousePosition()`, `Input::GetMouseDelta()`, and touch positions
use logical coordinates; `Input::IsMouseInsideViewport()` and each touch's
`insideViewport` identify letterbox or out-of-window input. ImGui continues to
use raylib's window coordinates. Game code should use `Display::GetLogicalSize()`
for logical layout instead of `GetScreenWidth()` after enabling this mode.

```cpp
const auto size = Levye::Display::GetLogicalSize();
const Vector2 mouse = Levye::Input::GetMousePosition();
if (Levye::Input::IsMouseInsideViewport()) {
    // mouse is aligned with game drawing in the logical render target.
}
```

No touch binding to named actions or gesture recognition is provided.

The current display/input service API requires `GAME_API_VERSION` **17**. Rebuild and restart the host and rebuild game modules together when upgrading across an incompatible game API version. Older modules are rejected before their API table is copied. `GAME_API_VERSION` tracks the hot-reload ABI independently from the LevyeKit release version.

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
