# What is known about the game

The game runs on the SA-1: start `$00:8BF4`, main loop `$00:BC29`, jump through `$6028` at
`$00:BC98` into a table of 17 far pointers at `$00:BC9B`. The S-CPU waits in two stubs in its
RAM (`$000E`, `$0026`) for jobs. Mailboxes: `$3008/$300A` to the S-CPU, `$300C/$300E` back.

## Code

- **Objects are scripts that can pause.** `$00:E17F` waits A frames (`$E091`, `$E097`... every 6 bytes: 1, 2...
  frames). It takes its return address from the stack, keeps it in the object (`$679E`/`$6818`, timer `$6724`)
  and returns to the scheduler. So the code behind the call is an entry. `disasm.py` recognizes such routines.
- **Routines that get the address of code in X:A**: `$00:8C92` runs it on the other processor or here,
  `$00:E1B7` sets the routine of an object (`$633C`/`$63B6`), `$00:E80F` its script. `$00:E1CC` gets data.
- **Kinds of objects**: `$00:B895`, 229 entries of address, bank and flags. Flag `$40`: run by code of its own,
  else by a script for `$00:928F`. A second, simpler script language (`$00:9392`) is used for animations. Both are
  described in `tools/bytecode.py`. Code called by a script can read bytes from it (`$00:923A`, `$00:924A`).
- **Tables behind the call**: `$D0:20EE`, `$D0:F045`, `$D0:2155`, `$D3:E6A3` are followed by what the object does in
  each case (hit, inhaled...): 6 or 4 addresses in the same bank, then maybe a full one.
- Handlers of an object: `$633C`/`$63B6` each frame, `$66AA` in bank 0, `$7032`, `$70AC` in the bank of the code.
- With all this `disasm.py` finds 5 of 6 instructions that ever ran without the recordings. They give the rest.
- Registers are 16 bits wide nearly everywhere; about 30 addresses run with several widths.
- In all recordings the SA-1 takes no interrupt and runs no code from RAM. Interrupts are implemented, but
  so never tested.

## Modes

`$00:BC66` runs the mode in `$7390` through the table at `$00:BC9B`:

| Mode | What |
|---|---|
| 0, 15, 16 | title, demonstration (`$739A` set, `$739C` = which one), and what comes between two |
| 5, 1 | cover of a game, board with all games |
| 7, 2 | choosing a file, explanation before a game |
| 3 | a stage |
| 4 | game over |
| 6 | map |
| 8 | ending |
| 9 | after a finished stage (Dyna Blade, Milky Way Wishes) |
| 10 | sound test |
| 11 | Megaton Punch, Samurai Kirby |
| 12 | The Arena |
| 13, 14 | stages and fights entered from the map |

A stage ends when `$7392` is set; `$7394` tells how: 0 through a door into room `$32F2`, 1 to the map, 2 game over,
3 stage finished, 4 game finished. `$3334` = 15 with `$73A4` = 1 fades out first and then does that.

On Dyna Blade's map `$7392` = 1 enters stage `$32EE`; 5 and 6 are the trials (mode 13). `$7392` < 0 is the enemy
that walks there (mode 14).

## Rooms

All rooms are listed at `$FF:000C` (`tools/rooms.py`): 319 in 11 games. 0 Spring Breeze, 1 Dyna Blade, 2 Gourmet Race,
3 The Great Cave Offensive, 4 Revenge of Meta Knight, 5 Milky Way Wishes, 6 The Arena, 8 explanations of the
abilities, 9 and 10 pictures for other scenes.

The explanations are not meant to be played: Start in stages 1 and 2 of game 8 crashes, as the table of pause
screens (`$CF:9CCD`) holds 0 for them.

## Abilities

0 none, 1-19 those that also make a helper, 21 Sleep, 22 and 23 those that are used once; 20 is none.
**A mistake in the game:** `$02:90C3` interrupts a sleeping Kirby by changing only the low half of the address of his
routine. If he has the ability without being asleep, the game's own code runs into nothing. It cannot happen
in play, as he only has it while he sleeps.

## Memory

| Address | What |
|---|---|
| `$32EA`, `$32EE`, `$32F2` | game, stage, room |
| `$32F4` | room number * 4 |
| `$6894`, `$690E` | Kirby's position, x and y |
| `$737C`, `$737E` | health of Kirby and of the helper, 70 (`$46`) when full |
| `$749F`, `$74A1` | their abilities |
| `$77CE`... | health of enemies and bosses, from `$77E6` on |
| `$7F00-$7FFF` | battery save; three files of `$4F` bytes from `$7F04`, `$7F0A-$7F10`: what is done |
