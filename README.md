# MinimapZoom

A [ViceHook](https://github.com/0x000NULL/vicehook) ASI plugin for **Grand Theft Auto VI (1.0.2.1)** that lets you customize the HUD minimap zoom level independently for on-foot and in-vehicle gameplay, without affecting the pause menu map.

---

## Features

- **Separate On-Foot & In-Vehicle Zoom:** Configure independent zoom-out percentages (`50%–400%` in `5%` steps) for walking and driving/flying (`100%` = vanilla, higher = more zoomed out, lower = zoomed in).
- **Smooth Native Behavior Preserved:** Scales the target magnification directly inside `CMiniMap::ComputeTargetZoom`, keeping native zoom interpolation, speed scaling, altitude scaling, and expanded-radar toggling intact.
- **Pause Map Untouched:** Affects only the HUD minimap camera updater.
- **Interior Protection:** Automatically keeps vanilla zoom inside interiors while on foot by default (with a ViceMenu toggle if you want zoom-out indoors too).
- **ViceMenu & Persistent Config:** Live sliders and toggles under ViceMenu (`F4` → **Plugins** → **Minimap Zoom**), saved automatically to `MinimapZoom.ini`.

---

## Requirements

- **Game Build:** GTA VI Xbox Series `1.0.2.1`
- **Mod Loader:** [ViceHook](https://github.com/0x000NULL/vicehook) (uses `patternFind`, `hookInstall`, natives, and ViceMenu)

---

## Installation

1. Copy `MinimapZoom.asi` into your ViceHook `mods\` directory.
2. Launch the game (or **Hot Reload** plugins in ViceMenu).
3. Open ViceMenu (`F4` or `RB + D-pad Right`) → **Plugins** → **Minimap Zoom**.

---

## Configuration

Settings are saved automatically next to the plugin in `MinimapZoom.ini`:

```ini
[Settings]
Enabled=1
OnFootZoomOutPercent=150
InVehicleZoomOutPercent=150
ApplyInInteriors=0
```

### ViceMenu Options

| Option | Default | Description |
| :--- | :--- | :--- |
| **Enable Minimap Zoom-Out** | `On` | Toggles custom minimap zoom scaling on or off immediately. |
| **On-Foot Zoom-Out (%)** | `150%` | Zoom-out percentage while on foot (`50%–400%`, step `5%`). `100%` is vanilla; higher zooms out further. |
| **In-Vehicle Zoom-Out (%)** | `150%` | Zoom-out percentage while in a vehicle (`50%–400%`, step `5%`). |
| **Zoom Out Inside Interiors** | `Off` | When off, restores vanilla zoom while on foot inside interiors. |
| **Reset to Defaults (150%)** | Action | Resets all settings to defaults and saves `MinimapZoom.ini`. |

---

## How It Works

1. **Unique Signature Hook:** Locates `CMiniMap::ComputeTargetZoom` (`0x1408B7E10` on Xbox Series `1.0.2.1`) via `patternFind` (requiring a unique match, `count == 1`) and installs a hook with `hookInstall`.
2. **Thread-Safe State Polling:** A lightweight script loop updates atomic `inVehicle` (`PED::IS_PED_ON_FOOT`) and `inInterior` (`INTERIOR::GET_INTERIOR_FROM_ENTITY`) flags every `50 ms`.
3. **Target Zoom Scaling:** In `HookComputeTargetZoom`, the plugin divides the vanilla target magnification by `percent / 100.0f` (clamped safely above `0.0005f`), letting the game's own minimap interpolation smoothly ease to the wider view.
4. **Clean Unload:** Removes the hook cleanly on `DLL_PROCESS_DETACH`.

---

## Building from Source

### Prerequisites

- Windows x64
- Visual Studio 2022 (MSVC x64 C++17 toolset)
- CMake `3.21+`
- ViceHook SDK (`inc/` and `ViceHook.lib`)

### Build Commands

```powershell
cmake -S . -B build -A x64 `
  -DVICEHOOK_INC="C:/path/to/ViceHook/SDK/inc" `
  -DVICEHOOK_LIB="C:/path/to/ViceHook/SDK/lib/ViceHook.lib"

cmake --build build --config Release
```

The compiled plugin will be output to `build\Release\MinimapZoom.asi`.
