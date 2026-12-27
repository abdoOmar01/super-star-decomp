/* the game itself, put in unchanged */
    .section .rdata, "dr"
    .globl rom
    .balign 16
rom:
    .incbin ROM_FILE

    .globl scenery_data
    .balign 4
scenery_data:
    .incbin SCENERY_FILE
