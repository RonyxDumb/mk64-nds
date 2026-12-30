# Mario Kart 64 for Nintendo DS

A native port of Mario Kart 64 to the Nintendo DS, DS Lite, DSi, and 3DS/2DS (in DSi mode). The original
game code from the [mk64 decompilation](https://github.com/n64decomp/mk64) is compiled for the ARM9 and
runs its own main loop, with new graphics, audio and system code for the DS. There is no N64 emulation.
It's inspired by the DS port of [Super Mario 64](https://github.com/Hydr8gon/sm64).

> [!IMPORTANT]
> This is an early version that has **only been tested in an emulator**, not on a real console.
> No game data is included: you need your own dump of the US version of Mario Kart 64.

## What works

- Title, menus, demo, all 16 Grand Prix courses, 7 computer players, items, award ceremony and credits
- Music and sound effects on the hardware channels of the DS
- Saves on the SD card
- One ROM for all consoles

## Limits

- **Speed:** estimated at 9-14 fps on a DSi and 6-10 fps on an original DS. Below 12 fps, the game runs in
  slow motion. A DSi or 3DS is recommended.
- One player only, and ghosts can't be saved.
- Whole cups, Time Trials and battle courses haven't been tested.

See [State](docs/nds.md#state) for details.

## Build

You need Linux (or WSL) and [BlocksDS](https://blocksds.skylyrac.net/docs/setup/). With your ROM as
`baserom.us.z64` in this directory (SHA-1 `579c48e211ae952530ffc8738709f078d5dd215e`):

```
make -C tools -j$(nproc)
make assets -j$(nproc)
make TARGET_NDS=1 -j$(nproc)
```

Copy `build/us_nds/mk64.us.nds` to your SD card or flashcard, and start it. The
**[build guide](docs/nds.md)** has every step, including the toolchain, and solutions to problems.

**Don't share the ROM that you build**, as it contains data of the game.

## Controls

| DS | Use |
|---|---|
| D-pad | Steer, menus |
| A / B | Accelerate / brake |
| L | Use item |
| R | Hop, drift |
| X / Y | Change view / display |
| START | Pause |
| SELECT | Music volume, options in GAME SELECT |
| L + R + START + SELECT | Exit |

The game is on the top screen. The bottom screen isn't used and stays black.

## Credits

- The [mk64 decompilation](https://github.com/n64decomp/mk64) and its contributors
- [Hydr8gon](https://github.com/Hydr8gon), for the Super Mario 64 DS port and the NooDS emulator
- [BlocksDS](https://blocksds.skylyrac.net) and libnds

This is an unofficial fan project. It isn't affiliated with or endorsed by Nintendo. Mario Kart is a
trademark of Nintendo.

---

## The decompilation
This decompilation of Mario Kart 64 pursues historical and educational elements within the game found via taking it apart and putting it back together. Inspiration to do so not only emanates from the game's hardware and technology but also its immensely positive effects on the cultures and families of nearly every nationality.

This repository does not contain assets. Compiling requires asset extraction from a prior copy of the game.

It supports and builds the following versions:

| ROM Output      | Revision| SHA-1 Checksum                           |
|-----------------|---------|------------------------------------------|
| mk64.us.z64     | USA     | 579c48e211ae952530ffc8738709f078d5dd215e |
| mk64.eu.v10.z64 | EUR 1.0 | a729039453210b84f17019dda3f248d5888f7690 |
| mk64.eu.v11.z64 | EUR 1.1 | f6b5f519dd57ea59e9f013cc64816e9d273b2329 |

### Progress

[![Linux Compile](https://github.com/n64decomp/mk64/actions/workflows/linux-compile.yml/badge.svg)](https://github.com/n64decomp/mk64/actions/workflows/linux-compile.yml)

![Build Status](https://n64decomp.github.io/mk64/total_progress.svg)

### Quick Start

```
git submodule update --init --recursive
OR
git clone https://github.com/n64decomp/mk64 --recurse-submodules
```
Extract assets
```
make -C tools -j
make assets -j
make -j
```

### Building

Build instructions located in the [API docs](https://n64decomp.github.io/mk64/compiling.html)  
See also, the comprehensive API and documentation which includes an overview of the code-base while also discussing significant concepts, features, and modding.

### Current State

The code-base may change significanty overtime as naming and documentation continues.
Adjustments to the game require compiling with AVOID_UB=1 to enable shiftability. Use DEBUG=1 to enable the games debug mode.

Some menu textures are compressed using a format called tkmk00. A byte-matching compressor/decompressor does not yet exist.   

### Project Structure
	
	mk64
	├── asm: Handwritten assembly code, rom header and boot
	│   ├── non_matchings: Assembly for non-matching sections
	│   └── os: Libultra handwritten assembly code
	├── assets: Textures
	├── courses: Course data, geography, display lists and staff ghosts
	├── build: Output directory
	├── data: Misc data, text, audio banks, and instrument sets
	├── docs: Build guides
	├── include: Header files
	├── music: Sequences
	├── src: C source code for the game
	|   ├── actors: Individual actors split out from other files
	│   ├── audio: Sample tables and audio code
	│   ├── data: Misc data referenced in other C files
	|   ├── debug: Custom debug code
	|   ├── ending: Podium ceremony and credits code
	│   ├── os: Libultra C code
	|   └── racing: Race and game engine code
	├── textures: Texture data, bitmaps
	|   ├── common: Textures common to many courses
	|   ├── courses: Course specific textures
	|   ├── crash screen: Crash screen font image
	│   ├── raw: Raw textures
    │   ├── standalone: Whole textures
	|   ├── startup_logo: Reflection map
	|   └── trophy: Ceremony cutscene podium and trophy textures
	└── tools: build tools

### Documentation

Documentation available online at [https://n64decomp.github.io/mk64/](https://n64decomp.github.io/mk64/).

Documentation generated using [Doxygen](https://www.doxygen.nl/index.html). Run `make doc` to test locally. Documentation resides in `docs/html`. Open index.html to view the site.

### Contributing

Pull requests are welcome. For major changes, please discuss in the Discord.

Run `make format` to ensure it meets the project's coding standards.
If code needs to avoid formatting place `// clang-format off` before the code and `// clang-format on` after.

Official Discord: [discord.gg/DuYH3Fh](https://discord.gg/DuYH3Fh)
