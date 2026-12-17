# Changelog

## 2.0.1 (2026-12-17, hotfix)

### Fixed
- Android 10: the app no longer closes when it looks for the game file (at the first start and after allowing file access).
- The start screen and the launcher's pages turn with the phone: portrait or landscape, following Auto-rotate. When the game only passes through (Restart, an update check, a save import) the screen stays landscape.
- PowerVR Rogue phones (Helio P22, P35, G35 and others): the touch controls and the game's menus are drawn without the GPU, after the phone's GPU driver crashed while drawing them in a long session.

### Diperbaiki
- Android 10: aplikasi tidak lagi tertutup saat mencari file game (di start pertama dan setelah mengizinkan akses file).
- Layar awal dan halaman launcher mengikuti rotasi HP: portrait atau landscape, sesuai Rotasi Otomatis. Saat game hanya lewat sebentar (Restart, cek update, impor save) layar tetap landscape.
- HP PowerVR Rogue (Helio P22, P35, G35 dan lainnya): tombol sentuh dan menu game digambar tanpa GPU, setelah driver GPU HP crash saat menggambarnya di sesi yang lama.

## 2.0 (2026-12-17)

> [!IMPORTANT]
> **2.0 is signed with a new key.** Android cannot install it over 1.x, and 1.x cannot update itself to it. Do this once:
> 1. In 1.x: **Settings › Save Data › Back Up** (your save goes to `Basara2Heroes/Saves`).
> 2. Uninstall 1.x.
> 3. Install 2.0 (the APK below), open it and choose your game file again. *Read directly* mode plays the ISO/RVZ where it is, without the 4 GB extraction.
> 4. Your save comes back by itself from `Basara2Heroes/Saves/Auto`; if not, **Settings › Save Data › Import** the backup.
> 5. Using the Indonesian translation? Install it again from **Translation Patch** on the start screen.
>
> Kept: everything in `Basara2Heroes` (save backups, textures, mods, logs, patch files). Gone with the old app: the unpacked game, the installed patch and the settings. From 2.0 on, updates install over it again as before.

Everything since 1.2.1-hotfix:

### New
- Save states (experimental): Save State in the pause menu, three slots with Save, Load, Delete and Rename.
- Built-in screen recorder: Record in the pause menu saves an MP4 with sound to Movies/Basara2Heroes.
- Mods: install .b2hmod mods and texture packs from Textures and Mods; texture tools save the textures on screen, reload them and import .zip packs.
- Gecko codes in Settings > Cheats (experimental): paste them or import .ini, .txt or .gct files.
- The Indonesian translation patch installs and updates from the start screen (Translation Patch).
- WBFS and NKit game files can be played directly, and ISO and RVZ files read faster.
- Verify Game File (start screen and Settings > System): checks an ISO, RVZ, WBFS, NKit or unpacked game block by block; a translated ISO counts as good, a damaged or cut-short one is named with the file and place.
- Many more gamepads work: Xbox, PlayStation, Switch Pro, 8BitDo, clip-on pads, pads in keyboard mode and phone game-mode pads; each pad gets its own player, and keeps it when it reconnects.
- Controller Test, Button Labels (Xbox / PlayStation / Nintendo), Game Rumble and Gamepad Plays Player 2 in Settings > Controls.
- Tournament played alone with a tag team: a Swap button (and R1 + R2 on a gamepad) changes to your other hero.
- Camera Distance and the Top-Down Camera stay through the heroes' skills (Keep Camera in Skills).
- Proportional HUD (Display, off by default): the HUD, text and menus keep their shape on wide screens, enemy gauges and effects stay over their characters, and character select, Gaiden, the loot board and the gallery are laid out for it.
- New start screen, settings and pause menu: START always in reach, settings as a list on a phone and two panes on a tablet, one-line help with ? for the rest, Save State and Record one tap away.
- The launcher is landscape like the game, so the screen no longer turns on the way in and out of the game.
- Touch controls: opacity down to 0% (invisible but still working; the menu button stays visible), and new default places on wide screens (d-pad and right stick in the side bands, the system buttons at the top centre).
- Opened from RecompLauncher, the app leaves updates to it.

### Faster and fixed
- The opening and the title screen's movie run at 60 fps: the video decoder now runs natively.
- Faster battles: character animation, the renderer and the game code (optimised with profiles from four phones) take less time; GX Thread turns on by itself on phones with only little cores.
- PowerVR B-Series phones draw with the faster float shaders; the first start after the update builds them one at a time.
- Less GPU work on every phone: effect passes drawn only where needed, no full-size snapshot before the screen, FSR drawn by the presentation pass, unused depth not stored; a shader cache comes with the app.
- A game file that fails to read while playing ends the game with a message naming the file, instead of freezing.
- Reset and Clear no longer removes the translation patch, mods and Gecko codes; Display Resolution applies at once; several settings' Restart marks corrected.
- Translation patches whose files are larger than the disc's original files load correctly.

### Known
- Save states load best in the same scene they were made in, and are off in LAN games.

---

## Bahasa Indonesia

