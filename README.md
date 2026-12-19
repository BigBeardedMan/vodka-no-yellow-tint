# VODKA NoYellowTint

A standalone native `.dll` mod **intended for [VODKA](https://github.com/skuza-oss/vodka)** that removes the heavy warm yellow-green color tint from **Grand Theft Auto VI (Xbox Series `1.0.2.1`)** directly inside the game's timecycle pipeline.

> **Disclaimer:** This repository and its releases contain **no** game files, game assets, or VODKA binaries. It is an independent third-party native plugin designed for VODKA's built-in `mods` loader.

## Features

- **Built specifically for VODKA:** Drop `NoYellowTint.dll` into `<VODKA>\mods\` and manage it directly from VODKA Launcher's **Mods** tab. No VISE, ViceHook, ReShade, or custom VODKA build required.
- **Zero shader rebuilds & zero extra GPU pass:** Adjusts the game's own timecycle variables before post-processing, so your shader cache stays 100% warm and FPS is unaffected.
- **Clean UI & HUD:** Because changes happen before post-processing and UI compositing, menus, minimap, and subtitles keep their exact original colors.
- **Instant live before/after toggle (`F4`):** Press **`F4`** in-game to snap instantly between neutral colors and the vanilla yellow tint (`F5`–`F11` are used by VODKA, so `F4` does not conflict).
- **Live INI hot-reload:** Edit and save `NoYellowTint.ini` while playing to fine-tune strength, sunlight whitening, or color balance within 1 second (no game restart needed).
- **VISE-compatible:** Hooks `layers` (`title+0x052A99C0`) and `grade` (`title+0x0496BF0`) instead of `0x052A9590`, so it coexists cleanly with VISE.
- **Zero external runtime dependencies:** Statically linked CRT (`/MT`); imports only `KERNEL32.dll` and `USER32.dll`.

## Compatibility

- **Launcher / Runtime:** [VODKA](https://github.com/skuza-oss/vodka) (verified live on **VODKA v0.8.1**, AMD Radeon RX 9070 XT, 18,000+ frames tested with live `F4` toggling).
- **Game Build:** GTA VI Xbox Series `1.0.2.1` (`game_scarlett_master.exe`, PE timestamp `0x6AF783D4`, image size `0x0B06D000`). Uses verified fast-path offsets with full `.text` byte-pattern scanning fallback and refuses safely if patterns do not match.

## Installation (VODKA)

1. Download `NoYellowTint-v1.0.0-win64.zip` and `SHA256SUMS.txt` from [Releases](https://github.com/BigBeardedMan/vodka-no-yellow-tint/releases).
2. Open VODKA Launcher → **Mods** → **Open folder** (usually `%LOCALAPPDATA%\VODKA\mods\`).
3. Extract `NoYellowTint.dll` and `NoYellowTint.ini` directly into that `mods` folder.
4. Click **Refresh** in VODKA Launcher's **Mods** tab to verify `NoYellowTint.dll` is enabled, then launch GTA VI.

To uninstall or temporarily disable it, toggle it off in VODKA Launcher's **Mods** tab (or remove `NoYellowTint.dll`).

## Verification & VirusTotal (`v1.0.0`)

- **VirusTotal (`NoYellowTint-v1.0.0-win64.zip`):** [0 / 67 detections — Clean](https://www.virustotal.com/gui/file/e99073c367288452033450d5c3b93ea34191d6e0cb71f82c31b277d4438adb80)
- **SHA-256 (`NoYellowTint-v1.0.0-win64.zip`):** `e99073c367288452033450d5c3b93ea34191d6e0cb71f82c31b277d4438adb80`
- **SHA-256 (`NoYellowTint.dll`):** `e12537eb43286981827d7f7f80d1bec69d6e4773b7a91ea8c1ef3921eac5295d`

[![VirusTotal scan: 0/67 detections](assets/virustotal-v1.0.0.png)](https://www.virustotal.com/gui/file/e99073c367288452033450d5c3b93ea34191d6e0cb71f82c31b277d4438adb80)

## Configuration (`NoYellowTint.ini`)

`NoYellowTint.ini` is auto-created beside `NoYellowTint.dll` if missing and hot-reloads automatically every second when saved:

| Key | Default | Description |
| :--- | :---: | :--- |
| `enabled` | `1` | Master switch (`1`/`0`). |
| `color_temp_removal` | `1.0` | How much of `color_temperature_target` (warm yellow cast) to remove (`0.0` = vanilla, `1.0` = neutral; percentages like `80%` also work). |
| `color_tint_removal` | `1.0` | How much of `color_temperature_tint` (green/yellow tint) to remove (`0.0` = vanilla, `1.0` = neutral). |
| `whiter_sunlight` | `0.75` | Neutralizes overly yellow midday directional sunlight while preserving luminance, leaving overcast/night light untouched, and keeping low-angle orange sunrises/sunsets warm (`0.0`–`1.0`). |
| `temp_offset` | `0.0` | Optional manual temperature nudge (`-1.0` to `+1.0`). |
| `tint_offset` | `0.0` | Optional manual tint nudge (`-1.0` to `+1.0`; e.g., `0.05` if greys feel slightly pinkish on your display). |
| `toggle_key` | `F4` | Live before/after toggle key while the game window is focused (`F1`–`F24`, `A`–`Z`, `INSERT`, `END`, `NONE`, or hex `0x..`). |
| `instant_toggle` | `1` | `1` = snap the game's colour-temperature smoother immediately on toggle; `0` = smooth 1–2 s transition. |

Diagnostics and live snapshots are written to `NoYellowTint.log` beside the DLL (and echoed to VODKA's **System → Logs**).

## How it works

Each frame, GTA VI updates its active 1,407-float timecycle array and applies timecycle modifier layers:
1. **`grade` (`title + 0x0496BF0`)** reads `color_temperature_target` (`0x9130F059`) and `color_temperature_tint` (`0x9C27E2F7`) and exponentially smooths them into the PostFX uniform state. Hooking before `grade` neutralizes the warm yellow-green screen tint before smoothing (and optionally snaps the smoother on `F4` toggle).
2. **`layers` (`title + 0x052A99C0`, pass `1`)** finishes applying timecycle modifiers to the directional sunlight RGB (`light_dir_col_r/g/b` and secondary directional light). Hooking after pass `1` whitens harsh yellow midday sunlight at constant Rec.709 luminance.

All variable indices are resolved dynamically from the game's live timecycle name table at runtime.

## Building from source

Requires **Visual Studio 2022 Build Tools** (C++ x64 workload) and **CMake 3.20+**:

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

The compiled DLL is written to `build\Release\NoYellowTint.dll`.

## Credits

- **[VODKA](https://github.com/skuza-oss/vodka)** by skuza and contributors — the Windows x64 compatibility layer and native mod loader this plugin targets.
- **[VISE](https://github.com/letilav0/VISE)** by letilav0 (MIT) — prior reverse-engineering of GTA VI `1.0.2.1`'s timecycle name table and frame array layout.
- **[No Filter](https://github.com/keiranross/nofilter)** by keiranross (GPL-3.0) — prior identification of `color_temperature_target` and `color_temperature_tint` as the primary screen-tint variables.

## License

MIT — see [LICENSE](LICENSE).
