# Checks

The tools use the console version of the program, in `build/cmake`. Some of them also need the package
`mingw-w64-ucrt-x86_64-python-pillow`.

```sh
cmake -B build/cmake -G Ninja -DWIN32_GUI=OFF
cmake --build build/cmake
```

`--original` plays exactly as on the console: its width, its slowdown, its missing sprites. The comparison with Mesen needs
that. Replays fit only the way they were recorded.

## The recompiled code

```sh
python tools/cputest.py                             # processor cores and recompiled instructions against SingleStepTests
python tools/regress.py                             # recompiled against interpreted, every frame of tests/cases.yaml
python tools/regress.py --coverage                  # the same, and adds what ran to tests/coverage.txt
python tools/reference.py                           # memory and pictures against Mesen 2, see reference.md
python tools/visit.py                               # recompiled against interpreted in every room, with any ability
python tools/visit.py --menus 50                    # in the menus; --exit 4: endings; --map 24: Dyna Blade's map
python tools/visit.py 6 --weak --two                # bosses that need one hit only, with two players
python tools/visit.py --steady                      # without the slowdown of the console
python tools/explore.py START.state FRAME FOLDER    # plays by itself and looks for new rooms
python tools/explore.py ... --diff                  # and compares recompiled with interpreted, adds coverage
```

`super-star.exe --misses FILE` lists code that was left to the interpreter, `--interp` interprets everything.

## The wide picture

```sh
python tools/visit.py --wide 398                    # is its middle the original picture, in every room? does anything
                                                    # appear or vanish suddenly beside it (tools/appear.py)?
python tools/seams.py                               # do the sides stand still, or end in hard edges? also: seams.py 8 0.3.2
python tools/ends.py                                # is anything cut in half that tools/scenery.py added?
```

## Looking into things

```sh
python tools/disasm.py [--list ADDRESS]             # what was found, or one function
build/cmake/super-star.exe --headless --frames 28000 --stats FILE   # late pictures, crowded lines
build/cmake/super-star.exe --headless --replay tests/replays/green_greens.txt --frames 18900 --poke 737C=46 --shots FOLDER 600
```
