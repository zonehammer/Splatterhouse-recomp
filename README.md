<p align="center"><img src="docs/banner.jpg" alt="Splatterhouse Recompiled" width="100%"></p>

<h1 align="center">Splatterhouse Recompiled</h1>

<p align="center">A native Windows port of <b>Splatterhouse</b> (Xbox 360, 2010), built from your own disc.</p>

<p align="center">
  <a href="https://github.com/zonehammer/splatterhouse-recomp/releases/latest"><img src="https://img.shields.io/github/v/release/zonehammer/splatterhouse-recomp?label=release&color=b01010" alt="Latest release"></a>
  <a href="https://github.com/zonehammer/splatterhouse-recomp/actions/workflows/windows.yml"><img src="https://img.shields.io/github/actions/workflow/status/zonehammer/splatterhouse-recomp/windows.yml?branch=main&label=build" alt="Build status"></a>
  <img src="https://img.shields.io/badge/Windows-10%20%7C%2011-3a3a3a" alt="Windows 10 and 11">
  <a href="LICENSE"><img src="https://img.shields.io/badge/licence-MIT-d8c8a0" alt="MIT licence"></a>
</p>

<p align="center">
  <a href="https://github.com/zonehammer/splatterhouse-recomp/releases/latest"><b>Download</b></a> ·
  <a href="#screenshots">Screenshots</a> ·
  <a href="#what-the-port-adds">What it adds</a> ·
  <a href="#installing-windows-1011-64-bit">Installing</a> ·
  <a href="https://github.com/zonehammer/splatterhouse-recomp/issues">Report a problem</a>
</p>

> [!IMPORTANT]
> **This repository contains no game data.** You need your own copy of Splatterhouse for Xbox 360
> (title ID `4E4D07F0`). Setup extracts your disc and builds the game on your PC.

**Playable from start to finish**, at up to 360 FPS, in widescreen or ultrawide, with a controller or
keyboard and mouse. And you can repaint Rick and his masks.

## Screenshots

<p align="center"><img src="docs/screenshots/berserker.jpg" alt="Rick in his Berserker form, surrounded by monsters in the mansion" width="100%"></p>

**Customise Game: make Rick and his masks your own**

| Rick's look | Mask maker |
|:---:|:---:|
| <img src="docs/screenshots/ricks-look.jpg" alt="Rick's look: Rick with recoloured skin and purple jeans"> | <img src="docs/screenshots/mask-maker.jpg" alt="Mask maker: a hockey mask painted with stripes and stars"> |

<p align="center"><img src="docs/screenshots/mask-ideas.jpg" alt="Two masks, each in its original colours, red, green, hand painted, and blue with stickers" width="90%"><br><sub>Two of the game's masks, dyed, painted and with pictures added (previews made outside the game).</sub></p>

**Launcher**

| General | Graphics |
|:---:|:---:|
| <img src="docs/screenshots/launcher-general.jpg" alt="Launcher, General page"> | <img src="docs/screenshots/launcher-graphics.jpg" alt="Launcher, Graphics page"> |

**Button prompts that match what you play with**

<p align="center"><img src="docs/screenshots/button-prompts.png" alt="The game's button icons for Xbox, PlayStation, and keyboard and mouse" width="80%"></p>

## What the port adds

