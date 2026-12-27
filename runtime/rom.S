/* the game itself, put in unchanged */
    .section .rdata, "dr"
    .globl rom
    .balign 16
rom:
    .incbin ROM_FILE
