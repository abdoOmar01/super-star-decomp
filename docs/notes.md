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
- **Data behind the call**: `$D0:20EE`, `$D0:2155`.
- Registers are 16 bits wide nearly everywhere; about 30 addresses run with several widths.
- In all recordings the SA-1 takes no interrupt and runs no code from RAM. Interrupts are implemented, but
  so never tested.

## Memory

| Address | What |
|---|---|
| `$32F4` | room number * 4 |
| `$6894`, `$690E` | Kirby's position, x and y |
| `$737C` | Kirby's health, 70 (`$46`) when full |
| `$7F00-$7FFF` | battery save |
