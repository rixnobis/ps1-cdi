| A program with much more code than there is room for in translation, but never at the same time: six parts of
| 60 routines each, as a game with six scenes has them. Every part runs for a while, then the next one, three
| times around. Prints whether what they wrote is right. How many instructions were interpreted is on the PC's
| last line (host/out/runjit), and in the report of a loader with STATS.

        .equ    I_WritLn, 0x8c
        .equ    F_Exit, 0x06
        .equ    PARTS, 6
        .equ    ROUTINES, 60
        .equ    TIMES, 800

        .text
module: .word   0x4afc,1
        .long   0,0,name - module
        .word   0x0555,0x0101,0x8001,1
        .space  0x16
        .word   0
        .long   start - module,0,1024,512,0,0

        .equ    buffer, -0x8000

start:  moveq   #0,%d7                  | what they should have written, all of it
        moveq   #0,%d6                  | and did
        moveq   #3 - 1,%d5
1:      lea     (code,%pc),%a2
        moveq   #PARTS - 1,%d4
2:      move.w  #TIMES - 1,%d3
3:      movea.l %a2,%a3
        moveq   #ROUTINES - 1,%d2
4:      lea     (buffer,%a6),%a1
        jsr     (%a3)
        lea     (buffer,%a6),%a1
        moveq   #40 - 1,%d1
5:      add.l   (%a1)+,%d6
        dbra    %d1,5b
        add.l   %d0,%d7
        lea     (SIZE,%a3),%a3
        dbra    %d2,4b
        dbra    %d3,3b
        movea.l %a3,%a2
        dbra    %d4,2b
        dbra    %d5,1b
        lea     (good,%pc),%a0
        moveq   #0,%d5
        cmp.l   %d6,%d7
        beq     6f
        lea     (bad,%pc),%a0
        moveq   #1,%d5
6:      moveq   #1,%d0
        moveq   #80,%d1
        trap    #0
        .word   I_WritLn
        move.l  %d5,%d1
        trap    #0
        .word   F_Exit

good:   .ascii  "No check failed.\r"
bad:    .ascii  "BAD what they wrote\r"
name:   .asciz  "phases"

        .balign 2
| Forty longs, and their sum in d0.
        .set    n, 0
code:   .rept   PARTS * ROUTINES
        .set    k, 0
        .rept   40
        move.l  #n * 1000 + k,(4 * k,%a1)
        .set    k, k + 1
        .endr
        move.l  #n * 40000 + 780,%d0
        rts
        .set    n, n + 1
        .endr
        .equ    SIZE, (. - code) / (PARTS * ROUTINES)
