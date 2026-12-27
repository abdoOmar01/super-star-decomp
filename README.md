# Kirby Super Star, native

An unofficial decompilation: a Windows program built from your own ROM of *Kirby Super Star* (SNES, USA).
The game belongs to Nintendo and HAL Laboratory, who have nothing to do with this project; no ROM is included. The goal is what the
NES projects have: widescreen, a steady 60 FPS, no flicker, and readable C.

![Kirby with the Jet ability flies between striped columns and trees full of bells, at night](docs/screenshots/bubbly_clouds.png)

| | |
|---|---|
| ![Spring Breeze: Kirby and a helper in front of the tree Whispy Woods](docs/screenshots/whispy_woods.png) | ![Dyna Blade: a sword fight in front of colorful houses and mountains](docs/screenshots/dyna_blade.png) |
| ![Gourmet Race: Kirby and King Dedede start to run](docs/screenshots/gourmet_race.png) | ![The Great Cave Offensive: Kirby above the entrance of the cave](docs/screenshots/great_cave.png) |
| ![Revenge of Meta Knight: inside the Halberd, with a guard behind a row of star blocks](docs/screenshots/meta_knight.png) | ![Milky Way Wishes: the planet Floria](docs/screenshots/milky_way.png) |
| ![Megaton Punch: the hall full of spectators](docs/screenshots/megaton_punch.png) | ![The Arena: Kirby before a fight](docs/screenshots/arena.png) |

The first picture is as wide as it gets, the others are 16:9. The console shows 256 of their 598 and 398 columns.

**State: milestone 5 of 6.** The game's code on the SA-1 is recompiled to C. In random play through
all rooms, menus, bosses and endings, nothing of it was left to the interpreter; should something be missing, it is
interpreted. The S-CPU is always interpreted. The game no longer slows down when
much happens at once, and sprites do not vanish when many are side by side. The picture fills a window of any shape up
to 8:3: rooms, backgrounds and enemies go on to both sides, and menus, titles and endings are continued.
Still to come: readable C and editable assets.

## Building

Put the ROM (`.sfc`, SHA-1 `cca1e67fa230bf4f60154f5ea55d06568229dc5d`) into this folder. With MSYS2 UCRT64:

```sh
cmake -B build/cmake -G Ninja -DWIN32_GUI=OFF && cmake --build build/cmake
build/cmake/super-star.exe
```

The ROM becomes part of the exe, and `gen/` is made from it, so none of them may be passed on.

## How it works

`tools/disasm.py` finds the code, with the help of `config/super-star.yaml` and of
`tests/coverage.txt` (addresses that ran in the interpreter). `tools/recomp.py` turns it into C in
`gen/`. That takes exactly the same time as the interpreter (`runtime/sa1.c`), so both can be
compared frame by frame, and save states fit both. `runtime/native.h` explains how calls work.
Code that was not found runs in the interpreter: `--misses FILE` lists it, `--interp` interprets everything.

## Playing

Arrows, X = B (jump), Z = Y (inhale), S = A (helper), A = X, Q/W = L/R, Return = Start,
Backspace = Select. F5/F7 save and load the state, F11 full screen. Keys, volume and the
second player's keys are in `super-star.ini` beside the exe; gamepads work without setup.

`aspect = window` there fills the window, `original` gives the picture of the console, and `16:9` or any other ratio
keeps that shape. With a wider picture enemies start to move earlier, as they are seen earlier.

`steady = no` and `all_sprites = no` there bring back the slowdown and the missing sprites of the
console, `--original` does both and gives the original width. The checks against Mesen need that, and replays fit only the way they were recorded.

## Checks

```sh
python tools/cputest.py       # the processor cores and the recompiled instructions against SingleStepTests
python tools/regress.py       # recompiled against interpreted, every frame of tests/cases.yaml
python tools/regress.py --coverage                  # the same, and adds what ran to tests/coverage.txt
python tools/reference.py     # memory and pictures against Mesen 2, see docs/reference.md
python tools/explore.py START.state FRAME FOLDER    # plays by itself and looks for new rooms
python tools/explore.py ... --diff                  # and compares recompiled with interpreted, adds coverage
python tools/visit.py                               # the same directly in every room, with any ability
python tools/visit.py --menus 50                    # in the menus; --exit 4: endings; --map 24: Dyna Blade's map
python tools/visit.py 6 --weak --two                # bosses that need one hit only, with two players
python tools/visit.py --steady                      # without the slowdown of the console
python tools/visit.py --wide 398                    # with a wide picture: is its middle the original one? does anything
                                                    # appear or vanish suddenly beside it (tools/appear.py)?
python tools/seams.py                               # wide: do the sides stand still, or end in hard edges? also: seams.py 8 0.3.2
python tools/ends.py                                # what tools/scenery.py added: is anything cut in half?
build/cmake/super-star.exe --headless --frames 28000 --stats FILE   # late pictures, crowded lines
python tools/disasm.py [--list ADDRESS]             # what was found, or one function
build/cmake/super-star.exe --headless --replay tests/replays/green_greens.txt --frames 18900 --poke 737C=46 --shots FOLDER 600
```

The sound processor and DSP in `runtime/apu` come from LakeSnes (MIT, see `LICENSE.txt` there).
