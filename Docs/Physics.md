# Physics

[LevyeKit](../README.md) · [Documentation](README.md)


Physics is an optional host-owned module powered by Jolt. Enable it with `levye new MyGame --with physics`, `levye add physics`, or `-DLEVYE_WITH_PHYSICS=ON` for a direct framework build. Include `<Levye/Modules/Physics/Physics.hpp>` in game code when the module is enabled. The Physics callback API is **v7**; rebuild game modules compiled against v6.

The module provides static, dynamic, and kinematic rigid bodies; primitive, convex hull, triangle mesh, and compound shapes; contact events; raycasts, shape casts, and overlap queries; virtual character controllers; and fixed, point, hinge, and slider constraints. Worlds and handles are owned by the host and persist across compatible game-module hot reloads. See the [Physics v0.5.0 guide](Physics-v0.5.0.md) for usage, lifecycle, limitations, and Sandbox controls.

## Physics API details and Sandbox controls

With `LEVYE_WITH_PHYSICS=ON`, the host owns Jolt worlds, bodies, contact events,
and virtual characters. Game modules use `Levye::Physics` through Physics API v7.
Game modules built against Physics API v6 must be rebuilt with the v7 headers;
the host rejects the old callback version because the public world and shape
descriptors have grown.
Handles survive game DLL hot reload; destroy characters and worlds during normal
shutdown. Calls, fixed stepping, and event polling must run on the host update
thread, outside concurrent physics steps.
`PhysicsWorldDesc` configures gravity and Jolt body, body-pair, and contact
capacities. The host `TimeSystem` sets the fixed update rate shared by all
worlds. `PhysicsBodyDesc` configures motion type, mass, friction, restitution,
layers, masks, and sensors. Invalid values are rejected. Each world can be
paused with `SetWorldPaused()` and advanced once on the next host fixed tick
with `StepWorldOnce()`. `GetWorldDiagnostics()` reports active bodies,
characters, contact pairs, queued events, rejected creations, completed steps,
and the last step duration. Step timings are diagnostic wall-clock measurements.

`Physics::ShapeCast()` sweeps a sphere, box, or capsule from a unit-scale
`Transform` along a normalized direction for `maxDistance`. It returns the
closest accepted body. The hit point is on the body's surface, the normal points
away from that body toward the query shape, and the fraction is travel divided
by `maxDistance` (zero for initial penetration). `Physics::OverlapShape()` finds
unique bodies and writes them in ascending public-handle order. On success,
`count` is the **total** number of hits; only `min(count, capacity)` handles are
written. A null result pointer is valid with zero capacity. `PhysicsQueryFilter`
selects body layers, excludes sensors if requested, and can ignore one live body
from the same world. Queries do not change simulation state or contact events.

Body shapes also support convex hulls (4–256 finite vertices), triangle meshes
(indexed triangles on static bodies only), and compounds of up to 32 transformed
children. Dynamic and kinematic compounds require convex children; static
compounds may contain meshes. Shape arrays and compound child descriptors are
read during the API call and copied into host-owned Jolt shapes, so module data
is not retained across hot reload. Body and child transforms must use unit scale.
Raycasts can hit all body shapes; hulls can be used as shape-cast inputs, and
hulls or compounds can be used as overlap inputs. Meshes and compounds cannot
be shape-cast inputs, and mesh overlap inputs are unsupported. Invalid indices,
nonfinite vertices, unsupported motion/shape combinations, and nested compounds
deeper than four levels are rejected.

`Physics::CreateConstraint()` joins two live bodies in one world using a fixed,
point, hinge, or slider constraint. Fixed joints preserve the current relative
transform. Other joints use a world-space anchor; hinge and slider use a
world-space axis, and hinge uses a perpendicular normal to define zero angle.
Optional hinge limits are radians and slider limits are metres, both bracketing
zero. Hinge and slider motors support velocity and position targets with a
force/torque limit; `SetConstraintMotor()` can change them at runtime. Connected
bodies do not collide by default; set `collideConnected` to permit contacts.
Constraints are host-owned and survive game-module reload, and destroying a
connected body or world removes them. Destroyed constraint handles remain stale.

`Physics::CreateCharacter()` creates a Y-up capsule. `height` includes both
hemispheres, and `position` is its center. Supply horizontal world velocity with
`SetCharacterVelocity()` (the Y component must be zero); gravity and collisions
are resolved during the host's fixed Physics step. `GetCharacterVelocity()`
returns measured movement, including vertical motion. `JumpCharacter()` starts
an upward jump only from walkable ground. `SetCharacterPosition()` teleports for
explicit resets. Ground states are `Grounded`, `Sliding` on a slope beyond the
configured limit, and `Airborne`. The controller uses Jolt's virtual character
collision solver, stair walking, ground snap, and dynamic-body interaction. It
ignores sensors and applies the existing mutual layer/mask rule to rigid bodies.
Virtual characters do not create rigid bodies and do not collide with each other.
Character movement currently uses Y-up gravity; world gravity's X and Z
components do not accelerate characters.

Kinematic platforms advance before the virtual character's fixed step. A grounded
character inherits the support body's current velocity, including a direction
change, and a jump retains that horizontal support velocity until landing.
`SetCharacterVelocity()` remains the player's horizontal world-space intent.
Ground support and movement are evaluated at the configured fixed timestep;
results can differ if a game changes a platform's velocity between steps.

In Sandbox's Physics scene, **G** runs a sphere cast and **O** runs an overlap
query. **F** still toggles the ball's sensor interaction. **TAB** switches to the
character course; **WASD** moves, **Shift** sprints, **Space** jumps, and **R**
resets. The course shows a wall, low step, steep slope, and raised platform.
**P** pauses or resumes the Physics world, **.** advances one step while paused,
and **B** toggles optional debug markers for the latest contact and support
normal. The HUD shows world counters and step timing. Debug drawing happens in
Sandbox and does not run inside Jolt's simulation callbacks.
To check the platform, switch to character mode, press **R**, release movement
keys, and wait for the character to land. Leave it idle through at least ten
platform reversals (about one minute at the default speed). The HUD's idle drift
measurement begins only while the character is grounded on the platform and
resets after player movement, loss of support, or a character reset. The displayed
X/Z offset is the current character position relative to the platform center.



See also the [Physics v0.5.0 guide](Physics-v0.5.0.md).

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
