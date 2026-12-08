<p align="center"><img src="docs/logo.png" alt="DOOM Eternal" width="256"></p>

# DOOM Eternal Recomp

**DOOM Eternal Recomp** is a native Apple Silicon port of **DOOM Eternal** (id Software, 2020), made by statically
recompiling the original Windows release.

DOOM Eternal never had a Mac version. DOOM Eternal Recomp translates the game's own 64-bit Windows executable,
function by function, into C and compiles it for arm64, so id Tech 7 runs natively on macOS, with no Wine, no
Rosetta and no x86 emulation at run time. The engine and game code run unchanged. The parts that talked to Windows
(windows and input, files, threads, audio, Steam or GOG Galaxy) are replaced with native implementations. The renderer runs
natively on **Metal**: id Tech 7's Vulkan backend is rewritten at its call sites, so no Vulkan runs at all.

This is an unofficial community project. It is not affiliated with or endorsed by id Software, Bethesda or ZeniMax.
**You need your own copy of the game**: none of the game's code or data files are included in this repository.

<p align="center"><img src="docs/screenshot.jpg" alt="DOOM Eternal running natively on Apple Silicon" width="800"></p>

## Requirements

  - A Mac with Apple Silicon (M1 or later).
  - macOS 15 is the minimum. macOS 26 is recommended.
  - Ray traced reflections need an M3 or later. On the M1 and M2 the game does not offer them.
  - Your own copy of DOOM Eternal from Steam or GOG. For a Steam copy, Steam for Mac has to be running and signed
    in to the account that owns the game.

On a Mac with 16GB of memory, a **Texture Pool Size** of **Medium** is recommended.

## Playing on macOS

  1. Install the **Windows** version of **DOOM Eternal** from Steam or GOG. From Steam: with Steam for Mac and a
     compatibility tool (see Steam Play below), or with Steam for Windows in
     [CrossOver](https://www.codeweavers.com/crossover) or Whisky. From GOG: with GOG's offline installer or GOG
     Galaxy in CrossOver or Whisky. Make sure the game is fully downloaded and updated.
  2. Download `DOOM-Eternal-Recomp-macOS.dmg` from the Releases page.
  3. Open it and run **Install DOOM Eternal Recomp**. The installer finds your copy of the game, checks that it
     is the supported release, and builds the game on your Mac. The build takes about 10 to 25 minutes, needs
     about 5 GB of temporary disk space, an internet connection and Apple's Command Line Tools (the installer
     offers to install them).
  4. Launch **DOOM Eternal** from your Applications folder.

**A Steam copy needs Steam for Mac running.** The port checks with Steam that your account owns DOOM Eternal, so
the Steam for Mac client has to be running and signed in to that account, both while the installer runs and every
time you play. A game borrowed through Family Sharing counts, and so does Steam's own offline mode. This also
applies when the game files themselves were downloaded with Steam for Windows in CrossOver or Whisky. A GOG copy
needs none of this.

**The game opens by itself during installation.** Near the end of the build, a black game window appears for about
20 seconds and then closes on its own. That is the installer starting the game once to collect its shaders, which
are then converted to Metal on your Mac. Leave it alone until it closes.

Note: release builds are not notarized by Apple yet, so macOS blocks the installer the first time it is opened.
To allow it, go to **System Settings > Privacy & Security** and click **Open Anyway**.

Some things worth knowing:
  - Settings are stored in `~/Library/Application Support/doom-eternal-recomp`. The game data is read from your
    installation of the game, which is never modified.
  - The GOG release runs offline. There is no GOG Galaxy client for the port to talk to, so there is no sign-in
    and there are no achievements, cloud saves or online features (Battlemode, events). Saved games are kept
    on your Mac, in `~/Library/Application Support/doom-eternal-recomp/galaxy-storage`. The Steam Play tool below
    needs DOOM Eternal in your Steam library, so the installer skips it for a GOG copy.
  - Controller rumble is off by default. On some Macs the rumble makes a macOS service use more and more
    processor time while a controller is connected, and the frame rate drops the longer you play. The controller
    itself works as usual. To turn rumble on, start the game with `RT_HAPTICS=on`, for example
    `open -a "DOOM Eternal" --env RT_HAPTICS=on`.
  - The port only runs the supported release of `DOOMEternalx64vk.exe` and refuses any other file. If a game
    update changes the executable, the port will not start until a new version of it supports that build.
  - The installer contains no part of the game. The translated code and the Metal shaders are made on your Mac,
    from your copy.
  - To remove the port, run the installer again and choose **Uninstall DOOM Eternal Recomp**. Your saved games
    and settings are kept.

### Steam Play (optional, needs NotProton)