| | |
|---|---|
| **Frame rate** | 30 up to 360 FPS, or uncapped (the original runs at 30), at the right game speed. Menus and videos stay at 30 |
| **Resolution** | 720p, 1440p or 4K |
| **Widescreen and ultrawide** | Fills 21:9 and 32:9 screens without stretching; the HUD stays 16:9 |
| **Field of view** | 50 to 250% of the game's own |
| **Rick's look** | Recolour Rick's skin, jeans and shoes, paint on him, or give him a tattoo from a picture |
| **Mask maker** | Dye a mask, paint on it in 3D or put your own picture on it, then pick it in the game |
| **DLC and the PS3 mask** | Add your own survival arenas and extra masks, and the PS3 version's exclusive mask from your own disc |
| **Picture** | FXAA and SMAA, AMD FSR and CAS, NVIDIA NIS, 16x texture filtering, brightness, contrast, gamma and colour |
| **Screen filters** | Gritty grain, Horror, Comic, Old film and CRT, with a strength slider |
| **Controls** | Controllers, or keyboard and mouse with your own key bindings |
| **Button prompts** | Xbox, PlayStation or keyboard / mouse, picked automatically or by you |
| **Handhelds** | A one-press preset for ROG Ally-class handhelds: 720p with FSR and a smooth 40 FPS |
| **Launcher and F1 menu** | In the game's own style; both work with a controller (Back + Start opens the F1 menu) |
| **Cheats** | God mode, off by default |
| **Saves** | Backed up when you start the game; import them from Xenia or another PC |
| **Achievements** | Pop-ups in the game and a list in the launcher |
| **Languages** | English, German, French, Spanish and Italian menus and subtitles |

## What's new in 1.2.0

