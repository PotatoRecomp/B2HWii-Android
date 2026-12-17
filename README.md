# Sengoku Basara 2 Heroes for Android

<div align="justify">

An unofficial port of *Sengoku Basara 2 Heroes* (Wii, NTSC-J, `RBSJ08`) to Android (arm64) and Windows.

The game's PowerPC code is recompiled to C++ ahead of time on a PC and built into a native app, together with a runtime that stands in for the Wii's system software and a GX renderer on Vulkan. Nothing is emulated on the phone.

Port made by xu@shiinobu, continuing the work of WitherBlitz with the help of WiiCompiled's code, and entirely coded by Claude Opus 5.5. Optimized Android build (performance, save states, mods, gamepads, the new menus) and the Indonesian translation patch by DeZer04. Based on [NSMB-Wii-Multiplayer-Recompilation](https://github.com/WitherBlitz/NSMB-Wii-Multiplayer-Recompilation) and [WiiCompiled](https://github.com/patchzyy/Wiicompiled), both GPLv3 (see [Credits](#credits)).

</div>

> [!NOTE]
> This repository contains no game assets and no game code. You need a dump of your own legally acquired disc.
>
> This is an unofficial fan project, not affiliated with or endorsed by Capcom. Sengoku Basara, its characters and its logo belong to Capcom.

<div align="justify">

