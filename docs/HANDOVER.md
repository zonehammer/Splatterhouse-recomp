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
- Only `__savegprlr_14`/`__restgprlr_14` are out of line (0x829B55C0 / 0x829B5610).
  FPR/VMX saves are inlined: do **not** give fpr/vmx helper addresses.
- XenonAnalyse finds **none** of the 372 jump tables (reordered addi/rlwinm, nops between).
  Use `tools/sh_find_jumptables.py --overrides config/Splatterhouse_switch_overrides.toml`.
  Bink's code sits above the main `.text` (0x82F659xx..0x82F75xxx): its tables are needed for
  the logo movie.
- `bdzlr` was treated as an unconditional return: the game's memset (0x829B5BA0) lost its
  tail bytes. Pinned in the config; check our fallthrough fix covers it as well.
- Their XenonRecomp patch (`patches/reference/xenonrecomp-splatterhouse-pc.patch`) applies
  cleanly on top of ours, but 18 instructions are then handled twice (duplicate `case`s:
  ADDC, ADDME, BDNZT, BDZF, EQV, FRSQRTE, LVEHX, MULHD, STFDUX, SUBFZE, VADDSWS, VCFPUXWS128,
  VCTUXS, VPKSWSS128, VSEL128, VSLO, VSLO128, VSUBSHS). Merge in phase 3: keep ours where
  both exist (ours tests the right CR bit for BDZF/BDNZT), take theirs for integer divide
  results (0 on divide by zero), eieio/lwsync/sync fences, db16cyc as a host yield, traps
  (tw/twi/td/tdi) and the instructions we lack.
- KeTimeStampBundle import slot 0x82000800 must be bound: the game's ms clock reads it.
- 60 FPS: the game paces itself at 30; some systems misbehave at 60. 0c0de uses the
  xenia-canary game-patches 60 FPS patch (author illusion).

## Next (phase 2 onward)

1. `prepare_game.py` on the ISO, `xex_unpack.py`, check MZ and the sections.
2. Run `sh_find_jumptables.py` on the image, write `config/Splatterhouse_switch_tables.toml`.
3. Find setjmp/longjmp with `find_helpers.py`; confirm the gprlr helpers.
4. Merge the XenonRecomp patches (above), recompile, aim for zero warnings.
