# Combat Master Internal (ESP + Aimbot)

Internal cheat for **Combat Master** (Steam PC, Unity `6000.3.19f1`, IL2CPP, Direct3D 11).

Native x64 DLL injected into the game process. All game access is read-only except the
aim-angle mirror and no-recoil/no-spread fields; drawing goes through the game's own
DXGI swapchain with ImGui (no overlay window).

## Features

| Key | Feature | Default |
| --- | --- | --- |
| `F1` | ESP (skeleton, corner box, health bar, distance, head dot; green = visible, red = occluded) | ON |
| `F2` | Aimbot (direct angle write to the first-person pivot, held with the aim button) | ON |
| `F3` | Team filter (skip teammates via `PlayerRoot.get_TeamId`) | ON |
| `F4` | No recoil (zeroes `PlayerMovement` recoil fields) | ON |
| `F5` | Cycle aim button: `Mouse4 → Mouse5 → RMB → LAlt → LShift → LCtrl → CapsLock` | Mouse4 |
| `F6` | No spread (collapses bullet directions to the exact forward vector) | ON |
| `F7` | Cycle FOV cone size: `6° → 10° → 14° → 18° → 22° → 28° → 36° → 50° → 70°` | 22° |
| `F8` | Silent aim (always ON while enabled, no aim key; targets the chest, shoots from muzzle, leads velocity) | OFF |
| `F9` | Wallbang attempt (experimental; filters shot raycast hits to player hits) | ON |
| `F10` | Cycle silent-aim lead strength: `0 → 0.5 → 1 → 1.5 → 2` | 1.0 |

Details:

- **Aimbot**: uses `Physics.Linecast` for bone visibility (head → hands → wrist → chest → spine), then writes exact yaw/pitch to the `_firstPersonPivot` transform + `PlayerMovement` fields from a 1 ms writer thread.
- **Silent aim**: hooks `PlayerArming.GetRandomSpreadDirection` (MinHook) and replaces generated bullet directions with a muzzle-to-target vector. Targets the chest and predicts moving targets with smoothed velocity. FOV circle turns blue when silent aim is on.
- **Visibility**: raycast hit distance is read from the headerless `RaycastHit` layout (`m_Distance` at `0x1C`).
- **Hooks**: inline hooks installed through MinHook; because the game protects its pages, the hook is enabled manually through the MinHook trampoline relay using `NtProtectVirtualMemory` (direct syscall) when `VirtualProtectEx` is blocked.

## Project layout

```
src/cheat.cpp            the cheat (ESP, aimbot, silent aim, no-recoil/no-spread, hooks)
build.bat                MSVC x64 build script
ref/imgui                Dear ImGui (vendored)
ref/minhook              MinHook (vendored)
ref/combat-master-dumper combat-master-dumper by PCIeTLP (vendored, MIT) - used to dump SDK
```

## Build

Requirements: Visual Studio 2022+ (or VS 18) with the C++ x64 toolset.

```
build.bat                -> bin\cmcheat.dll
build.bat cmcheat_v2.dll -> bin\cmcheat_v2.dll
```

Output: `bin\cmcheat.dll` (x64 DLL, statically linked CRT).

## Usage

1. Start Combat Master and get into a match.
2. Inject `bin\cmcheat.dll` with any x64 DLL injector (e.g. the one built from `ref/combat-master-dumper`).
3. Hotkeys are listed above; the status line at the top-left shows every toggle state and the current FOV / aim button / lead.

## Offsets / game updates

RVAs in `src/cheat.cpp` (`namespace Rva`) are for Unity `6000.3.19f1` and will change when the
game updates. Re-dump with `ref/combat-master-dumper` (inject its DLL in the menu) and update
the RVAs/offsets. The `PlayerRoot` class is resolved at runtime by scanning the heap for the
self-referential `Il2CppClass` whose name is `PlayerRoot`.

## Credits

- [combat-master-dumper](https://github.com/PCIeTLP/combat-master-dumper) (MIT) - runtime IL2CPP dumper used for this build's offsets.
- [Dear ImGui](https://github.com/ocornut/imgui) (MIT).
- [MinHook](https://github.com/TsudaKageyu/minhook) (BSD 2-Clause).
