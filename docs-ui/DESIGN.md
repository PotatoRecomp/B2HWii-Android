# B2H Android UI: design spec (wt21 ui-redesign)

Scope: the launcher (start screen), launcher Settings and Help, the in-game pause menu, the in-game
settings, sheets/dialogs and the touch layout editor. All views stay code-built (Look / Ui / SettingsMenu /
Sheet); no XML.

## 1. Visual language

Identity kept: ink background, crimson for the one action that matters, gold for focus and accents, washi
text, the Shippori / Zen Kaku / Yuji fonts, a kanji touch per screen. What changes is the amount: calmer,
fewer edges and fewer colours per screen.

| Token | Use |
|---|---|
| INK `#0B0908` | page |
| PANEL `#16110F` / PANEL_HI `#1E1714` | cards, rows that are buttons, sheets |
| BORDER `#3A2E22`, RULE `#2A211B` | card edges, lines between rows |
| CRIMSON + GOLD edge | the single primary action of a screen (Start, Resume, a sheet's confirm) |
| GOLD / GOLD_LIGHT | focus ring, values, icons, the RESTART tag |
| WASHI / TEXT2 / MUTED | title / secondary / help text |
| ERROR, OK | problems, ready state |

Type scale (sp): page title 22 (Shippori), section label 12 bold muted, row title 15 bold, value 14 bold
gold-light, one-line help 12.5 muted, details 13 text2.

Rules
- One primary (crimson) button per screen; everything else is a panel row/tile or an outline button.
- Every control touches 48 dp or more; a gamepad's focus is a 2 dp gold ring on every focusable view.
- Help text: one line (the first sentence) under the name, a "?" opens the rest in place; a gamepad on a
  row opens it as well. The expanded state survives the redraw after a change.
- Back is always the same: system Back, the header's back arrow and B on a pad go one level up
  (detail -> list -> start screen; settings -> pause -> game).
- Messages that matter stay on screen as an inline notice (no toast over the main actions).

## 2. Launcher (turns with the phone: in landscape the banner, title and START form a left column and the rest scrolls on the right; portrait is the stack below)

```
+--------------------------------------+
| [banner: 蒼  art  紅]   (≈20% height)  |
|--------------------------------------|
| 戦国BASARA2 英雄外伝                    |
| Sengoku BASARA 2 Heroes      v1.2.x  |
|                                      |
| (!) The game closed unexpectedly  [×]|   <- inline notice, only when needed
|     low memory · Share Log           |
|                                      |
| +- GAME ---------------------------+ |
| | (✓) Ready to play          Change| |   <- one card, two rows, each a button
| |     RBSJ08 · driver System       | |
| |----------------------------------| |
| | 文  Translation patch      Change| |
| |     Full Patch Indo v0.99.1      | |
| |----------------------------------| |
| | ◎  Verify Game File        Verify| |   <- only with a game; the last result
| |     Good: the original disc · 17 Dec| |
| +----------------------------------+ |
|                                      |
| [⚙ Settings      ][💾 Save Data     ] |   <- 2x2 tiles: icon, name, one line
| [🖼 Mods/Textures ][📄 Help and Log  ] |
|                                      |
|  Updates · What's New · Credits      |   <- 48 dp text buttons
|--------------------------------------|
| ##########  出陣 START GAME  ######### |   <- pinned bottom bar, always visible
|  (A) Choose  (B) Back  (START) Play  |   <- only with a pad
+--------------------------------------+
```

- START is pinned at the bottom (thumb reach, never scrolled away, nothing overlays it); it reads
  CHOOSE GAME FILE / CHECKING… / STARTING… as the state changes.
- Game and patch status share one card; the whole row is the button. Its third row, Verify Game File (GameCheck),
  shows while there is a game: the last check's result under it (red when it found a problem), a tap checks again
  in a progress sheet with Cancel, and the result sheet says what to do (Choose Game File, Reinstall Patch).
- The crash / renderer-fallback / GPU-lost / Low-End messages become dismissible notices under the title.

## 3. Settings

Portrait phone: list -> detail. Wide (≥ 600 dp, tablet or landscape): two panes.

```
List                                   Detail
+--------------------------------+     +--------------------------------+
| <  Settings               設定 |     | <  Graphics               画質 |
|--------------------------------|     |--------------------------------|
| [表示] Display               > |     | Upscaler                    (?)|
|        Picture, resolution     |     | Keeps a low-res picture sharp… |
| [画質] Graphics              > |     | [Off][FSR Light][FSR Full][SGSR]|
|        Sharpness, renderer     |     |--------------------------------|
| [性能] Performance           > |     | Graphics Compatibility RESTART |
| [操作] Controls              > |     | Fixes for phone GPUs…       (?)|
| [記録] Save Data             > |     | [Auto][On][Off]                |
| [秘技] Cheats                > |     |--------------------------------|
| [絵]   Textures              > |     | V-Sync                    [==o]|
| [系統] System                > |     | Frames go out in step…      (?)|
+--------------------------------+     |--------------------------------|
                                       | Saved automatically · RESTART = |
                                       | next start         (L/R) Category|
                                       +--------------------------------+

Wide / landscape (launcher on a tablet, and the in-game settings):
+-----------------+--------------------------------------------+
| < Settings  設定 | Graphics  Sharpness, renderer…   (L/R)(B) |
|-----------------|--------------------------------------------|
|[表示] Display    | Upscaler                     [Off][FSR..] |
|[画質] Graphics ◀ | Keeps a low-res picture sharp…         (?) |
|[性能] Performance| Texture Detail          [Orig][Sharp][..] |
| ...  (48 dp)    | ...                                        |
|                 | Saved automatically · 2 waiting  [Restart] |
+-----------------+--------------------------------------------+
```

- Rows: name (+ RESTART tag), one-line help, control beside the name when it fits (switch, small button,
  short choice), under it otherwise (long choices, sliders). Disabled rows dim and say why in one line.
- No sideways tab strip any more. L1 / R1 still step categories in the detail and in two panes.
- Opening Save Data or Textures from a tile goes straight to that detail; Back then returns there.

## 4. Pause menu (landscape)

```
+---------------------------------------------------------------------+
| 一時停止                                    (A) Select (B) Resume (L/R)|
| Paused                                                              |
| +------------------------------+  +-------------------------------+ |
| | ▶  RESUME               再開 |  | Quick Settings  Applies at once| |
| +------------------------------+  |-------------------------------| |
| | 💾 Save State | ● Record     |  | Camera Distance      ‹ 2x ›   | |
| +--------------+---------------+  | Render Resolution ‹ 1.5x 720p›| |
| | ⚙ Settings   | ✥ Edit Layout |  | 30 FPS Lock              [o=] | |
| +--------------+---------------+  | Performance Overlay      [=o] | |
| [↻ Restart (2)] [⇥ Leave LAN] [⏻ Quit]| Touch Opacity        ‹ 60% › | |
| +------------------------------+  +-------------------------------+ |
+---------------------------------------------------------------------+
```

- Resume is the big crimson button (56 dp); Save State, Record, Settings and Edit Layout are one tap
  each in a 2 x 2 grid; Restart / Leave LAN / Quit sit in a quieter outline row (Quit in red).
- Quick Settings are the ones changed mid-battle, each applied at once, each one line (‹ value ›
  steppers and switches) so five fit a 360 dp tall phone.

## 5. Sheet / dialog

```
Portrait: bottom sheet                 Landscape: centred card, ≤ 520 dp
+--------------------------------+     +-----------------------------+
|              ----              |     | Restart                     |
| Restart                        |     | Restart the game? Progress  |
| Restart the game? Progress …   |     | since your last save is …   |
| • Real Widescreen: on → off    |     |                             |
|                                |     |       [ Cancel ] [#Restart#]|
| [ Cancel ]        [##Restart##] |     +-----------------------------+
+--------------------------------+
```

- Two or three short buttons share one row (confirm on the right, crimson); long or described buttons
  stack full width. Landscape sheets are centred so a short screen keeps the content visible.

## 6. Layout editor

The panel takes the same language: panel colour, gold focus, 48 dp − / + and chips, Save as the crimson
primary, Cancel as outline. Opacity can still go to 0 %: then the controls vanish in play but the gear
stays as a faint outline with a 48 dp hit area, so the menu is always reachable.
