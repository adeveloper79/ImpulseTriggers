# ImpulseTriggers

A standalone [ViceHook](https://github.com/modpapi/scripthook-vi) `.asi` mod that adds Xbox One / Series impulse trigger vehicle feedback to **Grand Theft Auto VI** (`1.0.2.1`) running under **VODKA** or **larp**.

Ported from **Darner**'s `impulse.rs` vehicle feedback model — no loader rebuild or shader cache changes required.

## Features

Drives all four controller motors through **Windows.Gaming.Input** at ~80 Hz (`12 ms`) when a single Xbox controller is connected:

- **Left trigger (LT):**
  - Light braking hum under moderate braking.
  - 15 Hz ABS pulses under hard braking with strong deceleration or lateral slip.
- **Right trigger (RT):**
  - Launch wheel-spin feedback under heavy throttle.
  - Drift angle feedback (`>= 8 m/s` / ~29 km/h so slow rear-steered vehicles don't false-trigger).
  - Short upshift pulse (estimated from speed).
  - Engine damage shake when engine health drops below 40%.
- **Both triggers (LT + RT):**
  - Impact / crash pulse on sudden speed drops.
  - Landing pulse after being airborne.
- **Grip rumble preservation:**
  - Hooks `XInputSetState` via reversible IAT slots on the host executable and `SDL3.dll` (when loaded) so standard grip rumble continues working alongside trigger vibration.
  - If the host bypasses XInput (driving SDL3/WGI directly), trigger updates are sent only while active (plus one trailing zero clear), preserving current grip motor values.

## Requirements

- Windows 10/11 (x64)
- **GTA VI Xbox Series build `1.0.2.1`** running on **VODKA** or **larp**
- **ViceHook** (`ViceHook.dll`) in your loader's `mods\` folder
- **Xbox One / Series controller** connected via **USB** or the **Xbox Wireless Adapter** *(Bluetooth often does not expose impulse trigger motors to Windows)*
- Single connected Xbox controller (XInput slot `0`, `Windows.Gaming.Input` gamepad count `= 1`)

## Installation

1. Copy `ImpulseTriggers.asi` and `ImpulseTriggers.ini` into your loader's `mods\` folder (next to `ViceHook.dll`), for example:
   - `vodka\target\release\mods\`
   - `larp\target\release\mods\`
2. Launch the game normally.
3. Check `ViceHook.log` for:
   ```text
   [ImpulseTriggers] loaded (enabled=1 gain=1.00 test=0 natives=1)
   [ImpulseTriggers] Xbox pad connected via Windows.Gaming.Input (impulse triggers active)
   ```

## Configuration (`ImpulseTriggers.ini`)

A default `ImpulseTriggers.ini` is auto-created beside `ImpulseTriggers.asi` if missing.

| Key | Default | Description |
| --- | --- | --- |
| `Enabled` | `1` | Master switch (`0` disables the mod) |
| `Gain` | `1.0` | Overall trigger intensity multiplier (`0.0` – `2.0`) |
| `Braking` | `1` | Left-trigger braking hum and 15 Hz ABS pulses |
| `Traction` | `1` | Right-trigger launch wheel-spin and drift feedback |
| `Shifts` | `1` | Right-trigger upshift pulse |
| `Damage` | `1` | Right-trigger shake when engine health `< 40%` |
| `Crashes` | `1` | Both triggers pulse on collisions / sudden speed drops |
| `Landings` | `1` | Both triggers pulse on landing after a jump |
| `MotorFloor` | `0.08` | Minimum active motor level so light effects stay perceptible (`0.0` – `0.5`) |
| `MaxTrigger` | `1.0` | Maximum trigger motor output cap (`0.0` – `1.0`) |
| `TestMode` | `0` | `1` runs a 12 s motor test cycle (LT → RT → Both → Grips → All 4 → Off) |
| `LogReadings` | `0` | `1` logs vehicle telemetry and trigger output once per second to `ViceHook.log` |

## Building from Source

### Prerequisites

- Visual Studio 2022 / Build Tools with **MSVC v143+ (x64)**
- **Windows SDK `10.0.26100.0`** (provides WinRT `windows.gaming.input.h` and `runtimeobject.lib`)
- **ViceHook SDK** (`ViceHook.def` and `inc\` headers — defaults to `H:\XCL\Kerosene\sdk\vicehook`, override with `VICEHOOK_SDK`)

### Build

```bat
set VICEHOOK_SDK=path\to\vicehook\sdk
build.bat
```

Output: `build\ImpulseTriggers.asi`

> Note: `build.bat` explicitly includes `10.0.26100.0\winrt` to avoid a syntax typo present in Windows SDK `10.0.22000.0\winrt\Windows.System.h`. Adjust that `/I` line if your Windows SDK is installed elsewhere.

## Project Structure

```text
ImpulseTriggers/
├── build.bat
├── ImpulseTriggers.ini
├── README.md
└── src/
    ├── impulse_engine.h    # Feedback config, pulse decay, and engine interface
    ├── impulse_engine.cpp  # Vehicle feedback math and INI loader
    ├── wgi_pad.h           # Windows.Gaming.Input output worker interface
    ├── wgi_pad.cpp         # WinRT COM gamepad output + reversible XInputSetState IAT hook
    └── main.cpp            # ViceHook plugin entry point and GTA VI native polling
```

## Limitations

- **Game's own `SetRumble` trigger channels** (`params[2]`, `params[3]`) cannot be intercepted by a ViceHook plugin; forwarding those requires loader-level integration.
- **DualSense Bluetooth haptics** (`HID 0x32`) are not included; this mod specifically targets Xbox One/Series impulse triggers via `Windows.Gaming.Input`.
- **Single-controller guard:** Trigger output activates only when a single Xbox controller is connected in XInput slot `0`.

## Troubleshooting

- **No trigger vibration:** Set `TestMode=1` in `ImpulseTriggers.ini` and check `ViceHook.log`. If the test cycle vibrates grips but not triggers, your Bluetooth connection may not expose trigger motors — connect via USB or the Xbox Wireless Adapter.
- **Verify vehicle telemetry:** Set `LogReadings=1` to print speed, airborne state, engine health, gas/brake inputs, local velocity vector, and computed `(LT, RT)` output once per second in `ViceHook.log`.

## Credits

- Vehicle feedback physics, thresholds, and tuning defaults ported from **Darner** (`crates/darner-hle/src/impulse.rs`, GPL-3.0).
- Uses the ViceHook plugin ABI and GTA VI `1.0.2.1` native hashes (`PLAYER_PED_ID`, `GET_VEHICLE_PED_IS_USING`, `GET_ENTITY_SPEED`, `GET_ENTITY_SPEED_VECTOR`, `IS_ENTITY_IN_AIR`, `GET_VEHICLE_ENGINE_HEALTH`).