- **Make the game your own.** The launcher's new **Customise Game** section has a [mask maker](#mask-maker) (dye, paint or put a picture on a mask) and [Rick's look](#ricks-look), which does the same for Rick himself.
- **The launcher and F1 menu redrawn again.** Cracked stone, wet dripping headings, bone spikes, sliders like the game's own health bar and the mask's eyes for On / Off, with the sections down the left. Both use the same layout. A splash picture shows while the game starts.
- **High frame rates.** Left/right camera turning is as fast at 60 or 120 FPS as at 30, and the game no longer runs in fast forward for a moment after a load. Your left/right camera speed is set back to Off once, because it's no longer needed to make up for this.
- German and Italian text work. Every button icon matches your controller or keyboard. Each mask shows its own picture on the mask select screen, and masks no longer go missing from it.

<details>
<summary><b>Earlier updates, since 1.0.0</b></summary>

- **1.1.1: controller support is back in the launcher.** The updated launcher in 1.1.0 removed it by accident. D-pad or left stick moves, **A** selects, **B** goes back, **LB / RB** change section and **Start** plays.
- **1.1.0: a new look.** The F1 menu and the launcher are redrawn in the style of the game's own menus: torn lettering, blood slashes and a help box for every option. Both have the same sections, and both fit a 1280x720 screen. The F1 menu can also put every option back to its default.
- **Screen filters** (off by default): Gritty grain, Horror, Comic, Old film, CRT, with a strength slider.
- **Borderless fullscreen**, and the window remembers its size and position.
- **Camera speed (experimental)**: left/right presets (Off, Lowest 300%, Low 600%, Medium 1200%, High 2400%) and an up/down slider (25-200%).
- **High frame rates no longer slow the game down** when the PC can't hold the target FPS.
- The red splatterkill glow on enemies is back at high frame rates.
- With more than one controller connected, every controller drives player 1.
- **1.0.3: Handheld preset** (launcher and F1) for ROG Ally-class handhelds: 720p upscaled with AMD FSR, FXAA, 40 FPS, shaders built before play. 40 FPS is also in both frame rate lists.
- **1.0.3:** fixed models that could turn see-through or break apart until a restart (the GPU kept stale data), and idle game threads no longer keep CPU cores busy.
- **1.0.4:** Setup works on PCs that have LLVM installed but not Visual Studio's C++ tools.
- **1.0.5: Smooth 40 FPS on handhelds and TVs (frame pacing).** With V-Sync on and a frame rate that divides the screen's refresh rate (40 at 120 Hz, 30 or 60 at 60 Hz), every frame now stays on screen for the same time. Before, frames were shown for 2, 3 or 4 refreshes in turn, which looked choppy on fixed-refresh screens such as the ROG Ally X even at a steady 40 FPS. The Handheld preset now turns V-Sync on as well (from the next start).
- **1.0.7:** No more automatic screenshots: the game no longer saves a picture of the screen every 5 seconds next to the exe (several GB on some PCs, and a short hitch each time). You can delete the `frames` folder next to the game's exe.
- **1.0.8:** **God mode** cheat (launcher and F1 > Cheats), and the F1 menu works with a controller (hold Back + Start).
- **1.0.6: DLC and the PS3 mask.** The launcher's **Add DLC...** installs your own DLC (survival arenas and extra masks) and the PS3 version's exclusive mask from your own PS3 disc image - see [DLC and the PS3 mask](#dlc-and-the-ps3-mask).

</details>

<details>
<summary><b>Every option, section by section</b></summary>

Every option is in the launcher (before you play) and in the in-game settings overlay (**F1**, or hold
**Back + Start** on a controller), and both write the same `splatterhouse.ini`.

The sections are General, Display, Graphics, Performance, Controls and Cheats, in both. The launcher also has
**Customise Game**: Rick's look and the mask maker.

**Display**
- **Frame rate**: 30 (original), 40 (handheld), 60, 120, 144, 165, 240, 360 or your monitor's rate. Menus and Bink videos stay at 30.
- **Resolution**: 720p (original), 1440p or 2160p (4K).
- **Borderless fullscreen**, **Show FPS counter**, **Remember window size and position**.
- **Videos at 30 FPS** and **Skip intro movies**.
- **Language**: automatic (Windows), English, Deutsch, Français, Español or Italiano (menus and subtitles; speech stays English).

**Graphics**
- **Scaling**: bilinear, AMD CAS (sharpen), AMD FSR (upscale) or NVIDIA NIS (upscale), with an **NIS sharpness** slider.
- **Anti-aliasing**: off, FXAA, FXAA (extreme) or SMAA.
- **16x texture filtering** and **V-Sync** (turn it off for G-Sync / FreeSync).
- **Monitor** to play on.
- **Handheld preset** (at the foot of the launcher and the F1 menu): 720p with FSR, FXAA, 40 FPS, V-Sync on and shaders built before play, for ROG Ally-class handhelds.

**Controls**
- **Mouse aim** (WASD + mouse), **Invert Y** and **Mouse sensitivity**.
- **Key bindings**: rebind every key and mouse button.
- **Vibration** on or off.
- **Field of view**: 50-250% of the game's own.
- **Widescreen / ultrawide**: the game renders at your screen's shape (21:9, 32:9); the HUD stays 16:9.
- **Button prompts**: automatic (your device), Xbox, PlayStation or keyboard / mouse.
- **Camera speed (experimental)**: left/right presets (Off, 300%, 600%, 1200%, 2400%) and an up/down slider (25-200%).

**Cheats**
- **God mode**: Rick takes no damage. It turns on the game's own "take no damage" switch, and works at once.

**Picture**
- **Brightness**, **Contrast**, **Gamma** and **Colour** sliders.
- **Screen filter**: off, Gritty grain, Horror (drained, blood red kept), Comic, Old film (sepia) or CRT, with a **Strength** slider.

**Other**
- **Shader cache**, **Don't wait for new shaders** and **Build all cached shaders before starting**.
- **Achievement pop-ups** and **Back up saves at start**.
- **Saves**: open the folder, back up saves and achievements, import from a backup or a folder (Xenia, another PC); **Clean up**: free up disk space, clear the shader cache; **DLC**: your own DLC and the PS3 mask (launcher).
- Launcher: **Updates**, **Report a bug**, **Controller test** and **Achievements**.

**F1 menu with a controller**: hold **Back + Start** (View + Menu) to open or close it. D-pad or left
stick move through the sections; right or A goes into the open one. There left / right change an option,
A selects and B goes back, then closes the menu. LB / RB change section from anywhere.

</details>

Problems: use **Help > Report a bug** in the launcher, or attach the newest
`build\runtime\logs\run-NNNN_*` folder to an issue.

### Default keyboard controls

| Action | Key |
| --- | --- |
| Move / camera | WASD / mouse |
| Jump (A) | Space |
| Light attack (X) | J or left mouse |
| Heavy attack (Y) | K or right mouse |
| Grab (B) | F or middle mouse |
| LB / RB / LT / RT | Q / E / Z / C |
| Start / Back | Enter / Backspace |
| Settings overlay | F1 (controller: hold Back + Start) |

## Installing (Windows 10/11, 64-bit)

You need your own Splatterhouse disc image (tested with *Splatterhouse (USA, Europe) (En,Fr,De,Es,It)*), or the folder of an already extracted disc, and about 6 GB of free space.

1. Download **SplatterhouseSetup.exe** from the
   [latest release](https://github.com/zonehammer/splatterhouse-recomp/releases/latest).
2. Run it, choose your disc image (or extracted folder) and a folder to install to, and press
   **Install**. It downloads the build tools it needs (Git, CMake, Ninja, Clang, Python),
   gets this source code, extracts your disc and builds the game on your PC. The first build
   takes a while (10-30 minutes).
3. Start **Splatterhouse Recompiled** from the desktop shortcut: the launcher has the settings,
   then press **Play**. In game, F1 opens the settings overlay.

The launcher's **Help > Updates** gets and builds new releases; your
saves and settings stay.

### DLC and the PS3 mask

The launcher's **General > DLC** button installs downloadable content from your own copies:

- **Xbox 360 DLC** (the survival arenas and the extra masks): pick the DLC package files from your
  Xbox 360's `Content\0000000000000000\4E4D07F0\00000002` folder. Several can be picked at once.
- **The PlayStation 3 mask** (the PS3 version's exclusive mask): pick your own **decrypted** PS3
  disc image of Splatterhouse (`.iso`, often named `.dec.iso`). The launcher reads the mask from
  it, converts it for this version and adds it as a mask pack; nothing else is taken and the
  image isn't changed. If your image is inside a `.7z` or `.zip`, extract it first (7-Zip: right-click,
  **Extract here**). An image straight from a disc dump that hasn't been decrypted can't be read;
  the launcher says so. `ARCHIVE.PSARC` from the disc's `PS3_GAME\USRDIR\DATA` folder works too.

Start (or restart) the game afterwards: the arenas are in Survival Arena, the masks on the mask
select screen.

### Mask maker

The launcher's **Customise Game > Mask maker** makes masks of your own for Rick, before you play:

- Start from a mask you have: the one on the Xbox 360 disc, your DLC masks, or the PS3 one.
- Dye it, make it darker or lighter, paint on it in 3D (drag beside the mask or with the right button to
  turn it, wheel to zoom; **Both sides at once** paints both halves), or put your own picture on it.
- **Save** gives it a name and adds it to the game's mask select screen, beside your other masks, which
  stay as they are. Pick it under **Start from** later to change or delete it.

It repaints masks; their shape stays. A mask you make holds parts of the game's own model, so it is for your
own copy only: don't share the files.

### Rick's look

**Customise Game > Rick's look** does the same for Rick himself: colour his skin, jeans and shoes (black, green, any
colour you like), paint on him, or put a picture on him as a tattoo. **Save**, then start the game. It goes on
his torn off arm, his wounds, his Berserker form and the neck under every mask too. **Original Rick** puts him
back. The game's files aren't changed, and it costs no frame rate. Pre-recorded movies stay as they are.

## Building by hand

1. Install [Python 3](https://www.python.org/downloads/) (tick "Add python.exe to PATH"),
   [Git for Windows](https://git-scm.com), CMake and Ninja (`pip install cmake ninja`) and
   the latest **llvm-mingw** release (`llvm-mingw-<date>-ucrt-x86_64.zip` from
   [github.com/mstorsjo/llvm-mingw/releases](https://github.com/mstorsjo/llvm-mingw/releases)),
   unzipped with its `bin` folder on your `PATH`.
2. Build:

   ```bat
   git clone --recursive https://github.com/zonehammer/splatterhouse-recomp.git
   cd splatterhouse-recomp
   python tools\build.py --iso "D:\path\to\Splatterhouse.iso"
   ```

   This extracts the disc into `game\extracted`, recompiles `default.xex` into
   `generated\ppc` and builds everything.
3. Run `build\runtime\SplatterhouseLauncher.exe` (settings, then Play) or
   `build\runtime\SplatterhouseRecomp.exe`. Problems: include `splatterhouse.log` (next to the exe).

## How it works

The game is made native by **static recompilation**: its PowerPC code is translated to C++ and compiled
for x64, then run on a small runtime that plays the part of the console.

1. `tools/prepare_game.py` extracts the disc into `game/extracted/`.
2. A patched XenonRecomp translates `default.xex` into C++ files in `generated/ppc/`,
   guided by `config/Splatterhouse_config.toml` and `config/Splatterhouse_switch_tables.toml`.
   XenonAnalyse finds none of this game's jump tables, so they come from
   `tools/sh_find_jumptables.py` and `config/Splatterhouse_switch_overrides.toml`.
3. `runtime/` provides what the console did: guest memory, threads and synchronisation,
   files, input, achievements and the kernel/XAM functions.
4. The GPU commands the game submits run through Xenia's command processor and shader
   translator; XMA audio is decoded by Xenia's decoder and played with XAudio2.

## Credits

- Art (icon, launcher banner, this page's banner): zonehammer.
- [splatterhouse-PC](https://github.com/mattfj10/splatterhouse-PC) by mattfj10 (MIT): the
  recompiler configuration for this executable (register helper addresses, 67 function
  extents including the memset and switch-dispatcher fixes), the jump-table finder and its
  hand-checked corrections, and XenonRecomp fixes (`patches/reference/`). Their notes on the
  game's engine (Gamebryo 2.5, Havok, Scaleform GFx, Wwise, Bink) guide this port too.
- [Splatterhouse Recompiled](https://github.com/0c0de/splatterhouse-decomp) by 0c0de (built
  with the ReXGlue SDK): consulted for how the game behaves (60 FPS, DLC installation,
  ultrawide). It has no licence file, so none of its code is copied here.
- [Pa3uk/Splatterhouserecomp](https://github.com/Pa3uk/Splatterhouserecomp): a binary-only
  release; nothing taken, listed for completeness.
- The 60 FPS patch for Xenia in [xenia-canary/game-patches](https://github.com/xenia-canary/game-patches)
  (author *illusion*): the frame-pacing switch the frame-rate unlock builds on.
- [XenonRecomp](https://github.com/hedge-dev/XenonRecomp) (hedge-dev): the recompiler.
- [Xenia Canary](https://github.com/xenia-canary/xenia-canary): the resolve readback /
  downscale and the reference for host occlusion queries.
- [FNC Reborn](https://github.com/whompay/FNCReborn): fixes carried over from Fight Night
  (vector multiply-add rounding, EDRAM ranges).
- [Xenia](https://github.com/xenia-project/xenia): GPU and audio emulation, and the
  reference for the console's behaviour.
- [SDL2](https://www.libsdl.org/), [Dear ImGui](https://github.com/ocornut/imgui),
  [FFmpeg](https://ffmpeg.org/), [NVIDIA Image Scaling](https://github.com/NVIDIAGameWorks/NVIDIAImageScaling).

It is built on the runtime, launcher and tools of
[WET Recompiled](https://github.com/zonehammer/wet-recomp),
[Conan Recompiled](https://github.com/zonehammer/conan-recomp),
[Fight Night Champion Recompiled](https://github.com/zonehammer/fightnight-recomp),
[Dark Sector Recompiled](https://github.com/zonehammer/darksector-recomp) and
[Fracture Recompiled](https://github.com/zonehammer/fracture-recomp).

## Legal

Splatterhouse Recompiled's own code is released under the [MIT licence](LICENSE); the third-party
projects keep their own licences. This project contains no game code or game files (the
screenshots show the game and launcher running) and is
intended for people who own a legitimate copy of Splatterhouse. It is not affiliated
with or endorsed by Bandai Namco Entertainment or BottleRocket Entertainment. Splatterhouse
is a trademark of Bandai Namco Entertainment.