> [!IMPORTANT]
> **2.0 ditandatangani dengan kunci baru.** Android tidak bisa memasangnya di atas 1.x, dan 1.x tidak bisa meng-update dirinya ke 2.0. Lakukan sekali:
> 1. Di 1.x: **Pengaturan › Data Save › Backup** (save tersimpan di `Basara2Heroes/Saves`).
> 2. Uninstall 1.x.
> 3. Pasang 2.0 (APK di bawah), buka, lalu pilih file game lagi. Mode *Baca langsung* memainkan ISO/RVZ di tempatnya, tanpa ekstrak 4 GB.
> 4. Save kembali sendiri dari `Basara2Heroes/Saves/Auto`; kalau tidak, **Pengaturan › Data Save › Impor** cadangannya.
> 5. Pakai patch terjemahan Indonesia? Pasang lagi dari **Patch Terjemahan** di layar awal.
>
> Yang tetap ada: semua isi `Basara2Heroes` (cadangan save, tekstur, mod, log, file patch). Yang hilang bersama aplikasi lama: game hasil ekstrak, patch yang terpasang dan pengaturan. Mulai 2.0, update kembali terpasang langsung seperti biasa.

Semua perubahan sejak 1.2.1-hotfix:

### Baru
- Save state (eksperimen): Simpan State di menu jeda, tiga slot dengan Simpan, Muat, Hapus dan Ganti Nama.
- Perekam layar bawaan: Rekam di menu jeda menyimpan MP4 bersuara ke Movies/Basara2Heroes.
- Mod: pasang mod .b2hmod dan paket tekstur dari Tekstur dan Mod; alat tekstur menyimpan tekstur di layar, memuat ulang, dan mengimpor paket .zip.
- Kode Gecko di Pengaturan > Cheat (eksperimen): tempel atau impor file .ini, .txt atau .gct.
- Patch terjemahan Indonesia bisa dipasang dan diperbarui dari layar awal (Patch Terjemahan).
- File game WBFS dan NKit bisa langsung dimainkan, dan ISO serta RVZ terbaca lebih cepat.
- Verifikasi File Game (layar awal dan Pengaturan > Sistem): memeriksa ISO, RVZ, WBFS, NKit atau game hasil ekstrak blok demi blok; ISO terjemahan dianggap bagus, yang rusak atau terpotong disebutkan file dan letaknya.
- Jauh lebih banyak gamepad yang jalan: Xbox, PlayStation, Switch Pro, 8BitDo, pad jepit, pad mode keyboard dan pad mode game HP; tiap pad mendapat pemainnya sendiri dan tetap saat tersambung ulang.
- Tes Kontroler, Label Tombol (Xbox / PlayStation / Nintendo), Getar Game dan Gamepad Jadi Pemain 2 di Pengaturan > Kontrol.
- Turnamen yang dimainkan sendiri dengan tim tag: tombol Tukar (dan R1 + R2 di gamepad) berganti ke hero yang lain.
- Jarak Kamera dan Kamera Top-Down tetap saat skill hero (Kamera Tetap saat Skill).
- HUD Proporsional (Tampilan, mati secara bawaan): HUD, teks dan menu tetap pada bentuknya di layar lebar, bar musuh dan efek tetap di atas karakternya, dan pilih karakter, Gaiden, papan rampasan serta galeri ditata untuknya.
- Layar awal, pengaturan dan menu jeda baru: START selalu terjangkau, pengaturan berupa daftar di HP dan dua panel di tablet, bantuan satu baris dengan ? untuk sisanya, Simpan State dan Rekam sekali ketuk.
- Launcher sekarang landscape seperti game, jadi layar tidak berputar lagi saat masuk dan keluar game.
- Kontrol sentuh: opasitas sampai 0% (tak terlihat tapi tetap berfungsi; tombol menu tetap terlihat), dan posisi bawaan baru di layar lebar (d-pad dan stik kanan di pita samping, tombol sistem di tengah atas).
- Bila dibuka dari RecompLauncher, aplikasi menyerahkan update kepadanya.

### Lebih cepat dan perbaikan
- Video pembuka dan video layar judul berjalan 60 fps: decoder video sekarang native.
- Battle lebih cepat: animasi karakter, renderer dan kode game (dioptimasi dengan profil dari empat HP) makan waktu lebih sedikit; GX Thread menyala sendiri di HP yang semua intinya kecil.
- HP PowerVR B-Series menggambar dengan shader float yang lebih cepat; start pertama setelah update membangunnya satu per satu.
- Kerja GPU lebih ringan di semua HP: pass efek hanya digambar di bagian yang perlu, tanpa snapshot layar penuh, FSR digambar oleh pass presentasi, depth yang tak terpakai tidak disimpan; cache shader ikut dalam aplikasi.
- File game yang gagal dibaca saat bermain mengakhiri game dengan pesan yang menyebut filenya, bukan membeku.
- Reset dan Bersihkan tidak lagi menghapus patch terjemahan, mod dan kode Gecko; Resolusi Layar langsung berlaku; tanda Restart di beberapa pengaturan dibetulkan.
- Patch terjemahan yang filenya lebih besar dari file asli disk dimuat dengan benar.

### Diketahui
- Save state paling baik dimuat di adegan tempat dibuat, dan mati di game LAN.

Port by xu@shiinobu · hikki@datfooldive · optimized Android build by DeZer04.

Earlier versions: [Releases](../../releases) and the app's What's New.
