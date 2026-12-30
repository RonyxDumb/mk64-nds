# Nintendo DS port

This port compiles the decompiled game code natively for the ARM9 of the DS and runs the original
main loop (`thread5_game_loop`). There is no emulation of the N64 CPU. Only the parts of the N64
hardware that don't exist on the DS are replaced, in `src/nds`.

No assets are included. You need your own dump of the US version of the game.

## Requirements to play

- A **DSi, or a 3DS/2DS in DSi mode**, with a way to run homebrew from the SD card (such as TWiLight
  Menu++ or nds-bootstrap). This is the recommended way to play, as its CPU is twice as fast.
- Or an **original DS or DS Lite** with a flashcard. The same file works on both, but the game is slow
  there; see [State](#state).
- Or an emulator.

## Building

Commands are for Debian/Ubuntu. On Windows, use WSL.

### 1. Host packages

```bash
sudo apt install build-essential cmake pkg-config git python3 zlib1g-dev libaudiofile-dev libcapstone-dev binutils-mips-linux-gnu
```

### 2. BlocksDS

Follow the [BlocksDS setup guide](https://blocksds.skylyrac.net/docs/setup/), and install the
`blocksds-toolchain` package. The build looks for it in `/opt/wonderful`; if it's somewhere else, set
`WONDERFUL_TOOLCHAIN` to its location.

The port was made with BlocksDS 2.1.0 and its GCC 16.2.0.

With Docker, the toolchain can be copied out of the official image instead:

```bash
docker create --name blocksds skylyrac/blocksds:slim-latest
sudo docker cp blocksds:/opt/wonderful /opt/wonderful
docker rm blocksds
```

### 3. The game

```bash
git clone --recurse-submodules https://github.com/RonyxDumb/mk64-nds
cd mk64-nds
cp /path/to/your/rom.z64 baserom.us.z64
make -C tools -j$(nproc)
make assets -j$(nproc)
make TARGET_NDS=1 -j$(nproc)
```

The SHA-1 of `baserom.us.z64` has to be `579c48e211ae952530ffc8738709f078d5dd215e`.

The result is `build/us_nds/mk64.us.nds`. Copy it to the SD card and start it. It contains data from
your ROM, so don't share it.

`make` without `TARGET_NDS=1` still builds the N64 version.

### Problems

| Message | Solution |
|---|---|
| `BlocksDS toolchain not found` | Set `WONDERFUL_TOOLCHAIN` (step 2) |
| Missing `.png` or `.bin` files | Run `make assets` with a correct `baserom.us.z64` |
| Changed compiler flags have no effect | Remove `build/us_nds` and build again |

## Controls

| DS | N64 | Use |
|---|---|---|
| D-pad | Stick | Steer, menus |
| A | A | Accelerate |
| B | B | Brake |
| L | Z | Use item |
| R | R | Hop, drift |
| X | C-up | Change view |
| Y | C-right | Change the display |
| SELECT | L | Music volume, options in GAME SELECT |
| START | START | Pause |

Holding L + R + START + SELECT exits the game. The bottom screen isn't used and stays black.

## Saves

The EEPROM is stored in `/data/mk64-nds/mk64.sav` on the SD card (or the one in the flashcard). Without an SD card the game works,
but doesn't save.

## State

Tested in a modified version of the NooDS emulator only. **It hasn't been run on real hardware yet.**

Works: title, menus, the demo, all 16 Grand Prix courses, computer players, items, pausing, finishing
a race, the award ceremony, credits, music, sound effects and saves.

Known problems:

- Speed. These are estimates from an emulator with a rough model of the caches and the main RAM, where
  half of the time is spent waiting for the RAM:

  | | Frame rate in races | Game speed |
  |---|---|---|
  | DSi | 9-14 fps | 73-98 % |
  | DS | 6-10 fps | 53-85 % |

  The start of a race, with all karts in view, is slower. The game catches up with up to 5 physics
  updates per frame, so it runs in slow motion below 12 fps. Emulators that don't model the RAM show much
  higher numbers.
- Karts that are far away use the simple physics that the original only uses for karts out of view.
- Only one player: 2-4 player modes can be selected, but only the first controller exists.
- The big screen in Wario Stadium isn't drawn correctly, as it needs a copy of the framebuffer.
- No Controller Pak, so ghosts can't be saved.
- Not tested: a whole cup from start to end, Time Trials and battle courses.

## How it works

| File | Purpose |
|---|---|
| `src/nds/nds_main.c` | Start, ROM loading, frame pacing |
| `src/nds/nds_platform.c` | Everything that uses libnds: video setup, files, input, interrupts |
| `src/nds/nds_ultra.c` | The libultra functions that the game calls |
| `src/nds/nds_renderer.c` | Runs F3DEX display lists on the DS 3D hardware, with a VRAM texture cache |
| `src/nds/nds_audio.c` | Runs the sequence player, and plays its notes on hardware channels |
| `src/nds/nds_decode.c` | MIO0 and TKMK00 decompression |
| `src/nds/nds_samples.c` | Cache for sound samples, for when they don't fit in RAM |
| `src/nds/nds_float.c` | Float routines in assembly |
| `nds/itcm.txt` | Game functions that are placed in the fast ITCM (32 KB, nearly full) |
| `src/nds/arm7/main.c` | ARM7 side: sound registers, input, SD card |
| `tools/nds_audio.c` | Converts samples to IMA-ADPCM at build time |
| `nds/` | Build rules, compiler flags and linker scripts |

- The data that the N64 loads from the cartridge is linked to `nitro:/romdata.bin`, already in little
  endian where possible. The code is always in RAM.
- With the 16 MB of a DSi, samples and kart textures are loaded at the start. With the 4 MB of a DS, they
  are read from the card when they are needed.
- The flags in `nds/flags.mk` aren't only for speed: some tables of the game are indexed past their end
  and rely on the order of variables, so `-fno-toplevel-reorder` and the others there are needed.