**Contents:** [Status](#status) · [Features](#features) · [Getting started](#getting-started) · [Moving from 1.x to 2.0](#moving-from-1x-to-20) · [Saves and save states](#saves-and-save-states) · [Mods and textures](#mods-and-textures) · [Reporting a problem](#reporting-a-problem) · [Building](#building) · [Credits](#credits) · [License](#license)

## Status

**Current release: [2.0](../../releases/latest)** (December 2026). The whole game is playable on Android and Windows, from boot through Story, Gaiden, Conquest, Tournament and Duel, with sound, saving and loading. 2.0 brings save states, mods, many more gamepads, 60 fps movies, a new menu design and faster battles. **2.0 is signed with a new key: coming from 1.x, see [Moving from 1.x to 2.0](#moving-from-1x-to-20).** All changes since 1.2.1-hotfix: [`CHANGELOG.md`](CHANGELOG.md). What changed in each version is on [Releases](../../releases) and in the app under **What's New**.

### Tested phones

Results from our own phones and from testers' logs (Share Log). "Version" is the build it was last tested on; a phone not retested may run better on the current release. Battle fps with the phone's own settings unless noted.

**Adreno and Mali**

| Phone | Chip / GPU | Android | Battles | Version |
|---|---|---|---|---|
| vivo I2405 | Snapdragon 8-class / Adreno 825 | 17 | 60 fps at 3x–4x | 2.0 test |
| RedMagic 8S Pro | Snapdragon 8 Gen 2 / Adreno 740 | 14 | 60 fps | 1.1 |
| Xiaomi Pad / phone with SD870 | Snapdragon 870 / Adreno 650 | 14 | 60 fps at 3x with FSR | 2.0 test |
| Poco X6 | Snapdragon 7s Gen 2 / Adreno 710 | 16 | 60 fps at 1.5x; title movie 60 fps | 2.0 test |
| Poco X7 Pro | Dimensity 8400 / Mali-G720 MC7 | | 48–60 fps | 1.0 |
| Infinix GT30 | Dimensity 7300 / Mali-G615 | | 48–60 fps | 1.0 |
| Infinix X6837 | Helio G99 / Mali-G57 MC2 (panvk) | 14 | 60 fps with Dynamic Resolution | 2.0 test |
| Redmi Note 12 Pro | Snapdragon 732G / Adreno 618 | | 35–57 fps, about 51 in busy battles | 1.2 |
| Xiaomi / OPPO with Snapdragon 680 | Snapdragon 680 / Adreno 610 | 15 | 50–60 fps at 1x | 2.0 test |
| Redmi 9 | Helio G80 / Mali-G52 MC2 | | 58–60 fps | 2.0 test |
| Xiaomi with MT6769 | Helio G85-class / Mali-G52 MC2 | 16 | about 58 fps; two-player Duel is CPU-limited (1x, FSR Off advised) | 2.0 test |
| vivo V2109 | Helio G85 / Mali-G52 MC2 | 13 | about 30 fps on the malisx2 driver; use the System driver | 2.0 test |
| realme 5 | Snapdragon 665 / Adreno 610 | 10 | about 30 fps on Vulkan | 1.1 |
| Redmi Note 7 | Snapdragon 660 / Adreno 512 | 10 | about 22 fps (OpenGL ES, 30 FPS Lock, 0.5x) | 1.1 |
| itel A666LN | Unisoc T606 / Mali-G57 MP1 | | 23–38 fps, with Ultra Low | 1.2 test |

**PowerVR** (many MediaTek and Unisoc phones): improved in 2.0 (faster shaders on B-Series), still less tested. Use **Ultra Low** on the older Rogue GPUs, and send **Share Log** when something goes wrong.

| Phone | Chip / GPU | Android | Result | Version |
|---|---|---|---|---|
| Xiaomi with MT6855 | Dimensity (MT6855) / PowerVR BXM-8-256 | | GPU-limited at 2x; 1x–1.5x advised; faster float shaders in 2.0 | 2.0 test |
| OPPO CPH2209 | Helio P90 / PowerVR GM9446 | 12 | about 30 fps | 1.2 test |
| OPPO CPH2239 | Helio G35 / PowerVR GE8320 | 11 | plays at 0.5x; CPU-limited (the game wants faster cores) | 2.0 test |
| Samsung SM-A045F | Helio G35-class / PowerVR GE8320 | 14 | runs, about 11 fps: its CPU is below what the game needs | 1.1 |

Your phone is not here, or runs differently? Send a Share Log (see [Reporting a problem](#reporting-a-problem)), working or not: these reports are what fills this list.

## Features

| Area | What it has |
|---|---|
| **Start screen and menus** | A start screen with the game file, the translation patch and START always in reach; Settings (Display, Graphics, Performance, Controls, Save Data, Cheats, Textures, System) as a list on a phone and two panes on a tablet, one-line help with **?** for the rest; the same settings in the game's pause menu, with Save State, Record, Settings and Edit Layout one tap away. English and Indonesian. |
| **Save states** | Experimental: three slots in the pause menu with Save, Load, Delete and Rename. |
| **Performance** | PGO-optimized build, native video decoder (movies at 60 fps), native character animation; Low-End and Ultra Low presets, Display Resolution, Frameskip, 30 FPS Lock, Dynamic Resolution, GX Thread, Thermal Control, Sustained Performance. A device profile picks the settings on first start. |
| **Graphics** | Renderer choice (Auto, Vulkan, WebGPU 1.2, WebGPU 1.0, OpenGL ES), render resolution 0.5×–4×, FSR1 and SGSR upscaling, Texture Detail, Real Widescreen, Proportional HUD (the HUD and menus keep their shape on wide screens), Camera Distance and the Top-Down Camera (kept through the heroes' skills), custom GPU drivers (Turnip, malisx2), a shader cache shipped with the app. |
| **Controls** | Touch controls in Modern or Classic style with a layout editor (move, size and fade every button; the menu button stays visible at 0%), touch camera, tilt and shake. Gamepads: Xbox, PlayStation, Switch Pro, 8BitDo, clip-on pads, pads in keyboard mode and phone game-mode pads, one player per pad, remappable buttons, Button Labels, Game Rumble, Controller Test, Gamepad Plays Player 2, and the Tournament tag Swap. On Windows, a keyboard with rebindable keys. |
| **Game file** | `.iso`, `.rvz`, `.wbfs` and `.nkit.iso`, extracted once (Extract) or played where it is (Read). **Verify Game File** checks it block by block: a translated ISO counts as good; a damaged or cut-short file is named with the file and place. |
| **Translation** | The Indonesian translation patch installs and updates from the start screen (Translation Patch). |
| **Mods and textures** | `.b2hmod` mods, texture packs (.png or .dds, Dolphin names), texture tools (save the textures on screen, reload, import `.zip`), HD Textures Live. |
| **Tools** | Screen recorder (MP4 with sound), performance overlay, cheats and Gecko codes, save backup and import, Share Log, What's New, in-app updates. |

## Getting started

**Requirements:** Android 10 or newer, arm64. Vulkan is recommended; OpenGL ES is available as an experimental renderer.

1. Install the APK from this repository's [latest release](../../releases/latest). Do not use APKs from anywhere else.
2. Open the app and allow file access when asked.
3. Pick your own dump of the game (`.iso`, `.rvz`, `.wbfs` or `.nkit.iso`, Wii NTSC-J `RBSJ08`). Choose **Extract** (about 4 GB, fastest) or **Read** (plays the file where it is, for phones with little free space). If the game misbehaves, run **Verify Game File** from the start screen.
4. For Indonesian, open **Translation Patch** on the start screen and install it.
5. The first start chooses settings for your phone. Change them any time from Settings or the game's pause menu (Back, or the gear).

The app checks this repository for new versions and installs them (Auto Update, or Settings > System > Check for Updates). From 2.0 on, installing a new version over the old one keeps your save and settings. Test builds (`1.2.1-opt-…`) are signed differently: uninstall them before installing a release (your save in `Basara2Heroes` stays).

## Moving from 1.x to 2.0

2.0 is signed with a new release key (agreed with the original developer). Android cannot install it over 1.x, and 1.x cannot update itself to it, so this is needed once:

1. In 1.x: **Settings > Save Data > Back Up**. Your save goes to `Basara2Heroes/Saves` (1.2.1 also copies it to `Basara2Heroes/Saves/Auto` by itself when it has file access).
2. Uninstall 1.x.
3. Install 2.0 from the [latest release](../../releases/latest), open it and choose your game file again. **Read directly** plays the ISO/RVZ where it is, without the 4 GB extraction.
4. The save comes back by itself from `Basara2Heroes/Saves/Auto`; if it does not, use **Settings > Save Data > Import** with the backup.
5. For Indonesian, install the patch again from **Translation Patch** on the start screen.

What stays: everything in `Basara2Heroes` (save backups, textures, mods, logs, patch files) and your ISO/RVZ. What goes with the old app: the unpacked game in `Android/data`, the installed translation patch and the settings (touch layout included). From 2.0 on, updates install over the app again.

## Saves and save states

The game's save lives in the app's own storage and is copied to `Basara2Heroes/Saves/Auto` whenever it changes. In **Settings > Save Data**:

- **Back Up** writes `basara2heroes-save-DATE.zip` to `Basara2Heroes/Saves`. Copy it to a PC or cloud drive to keep it safe.
- **Import** replaces the save on the phone. It accepts a `.zip` made by Back Up, a bare `basara2w.dat`, or a `data.bin` from a Wii (Data Management) or Dolphin (Export Wii Save).
- **Undo Last Import** brings back the save from before the last import.

**Save states** (experimental, pause menu > Save State) keep the whole game at one moment in `Basara2Heroes/States`. The game's own save is backed up before every load. A state loads best in the scene it was made in, only in the app version that made it, and never in a LAN game.

## Mods and textures

Mods (`.b2hmod`) go in through **Textures and Mods** on the start screen; tick and order them there (the top one wins). Texture packs live in their own folders under `Basara2Heroes/Textures` and are ticked in Settings > Textures; **Texture Creator** saves the textures on screen as a starting point. Mods are made for the Japanese game; with the translation patch on, the mod's files win over the patch's.

## Reporting a problem

In the app, Settings > System > **Help and Log** > **Share Log** puts the logs of the runs you pick (the crashed one first), your device info and the last game file check in one zip. Send it, with what you were doing, to one of:

- a new [GitHub issue](../../issues),
- the Telegram channel: [t.me/indonesiarecompcomunity](https://t.me/indonesiarecompcomunity),
- the Discord server: [discord.gg/qcXXP7A2](https://discord.gg/qcXXP7A2).

The logs are also on the phone, one folder per game start: `Basara2Heroes/Logs/<date and time>/`. For gamepad problems, include a copy from Settings > Controls > **Controller Test**.

## Building

For developers. Requires Windows, .NET 8, llvm-mingw in `third_party/llvm-mingw` (Windows build) and Android NDK 28.2 (fetched by `tools/setup-android.ps1`).

```powershell
# Extract your disc so that assets/basara-heroes/sys/main.dol exists, then:
tools\setup-android.ps1               # toolchain and dependencies (third_party/)
tools\b-translate.ps1                 # PowerPC -> C++ (generated/)
tools\b-win.ps1 -Mode configure       # once
tools\b-win.ps1 -Mode build           # Windows
tools\b-android.ps1 -Mode configure   # once
tools\b-android.ps1 -Mode build                                         # libmain.so (aurora/)
tools\b-android.ps1 -Mode stage
tools\b-android.ps1 -Mode build -BuildDir generated\android-build10     # libmain10.so (aurora10/, WebGPU 1.0)
tools\b-android.ps1 -Mode stage10 -BuildDir generated\android-build10
cd app
..\third_party\gradle\bin\gradle.bat assembleRelease "-PbasaraVersionName=2.0" "-PbasaraVersionCode=200" --no-daemon -q
# In PowerShell quote each -P...=x.y, or "2.0" splits. -PbasaraUnsigned leaves the APK unsigned.
```

Optional: `tools\b-pgo.ps1` for a profile-guided (PGO + ThinLTO) Android build. How a release is signed and published: [`tools/b-release.md`](tools/b-release.md).

| Path | Contents |
|---|---|
| `app/` | Android app (Gradle module): start screen, settings, pause menu, touch controls, game file check, updater |
| `runtime/` | Host runtime and Wii SDK HLE (OS, GX, AX, NAND/DVD, VI), save states, native hot paths, performance overlay |
| `runtime/disc/` | Disc reader (ISO, RVZ, WBFS, NKit) and the game file verifier |
| `aurora/` | GX renderer on WebGPU (Dawn), native Vulkan and OpenGL ES |
| `aurora10/` | The 1.0 renderer (aurora from v1.0 with crash fixes), built as `libmain10.so` for Renderer > WebGPU 1.0 |
| `translator/` | PowerPC-to-C++ translator (C#/.NET 8) |
| `config/basara/` | Game configuration: `recomp.yml`, `MAP.txt` |
| `tools/` | Build, run and analysis scripts |

How the pieces fit together: [docs/architecture.md](docs/architecture.md).

## Credits

This project is a modified version of NSMB-Wii-Multiplayer-Recompilation, which is built on WiiCompiled. It was changed from October 2026 to run *Sengoku Basara 2 Heroes*.

- **xu@shiinobu**: the port.
- **DeZer04**: the optimized Android build (performance, save states, mods, gamepads, the new menus, the game file check) and the [Indonesian translation patch](https://github.com/DeZer04/sengoku-basara-2-heroes-id).
- **[NSMB-Wii-Multiplayer-Recompilation](https://github.com/WitherBlitz/NSMB-Wii-Multiplayer-Recompilation)** by WitherBlitz: the Android app and the runtime this port started from.
- **[WiiCompiled](https://github.com/patchzyy/Wiicompiled)** by patchzyy and contributors: the static recompiler and runtime underneath it.
- **SB3 Utage Android**: the sister port whose save states, recorder, mods manager, texture tools and gamepad fixes this build shares.
- **datfooldive**: the touch button design and the Unlock All idea.
- **[Jude (@YlPorts)](https://github.com/YlPorts)**: the Android draw-count and Mali GPU changes.
- **[KartPad](https://github.com/chrissotraidis/kartpad)**: WiiCompiled on Android, whose approach and game-file import steps this port follows.
- **[aurora](https://github.com/encounter/aurora)** by Luke Street: the GX rendering and windowing backend.
- **[Dawn](https://dawn.googlesource.com/dawn)**: Google's WebGPU implementation, used by aurora for Vulkan and Direct3D.
- **[Dolphin Emulator](https://github.com/dolphin-emu/dolphin)**: the reference for Wii hardware behavior and renderer techniques, the free DSP coefficient ROM and the default WiiConnect24 tree in the runtime, the RVZ format the app reads, the disc verification approach, and the Wii save (`data.bin`) format.
- **[SDL_GameControllerDB](https://github.com/mdqinc/SDL_GameControllerDB)**: the gamepad mappings bundled with the app.
- **The PCSX2 widescreen patch** for the PS2 version (`SLPM-66848`): research for Real Widescreen.
- **The NSMBW reverse-engineering community**: RootCubed's [NSMBW symbols](https://github.com/RootCubed/nsmbw-symbols), the NSMBW decompilation and the NSMBW address maps. The NSMBW function map was the starting point for this game's map.
- **[game-icons.net](https://game-icons.net)** by Lorc, Delapouite and contributors (CC BY 3.0): the touch controls' Modern icons.
- **[Roboto](https://fonts.google.com/specimen/Roboto)** by Google (Apache 2.0): the performance overlay's font.
- **[DriftDroid](https://github.com/dorPXP/driftdroid)** and **[Galaxy-Android](https://github.com/OpenPort-Labs/Galaxy-Android)**: other Wii-to-Android ports, read for reference.

Bundled third-party components and their licenses are listed in [`THIRD-PARTY-NOTICES.md`](THIRD-PARTY-NOTICES.md).

## License

GPLv3, see [`LICENSE`](LICENSE) and [`THIRD-PARTY-NOTICES.md`](THIRD-PARTY-NOTICES.md). APKs are published only on this repository's [Releases](../../releases) page.

</div>
