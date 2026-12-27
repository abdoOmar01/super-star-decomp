# Kirby Super Star, native

*Kirby Super Star* (SNES, USA) as a native Windows program: true widescreen, no slowdown, no flicker. It is built from
your own ROM. The game's machine code is translated to C automatically; turning that into C that people can read is
the next step.

![Kirby with the Jet ability flies between striped columns and trees full of bells, at night](docs/screenshots/bubbly_clouds.png)

| | |
|---|---|
| ![Spring Breeze: Kirby and a helper in front of the tree Whispy Woods](docs/screenshots/whispy_woods.png) | ![Dyna Blade: a sword fight in front of colorful houses and mountains](docs/screenshots/dyna_blade.png) |
| ![Gourmet Race: Kirby and King Dedede start to run](docs/screenshots/gourmet_race.png) | ![The Great Cave Offensive: Kirby above the entrance of the cave](docs/screenshots/great_cave.png) |
| ![Revenge of Meta Knight: inside the Halberd, with a guard behind a row of star blocks](docs/screenshots/meta_knight.png) | ![Milky Way Wishes: the planet Floria](docs/screenshots/milky_way.png) |
| ![Megaton Punch: the hall full of spectators](docs/screenshots/megaton_punch.png) | ![The Arena: Kirby before a fight](docs/screenshots/arena.png) |

The first picture has the widest shape there is, the others are 16:9.

**You need your own copy of the ROM.** There is no ROM in this repository, and the game cannot be built without it. The
finished exe and the folder `gen/` contain data from your ROM, so please don't share them.

> **State of the project:** all games of the collection are playable, from the title to the endings. That was checked
> with automatic play in every room, not yet by a person from beginning to end. Readable C and editable maps and
> graphics are [still to come](#state).

## What is different from the console

- **Widescreen without black bars or stretching.** Rooms, backgrounds, enemies and objects continue to both sides, in
  whatever shape the window has, up to 8:3. Menus, titles, story scenes and endings are continued, too.
- **Scenery beside small rooms.** Many rooms are only as wide as the old picture. There the landscape goes on as
  decoration, put together from the way the game's own blocks fit each other.
- **Enemies come from the edge of the wide picture**, and not out of nowhere in the middle of it. They are seen earlier,
  so they also start to move earlier.
- **No slowdown** when much is going on. The short pauses while the game loads something remain.
- **No flicker.** Sprites do not vanish when many are side by side. Blinking that the game does on purpose stays.
- Full screen, keyboard and gamepad settings, and a quick save.

The middle of the picture is drawn as before. With `aspect = original`, `steady = no` and
`all_sprites = no` in `super-star.ini` you get the picture and timing of the console.

## Building

You need [MSYS2](https://www.msys2.org/) with these packages, in its UCRT64 shell:

```sh
pacman -S mingw-w64-ucrt-x86_64-{gcc,cmake,ninja,pkgconf,sdl2-compat,python,python-yaml,python-numpy}
```

Put the ROM into this folder, under any name that ends in `.sfc` or `.smc`. Only this version works, because every address in the
code belongs to it:

| | |
|---|---|
| Version | *Kirby Super Star (USA)* |
| Size | 4,194,304 bytes, without a copier header |
| SHA-1 | `cca1e67fa230bf4f60154f5ea55d06568229dc5d` |

```sh
cmake -B build/release -G Ninja
cmake --build build/release
```

The game is `build/release/super-star.exe`. It is a single file that needs nothing else. The first build takes
about two minutes on a PC with 16 threads.

## Playing

| | Keyboard | Gamepad (Xbox names) |
|---|---|---|
| Move | Arrow keys | D-pad, left stick |
| B: jump | X | A |
| Y: inhale, use the ability | Z | X |
| A: make a helper | S | B |
| X | A | Y |
| L, R | Q, W | Shoulder buttons |
| Start | Enter | Start |
| Select | Right Shift, Backspace | Back |
| Full screen | F11, Alt+Enter | |
| Quick save, load | F5, F7 | |
| Quit | Esc | |

The first start writes `super-star.ini` next to the exe, with all settings explained: keys, picture shape, volume. The
second player uses a second gamepad, or keys that you choose there. The game saves by itself, into `super-star.srm`.

## Known flaws

- In a few rooms the added scenery does not fit everywhere. The most visible case is the forests, where the leaves of
  different trees can meet in a straight line.
- In the rooms that explain the abilities, a strip of 4 pixels at the right edge of the original picture is empty.
- The clouds in the fight against Dyna Blade vanish where the old picture ended.
- In Samurai Kirby, the portraits that slide in end inside of the picture.
- When the window becomes wider within a room, enemies that are then in sight come only after Kirby has moved on.

Found something else? Please open an issue with a screenshot.

## How it works

The console has two main processors: the S-CPU inside of it, and the SA-1 in the cartridge, which runs nearly the whole game.

1. `tools/disasm.py` finds the code of the SA-1 in the ROM. `config/super-star.yaml` tells it what it cannot find out by
   itself, and `tests/coverage.txt` lists what only turned up while the game was running.
2. `tools/recomp.py` translates that code into C (`gen/`, never committed). It takes exactly as long as on the original
   processor, so it can be compared with an interpreter, picture by picture.
3. `runtime/` is the machine around it: picture, sound, input, saving, and an interpreter for the small program of the
   S-CPU. SA-1 code that was never translated would run in an interpreter as well.
4. `runtime/wide.c` draws the wide picture from the game's own maps, and `runtime/grow.c` continues menus, titles and endings.
5. `tools/scenery.py` makes the scenery beside small rooms while building, and `tools/walls.py` the walls behind framed text.

[`docs/notes.md`](docs/notes.md) has what was found out about the game, and [`docs/checks.md`](docs/checks.md) how all of
this is tested.

## State

| Part | State |
|---|---|
| Playable game, widescreen, no slowdown, no flicker | done |
| Maps, graphics, texts and music as files that can be edited | not started |
| Readable C in place of the generated code | not started |

There are similar projects for NES games: [MetaFight](https://github.com/abdoOmar01/meta-fight-decomp),
[MOTHER](https://github.com/abdoOmar01/maternal-decomp), [Kirby's Adventure](https://github.com/abdoOmar01/star-rod-decomp) and
[Mega Man](https://github.com/abdoOmar01/mega-man-decomp).

## Legal

This is a fan project for study and for playing a game you own. It is not connected with Nintendo or HAL Laboratory.
*Kirby Super Star* and everything in it belong to them. The sound processor and DSP in `runtime/apu` come from
LakeSnes (MIT, see [`LICENSE.txt`](runtime/apu/LICENSE.txt) there).