Steam for Mac has the same compatibility-tool support as Steam on Linux, but it is switched off.
[NotProton](https://github.com/NotProtonNot/NotProton) switches it on. With NotProton installed, the installer's
**Steam Play: NSR** option (off by default) registers the game with **NightSight Recomp (NSR)**, the one Steam
Play tool all NightSightProductions ports share. Restart Steam, then choose it under **DOOM Eternal > Properties >
Compatibility > Force the use of a specific Steam Play compatibility tool > NightSight Recomp (NSR)**. Steam then
installs the Windows release in its Mac library, and Play on the game's own library entry starts DOOM Eternal
Recomp. CrossOver or Whisky isn't needed in that setup.

Leave the game's Steam launch options empty: with a tool other than NotProton's own, Steam for Mac can't start a
launch that has them ("OS Error 260"). From a source build, `make steam-play` registers `build/DOOM Eternal.app`.

## How It Works

DOOM Eternal Recomp is built on [Recomp-Framework](https://github.com/NightSightProductions/Recomp-Framework),
NightSightProductions' static recompiler, included as the `framework/` submodule.

  - The framework's translator reads the executable and its code DLLs (Oodle, Bink and Party) and translates every
    function into C that runs against the original x86-64 register state, with guest memory mapped at the
    addresses the game expects.
  - The framework's runtime re-implements the Windows APIs the game imports: kernel32, user32 windows and messages
    on AppKit, files, input, audio on CoreAudio, and a Steam layer that bridges to the Steam for Mac client.
    The GOG release talks to GOG Galaxy instead, which `src/galaxy.c` stands in for.
  - This repository holds what is specific to DOOM Eternal:
    - `src/render/`: the native Metal renderer. id Tech 7's Vulkan calls are replaced where the engine makes them
      (`tools/native.txt`, `tools/patches.txt`). The game's SPIR-V shaders are collected from a first run of the
      game and converted to Metal at build time (`tools/shaders.py`, with SPIRV-Cross). With Xcode installed
      they are compiled into a Metal library; without it they ship as Metal source that macOS compiles on the
      first launch. A shader the build did not see is converted when the game first asks for it.
    - MetalFX upscaling in place of DLSS, and HDR output through EDR.
    - `tools/native_gog.txt` and `tools/patches_gog.txt`: the same replacements for the GOG release, a different
      build of the executable (the Makefile picks the set by the executable's SHA-256).
    - Ray tracing: the acceleration structures are built with Metal, and the game's ray tracing shaders are
      rewritten into one Metal compute kernel using ray queries (`tools/rt_shaders.py`, `tools/rt_glue.py`,
      `src/render/rn_rt.m`).
  - `make RENDERER=vulkan` builds a reference version instead: the game's own Vulkan renderer unchanged, on
    [KosmicKrisp](https://docs.mesa3d.org/drivers/kosmickrisp.html), for comparing against the native renderer.

## Build Instructions

Building needs Apple's Command Line Tools with the macOS 26 SDK, Python 3 and
[SPIRV-Cross](https://github.com/KhronosGroup/SPIRV-Cross) (it comes with the Vulkan SDK).

  1. Clone the repository with its submodule:

     `git clone --recursive https://github.com/NightSightProductions/DOOM-Eternal-Recomp.git`

  2. Build the game from your copy (Mac Steam's library and the usual Steam and GOG locations in CrossOver and
     Whisky bottles are searched if no path is given):

     `scripts/build.sh "/path/to/steamapps/common/DOOMEternal"` (or the GOG folder with `DOOMEternalx64vk.exe`)

     This verifies the game files (`DOOMEternalx64vk.exe` and its three code DLLs), translates the code
     (`make gen gen-dll gen-bink gen-party`) and compiles it (`make boot`). It then starts the game once to
     collect its shaders (a black window that closes by itself), converts them to Metal (`make shaders`) and
     creates `build/DOOM Eternal.app` (`make app`).

  3. Run it:

     `open "build/DOOM Eternal.app"`

  4. To build the installer disk image, run:

     `setup/macos/build_installer.sh`

## License

The code in this repository is licensed under the terms of the **MIT License**. You can find the entire license
in the [LICENSE](LICENSE) file.

**DOOM Eternal**, its executable, DLLs and data remain the property of their respective owners. The C code that
the build generates from the game's code (`gen/` and the `gen_*/` folders) and the Metal shaders it converts from
the game's shaders are derived from the game and **must not be redistributed**; the repository is set up so that
they are never committed.

The installer bundles a build of [SPIRV-Cross](https://github.com/KhronosGroup/SPIRV-Cross) (Apache License 2.0).

The DOOM Eternal logo and screenshots are shown only to identify the game; the logo is a trademark of its
respective owners.
