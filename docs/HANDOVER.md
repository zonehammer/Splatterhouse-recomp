# Splatterhouse Recompiled: handover notes

Short name **SH** (`GAME_SH`, `SH_*` switches, `splatterhouse.log`, `splatterhouse.ini`).
Started from Fracture Recompiled (zonehammer/fracture-recomp, commit 2feab30) following
the new-recomp playbook. Other games' hooks stay compiled out behind their `GAME_*` macros.

## The disc and executable

- Disc: *Splatterhouse (USA, Europe) (En,Fr,De,Es,It).iso*, 7,838,695,424 bytes,
  SHA-256 `4e7f2fcd82498a780fba0ecdac7df294f1a50b6b64b2d997c592cbe7334862e1`.
  XDVDFS partition at 0xFD90000 (XGD2), 10,830 files, 5.44 GB.
- `default.xex`: 17,281,024 bytes, SHA-256
  `3c02822548dda4c34949e6514c9ed7cfd7ae733389ed1cbdd8a2b6a814d7a635`.
  Title ID `4E4D07F0`, media ID `6668E457`, version 3 (base version 3),
  image 0x12C0000 bytes at 0x82000000, PE timestamp 0x4CB38116.
- splatterhouse-PC develops against a dump of the same size with another SHA-256
  (`303fa982...`) but the same title ID, media ID and XEX version: the same executable,
  so its addresses apply here. Checked on the decrypted image: the gprlr helpers are at
  0x829B55C0 / 0x829B5610 as they say.
- Decrypted image (encryption 1, compression 1 = basic): MZ, SHA-256 `1d4c839b...c064a`.
  Sections: .rdata 0x82000600, .pdata 0x821BAE00, BINKCONS 0x82206A00, .text 0x82210000
  (0xD55908), BINK 0x82F65A00 (0xFE18, more code), .data 0x82F80400, .tls 0x831FD000,
  .idata 0x83220000.

## Existing Splatterhouse ports (surveyed 2026-12-11)

