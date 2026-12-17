# Sengoku Basara 2 Heroes for Android

**English** · [Bahasa Indonesia](#bahasa-indonesia)

An unofficial port of *Sengoku Basara 2 Heroes* (Wii, NTSC-J, `RBSJ08`) to Android (arm64) and Windows. The game's PowerPC code is recompiled to C++ ahead of time and built into a native app, with a runtime that stands in for the Wii's system software and a GX renderer on Vulkan. Nothing is emulated on the phone.

Port by xu@shiinobu, continuing the work of WitherBlitz with the help of WiiCompiled's code, and entirely coded by Claude Opus 5.5. Optimized Android build and the Indonesian translation patch by DeZer04. See [Credits](#credits).

> [!NOTE]
> This repository contains no game assets and no game code. You need a dump of your own legally acquired disc.
>
> This is an unofficial fan project, not affiliated with or endorsed by Capcom. Sengoku Basara, its characters and its logo belong to Capcom.

> [!IMPORTANT]
> **Version 2.0 is out.** Coming from 1.x, it needs a one-time reinstall because it is signed with a new key. Back up your save before you uninstall 1.x: see [Moving from 1.x to 2.0](#moving-from-1x-to-20).

**Download:** [latest release](../../releases/latest) · **Changes:** [CHANGELOG.md](CHANGELOG.md) · **Help:** [Telegram](https://t.me/indonesiarecompcomunity) · [Discord](https://discord.gg/qcXXP7A2) · [Issues](../../issues)

## Getting started

Android 10 or newer, arm64. Vulkan is recommended; OpenGL ES is available as an experimental renderer.

1. Install the APK from this repository's [Releases](../../releases/latest). Do not use APKs from anywhere else.
2. Open the app and allow file access when asked.
3. Choose your own dump of the game: `.iso`, `.rvz`, `.wbfs` or `.nkit.iso` (Wii NTSC-J `RBSJ08`). **Extract** unpacks it once (about 4 GB, fastest); **Read directly** plays the file where it is.
4. For Indonesian, open **Translation Patch** on the start screen.
5. The first start picks settings for your phone. Change them any time in Settings, or in the game with Back or the gear button.

The app updates itself from this repository (Auto Update, or Settings › System › Check for Updates). If the game misbehaves, run **Verify Game File** from the start screen; a translated ISO counts as good.

## Moving from 1.x to 2.0

2.0 is signed with a new release key (agreed with the original developer). Android cannot install it over 1.x, and 1.x cannot update itself to it, so do this once:

1. In 1.x: **Settings › Save Data › Back Up**.
2. Uninstall 1.x.
3. Install 2.0, open it and choose your game file again.
4. Your save comes back by itself from `Basara2Heroes/Saves/Auto`. If it does not, use **Settings › Save Data › Import** with the backup.
5. For Indonesian, install the patch again from **Translation Patch**.

**Kept:** everything in `Basara2Heroes` (save backups, textures, mods, logs) and your game file. **Lost:** the unpacked game, the installed patch, the settings and the touch layout. Later updates install over 2.0 as usual. Test builds (`1.2.1-opt-…`) also need an uninstall before a release.

## Features

- **The whole game**: Story, Gaiden, Conquest, Tournament and Duel, with sound and saving. Menus in English and Indonesian.
- **Speed**: PGO-optimized build, native movie decoder (movies at 60 fps), Low-End and Ultra Low presets, resolution 0.5×–4×, FSR1 and SGSR, Frameskip, 30 FPS Lock, Dynamic Resolution. A device profile picks the settings on first start.
- **Picture**: Vulkan, WebGPU or OpenGL ES; Real Widescreen, Proportional HUD, Camera Distance and the Top-Down Camera; custom GPU drivers (Turnip, malisx2).
- **Controls**: touch controls with a layout editor (down to 0% opacity), tilt and touch camera. Gamepads: Xbox, PlayStation, Switch Pro, 8BitDo, clip-on and keyboard-mode pads, one player per pad, remapping, rumble, Controller Test. Tournament tag Swap (Swap button or R1 + R2).
- **Saves**: Back Up and Import (also a Wii `data.bin` or a Dolphin save), an automatic copy in `Basara2Heroes/Saves/Auto`, and save states (experimental, three slots in the pause menu).
- **Extras**: screen recorder (MP4 with sound), `.b2hmod` mods, texture packs and texture tools, Gecko codes, Verify Game File, performance overlay.

## Tested phones

<details>
<summary>Results from our phones and testers' logs (tap to open)</summary>

"Version" is the build it was last tested on; a phone not retested may run better now. Battle fps with the phone's own settings unless noted.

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

**PowerVR** (many MediaTek and Unisoc phones): faster shaders on B-Series in 2.0, still less tested. Use **Ultra Low** on the older Rogue GPUs.

| Phone | Chip / GPU | Android | Result | Version |
|---|---|---|---|---|
| Xiaomi with MT6855 | Dimensity (MT6855) / PowerVR BXM-8-256 | | GPU-limited at 2x; 1x–1.5x advised | 2.0 test |
| OPPO CPH2209 | Helio P90 / PowerVR GM9446 | 12 | about 30 fps | 1.2 test |
| OPPO CPH2239 | Helio G35 / PowerVR GE8320 | 11 | plays at 0.5x; CPU-limited | 2.0 test |
| Samsung SM-A045F | Helio G35-class / PowerVR GE8320 | 14 | runs, about 11 fps: its CPU is below what the game needs | 1.1 |

Your phone is not here, or runs differently? Send a Share Log, working or not.

</details>

## Saves, save states and mods

- The save lives in the app's storage and is copied to `Basara2Heroes/Saves/Auto` whenever it changes. **Back Up** writes a `.zip` to `Basara2Heroes/Saves`; copy it somewhere safe. **Import** accepts that `.zip`, a bare `basara2w.dat`, or a `data.bin` from a Wii or Dolphin; **Undo Last Import** reverts it.
- **Save states** (pause menu › Save State) are stored in `Basara2Heroes/States`. They load best in the scene they were made in, only in the app version that made them, and never in a LAN game. The game's own save is backed up before every load.
- **Mods** (`.b2hmod`) go in through **Textures and Mods** on the start screen; the top one wins. Texture packs live in `Basara2Heroes/Textures` and are ticked in Settings › Textures. Mods are made for the Japanese game; with the translation patch on, the mod's files win.

## Reporting a problem

Settings › System › **Help and Log** › **Share Log** makes one zip with the logs of the runs you pick, your device info and the last game file check. Send it with what you were doing to a [GitHub issue](../../issues), [Telegram](https://t.me/indonesiarecompcomunity) or [Discord](https://discord.gg/qcXXP7A2). For gamepad problems, add a copy from Settings › Controls › **Controller Test**.

---

## Bahasa Indonesia

Port tidak resmi *Sengoku Basara 2 Heroes* (Wii, NTSC-J, `RBSJ08`) untuk Android (arm64) dan Windows. Kode PowerPC game dikompilasi ulang ke C++ di PC lalu dibangun menjadi aplikasi native, jadi tidak ada emulasi di HP. Repositori ini **tidak berisi file game**: kamu butuh dump dari disk milikmu sendiri.

> [!IMPORTANT]
> **Versi 2.0 sudah rilis.** Dari 1.x perlu pasang ulang sekali, karena 2.0 ditandatangani dengan kunci baru. Backup save sebelum uninstall 1.x: lihat [Pindah dari 1.x ke 2.0](#pindah-dari-1x-ke-20).

**Unduh:** [rilis terbaru](../../releases/latest) · **Perubahan:** [CHANGELOG.md](CHANGELOG.md) · **Bantuan:** [Telegram](https://t.me/indonesiarecompcomunity) · [Discord](https://discord.gg/qcXXP7A2) · [Issues](../../issues)

### Cara mulai

Android 10 atau lebih baru, arm64. Vulkan disarankan; OpenGL ES tersedia sebagai renderer eksperimen.

1. Pasang APK hanya dari [Releases](../../releases/latest) repositori ini.
2. Buka aplikasi dan izinkan akses file.
3. Pilih dump game milikmu: `.iso`, `.rvz`, `.wbfs` atau `.nkit.iso` (Wii NTSC-J `RBSJ08`). **Ekstrak** membongkar sekali (sekitar 4 GB, paling cepat); **Baca langsung** memainkan file di tempatnya.
4. Untuk bahasa Indonesia, buka **Patch Terjemahan** di layar awal.
5. Start pertama memilih pengaturan sesuai HP. Ubah kapan saja di Pengaturan, atau saat main lewat tombol Back atau ikon gear.

Aplikasi meng-update dirinya dari repositori ini (Update Otomatis, atau Pengaturan › Sistem › Cek Update). Kalau game bermasalah, jalankan **Verifikasi File Game** dari layar awal; ISO terjemahan dianggap bagus.

### Pindah dari 1.x ke 2.0

2.0 ditandatangani dengan kunci rilis baru (sudah disetujui dev awal). Android tidak bisa memasangnya di atas 1.x, dan 1.x tidak bisa update sendiri ke 2.0, jadi lakukan sekali:

1. Di 1.x: **Pengaturan › Data Save › Backup**.
2. Uninstall 1.x.
3. Pasang 2.0, buka, lalu pilih file game lagi.
4. Save kembali sendiri dari `Basara2Heroes/Saves/Auto`. Kalau tidak, pakai **Pengaturan › Data Save › Impor** dengan file backup tadi.
5. Untuk bahasa Indonesia, pasang lagi patch dari **Patch Terjemahan**.

**Tetap ada:** semua isi `Basara2Heroes` (backup save, tekstur, mod, log) dan file game kamu. **Hilang:** game hasil ekstrak, patch yang terpasang, pengaturan dan layout tombol sentuh. Update berikutnya terpasang di atas 2.0 seperti biasa. Build tes (`1.2.1-opt-…`) juga harus di-uninstall dulu sebelum memasang rilis.

### Fitur

- **Seluruh game**: Story, Gaiden, Conquest, Tournament dan Duel, dengan suara dan save. Menu bahasa Inggris dan Indonesia.
- **Kecepatan**: build teroptimasi PGO, decoder video native (video 60 fps), preset Low-End dan Ultra Low, resolusi 0.5×–4×, FSR1 dan SGSR, Frameskip, 30 FPS Lock, Dynamic Resolution. Profil HP memilih pengaturan di start pertama.
- **Gambar**: Vulkan, WebGPU atau OpenGL ES; Real Widescreen, HUD Proporsional, Jarak Kamera dan Kamera Top-Down; driver GPU custom (Turnip, malisx2).
- **Kontrol**: kontrol sentuh dengan editor tata letak (opasitas sampai 0%), miring dan kamera sentuh. Gamepad: Xbox, PlayStation, Switch Pro, 8BitDo, pad jepit dan pad mode keyboard, satu pemain per pad, atur ulang tombol, getar, Tes Kontroler. Tukar karakter di Turnamen tag (tombol Tukar atau R1 + R2).
- **Save**: Backup dan Impor (juga `data.bin` dari Wii atau save Dolphin), salinan otomatis di `Basara2Heroes/Saves/Auto`, dan save state (eksperimen, tiga slot di menu jeda).
- **Tambahan**: perekam layar (MP4 bersuara), mod `.b2hmod`, paket tekstur dan alat tekstur, kode Gecko, Verifikasi File Game, overlay performa.

### Save, save state dan mod

- Save disimpan di penyimpanan aplikasi dan disalin ke `Basara2Heroes/Saves/Auto` setiap berubah. **Backup** menulis `.zip` ke `Basara2Heroes/Saves`; simpan salinannya di tempat aman. **Impor** menerima `.zip` itu, `basara2w.dat`, atau `data.bin` dari Wii atau Dolphin; **Batalkan Impor Terakhir** mengembalikannya.
- **Save state** (menu jeda › Simpan State) disimpan di `Basara2Heroes/States`. Paling baik dimuat di adegan tempat dibuat, hanya di versi aplikasi yang membuatnya, dan tidak di game LAN. Save game dibackup dulu setiap kali memuat.
- **Mod** (`.b2hmod`) dipasang lewat **Tekstur dan Mod** di layar awal; yang paling atas menang. Paket tekstur ada di `Basara2Heroes/Textures` dan dicentang di Pengaturan › Tekstur.

### Lapor masalah

Pengaturan › Sistem › **Bantuan dan Log** › **Bagikan Log** membuat satu zip berisi log, info HP dan hasil cek file game terakhir. Kirim bersama penjelasan apa yang sedang kamu lakukan ke [GitHub issue](../../issues), [Telegram](https://t.me/indonesiarecompcomunity) atau [Discord](https://discord.gg/qcXXP7A2). Untuk masalah gamepad, sertakan juga salinan dari Pengaturan › Kontrol › **Tes Kontroler**.

---

## For developers

<details>
<summary>Building</summary>

Requires Windows, .NET 8, llvm-mingw in `third_party/llvm-mingw` (Windows build) and Android NDK 28.2 (fetched by `tools/setup-android.ps1`).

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

</details>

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