| Project | Approach | Licence | What we use |
|---|---|---|---|
| [mattfj10/splatterhouse-PC](https://github.com/mattfj10/splatterhouse-PC) | XenonRecomp at the same base commit as ours (ddd128b), own Linux/Vulkan runtime; reaches level 1 | MIT | Config (gprlr helpers, 67 function extents), jump-table finder and overrides, XenonRecomp patch, engine notes |
| [0c0de/splatterhouse-decomp](https://github.com/0c0de/splatterhouse-decomp) | ReXGlue SDK, D3D12; playable end to end, 60 FPS, DLC, ultrawide | none (all rights reserved) | Facts only: what to hook and where; no code |
| [Pa3uk/Splatterhouserecomp](https://github.com/Pa3uk/Splatterhouserecomp) | Binary releases only | none | Nothing |

Key facts from splatterhouse-PC:

- Engine: Gamebryo 2.5, Havok 5.5, Scaleform GFx 2.2, Wwise (XMA), Bink, NavPower.
  (0c0de's notes call it Unreal Engine 3; that is a template guess, the strings say Gamebryo.)
- Register helpers: all eight are out of line and called (gpr 17,951 calls, fpr 1,866,
  vmx 54): gprlr 0x829B55C0/0x829B5610, fpr 0x829B6370/0x829B63BC, vmx 0x829B6D40/0x829B6FD8,
  vmx_64 0x829B6DD4/0x829B706C. splatterhouse-PC says fpr/vmx are inlined: its one-instruction
  patterns hit inlined copies first. setjmp 0x829BAC80, longjmp 0x829BAF50.
- XenonAnalyse finds **none** of the 372 jump tables (reordered addi/rlwinm, nops between).
  `config/Splatterhouse_switch_tables.toml` comes from `tools/sh_find_jumptables.py
  --overrides config/Splatterhouse_switch_overrides.toml`; our `find_jump_tables.py` finds
  369 of them independently with identical labels. Bink's code sits above the main `.text`
  (BINK section 0x82F65A00): its tables are needed for the logo movie.
- `bdzlr` was treated as an unconditional return: the game's memset (0x829B5BA0) lost its
  tail bytes. Pinned in the config.
- XenonRecomp patch: splatterhouse-PC's fixes merged into `patches/xenonrecomp-sh.patch`
  (integer divides give 0 on divide by zero, eieio/lwsync/sync fences, db16cyc as a host
  yield (`ppc_yield_hint`), tw/twi/td/tdi traps call `ppc_trap` (runtime/src/kernel/traps.cpp),
  lhbrx, lwaux, vrlw, vsubuws, vminuw, vmaxuw and more). Where both patches handled an
  instruction, ours was kept (ours tests the right CR bit for BDZF/BDNZT).
- Recompile result: 57,896 functions, 0 unknown instructions, 0 "// ERROR" (after 25
  fix_switch_bounds.py extents), 59 "falls through" (the fix at work), 1,409 trap sites.
  All 231 generated files pass a clang syntax check. 159 "Unable to decode" warnings are
  data at the end of .text (0x82F65664..0x82F65908, no .pdata): harmless.
- KeTimeStampBundle import slot 0x82000800 must be bound: the game's ms clock reads it.
- 60 FPS: the game paces itself at 30; some systems misbehave at 60. 0c0de uses the
  xenia-canary game-patches 60 FPS patch (author illusion).

## Next

1. First Windows build on Robert's PC (Setup or build.py), then boot logs (phase 4).
2. Bind KeTimeStampBundle and the other kernel variables; implement imports as the log asks.

## F1 menu and launcher look

`launcher/gore.h` (on `launcher/blood.h`) paints the stone, dripping letters, bone, health-bar sliders and eyes in code
(nothing from the game's files) and holds the layout both menus share; the F1
menu (`DrawSettings` in `runtime/src/gpu/xenia_bridge.cpp`) and the launcher (`launcher/blood_ui.h`) both draw with it.
Positions are on a 1920 x 1080 page, scaled to the window. The F1 menu moves the controller's cursor itself
(`FeedPad`, `Stop()`): call `Stop()` after any new control that isn't a `Row...` one. `SH_MENU_TRACE=1` logs
"F1 cursor: section / option"; drive it with `SH_AUTOPRESS` (see `input.cpp`: `MENU`, `TAP:DOWN:0.3`, `PROMPTS:1`).
Launcher: `--snapshot file.png <section> <row>` saves a picture, and `LAUNCHER_TEST_SCREEN=1280x672@150` (work area @
Windows scaling in percent) makes it lay itself out for that screen.

## Mask maker

A page of the launcher: `launcher/maskmaker.h` (window), `maskpaint.h` (3D view, brush, pictures), `maskfile.h` (the
models). Saves go to the DLC folder as `CUSTOMMASKnn` packs; what is needed to change one later is in `game/hdd/masks`.
- Mask NIFs come big endian (most) or little endian (skull, muertos). Textures: DXT1, linear in `NiPixelData`,
  Xenos-tiled in `NiPersistentSrcTextureRendererData`. Repainted ones are always written as `NiPixelData`.
- The disc's packed files (0FF512ED): at 12, block count << 6 (24 bits); from 16, 20 bits for each block's unpacked size;
  header rounded up to 4 bytes. Each 32 KB of the file is its own LZX stream (17-bit window) of [u16 size][data] chunks.
- The game's mask screen (`runtime/src/sh_maskmenu.cpp`): its movie gets corrected on the way in, and its list of the disc's
  own mask gets the end it lacked (DLC sometimes missing until the screen was opened again).
- The game stops opening DLC at 15 entries (its own mask, then each `TexturePack` and `Level` of every pack, by folder name).

## Rick's look

The mask maker's page with `rick` on (`launcher/maskmaker.h`): it paints Rick's own model, several textures at once
(`mask::Sheet` in maskpaint.h). `launcher/rickfile.h` has his textures, where skin is on them, the paint file and the
repainting; `runtime/src/sh_rick.cpp` uses it when the game opens one of his models.

- The launcher saves only the paint and colours, `<hdd>\rick\rick.paint`. The game makes copies of rick.nif,
  weapon_rick_arm_left.nif, rick_gorebody.nif and every dlc_heads\*.nif (the neck) in `<hdd>\rick\game`, made anew when
  the paint or the file changes. Log: "Rick's look: made ...". Not in it: mirrorrick.nif (the evil Rick).
- Textures are known by name (rick_body_base ..), the same in all files but sometimes another size. Copies keep the
  tiled layout: only DXT1 blocks that differ are written, in every mip. Tiled mips are each padded to 32 x 32 blocks;
  those of 16 pixels and less share one tile (`Rick::Levels`). The file's own mip offsets are the unpadded ones.
- Vertices of 80 bytes have a second place in a picture before the position; the first is the colours'.
- rick_armr.nif has another layout under the same texture name; the game never opened it in any log.
