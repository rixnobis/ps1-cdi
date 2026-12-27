| A circle opens from the fox's nose, while its picture goes from large blocks to single
| pixels, and after some seconds it closes on the nose again. Two matte commands in
| every line are the edges of the circle. The blocks are the pixel hold factor, and lines
| that start at the same address. iris.py makes the picture.

        .equ    I_Open, 0x84
        .equ    I_Read, 0x89
        .equ    I_GetStt, 0x8d
        .equ    I_SetStt, 0x8e
        .equ    I_Close, 0x8f
        .equ    F_Exit, 0x06
        .equ    F_Event, 0x53
        .equ    F_SRqCMem, 0x5c
        .equ    SS_Size, 2
        .equ    SS_DC, 0x56
        .equ    DC_CrFCT, 0
        .equ    DC_WrFCT, 2
        .equ    DC_WrFI, 4
        .equ    DC_CrLCT, 6
        .equ    DC_WrLCT, 8
        .equ    DC_WrLI, 10
        .equ    DC_FLnk, 12
        .equ    DC_Exec, 14
        .equ    LINES, 240
        .equ    COLORS, 130             | with the two banks
        .equ    X, 215                  | the nose
        .equ    Y, 145
        .equ    BIG, 261                | with this radius everything is inside
        .equ    SPEED, 3
        .equ    HOLD, 240               | fields that the picture stays
        .equ    DARK, 60                | and that it is away

        .macro  os call
        trap    #0
        .word   \call
        bcs     failed
        .endm
        .macro  dc function
        moveq   #\function,%d2
        moveq   #SS_DC,%d1
        move.w  (path,%a6),%d0
        os      I_SetStt
        .endm

        .text
module: .word   0x4afc                  | sync
        .word   1                       | revision of the format
        .long   0                       | size
        .long   0                       | owner
        .long   name - module
        .word   0x0555                  | access
        .word   0x0101                  | program, 68000 code
        .word   0x8001                  | reentrant, revision 1
        .word   1                       | edition
        .space  0x16
        .word   0                       | parity
        .long   start - module
        .long   0                       | no trap entry
        .long   3600                    | data
        .long   512                     | stack
        .long   0                       | no initialized data
        .long   0

| The program's data, from a6.
        .equ    path, -0x8000
        .equ    fct, path + 2
        .equ    lct, path + 4
        .equ    radius, path + 6
        .equ    step, path + 8
        .equ    rest, path + 10
        .equ    block, path + 12        | size of the blocks
        .equ    event, path + 16
        .equ    picture, path + 20
        .equ    half, path + 24         | half the width of the circle, by the distance from Y
        .equ    rows, half + 2 * 150    | three instructions for each line

start:  moveq   #1,%d0
        lea     (file,%pc),%a0
        os      I_Open
        move.w  %d0,%d7
        moveq   #SS_Size,%d1
        os      I_GetStt
        move.l  %d2,%d6
        move.l  %d2,%d0
        move.l  #0x80,%d1               | in the memory of plane A
        os      F_SRqCMem
        move.l  %a2,(picture,%a6)
        move.w  %d7,%d0
        move.l  %d6,%d1
        movea.l %a2,%a0
        os      I_Read
        move.w  %d7,%d0
        os      I_Close
        movea.l (picture,%a6),%a0       | offsets to instructions with an address
        move.l  %a0,%d1
        add.l   #0x40000000 + (LINES + COLORS) * 4,%d1
        move.w  #LINES - 1,%d0
1:      add.l   %d1,(%a0)+
        dbra    %d0,1b

        moveq   #3,%d0                  | read and write
        lea     (video,%pc),%a0
        os      I_Open
        move.w  %d0,(path,%a6)
        moveq   #0,%d0
        moveq   #0,%d1
        lea     (evname,%pc),%a0
        os      F_Event                 | Ev$Link
        move.l  %d0,(event,%a6)

        moveq   #0,%d3                  | tables for plane A
        move.w  #(tableend - table) / 4 + COLORS,%d4
        moveq   #0,%d5
        dc      DC_CrFCT
        move.w  %d0,(fct,%a6)
        moveq   #0,%d3
        move.w  #LINES * 2,%d4
        moveq   #0,%d5
        dc      DC_CrLCT
        move.w  %d0,(lct,%a6)
        move.w  (fct,%a6),%d3
        moveq   #0,%d4
        moveq   #(tableend - table) / 4,%d5
        lea     (table,%pc),%a0
        dc      DC_WrFCT
        move.w  (fct,%a6),%d3
        moveq   #(tableend - table) / 4,%d4
        move.w  #COLORS,%d5
        movea.l (picture,%a6),%a0
        lea     (LINES * 4,%a0),%a0
        dc      DC_WrFCT
        move.w  (fct,%a6),%d3
        move.w  (lct,%a6),%d4
        moveq   #0,%d5
        dc      DC_FLnk
        move.w  (lct,%a6),%d3           | the last line of the screen wakes us up
        move.w  #LINES * 2 - 2,%d4
        moveq   #7,%d5
        move.l  #0x60000000,%d6
        dc      DC_WrLI
        clr.w   (radius,%a6)
        move.w  #SPEED,(step,%a6)
        move.w  #DARK,(rest,%a6)
        bsr     draw
        move.w  (fct,%a6),%d3
        moveq   #0,%d4
        dc      DC_Exec

loop:   move.l  (event,%a6),%d0
        moveq   #4,%d1                  | Ev$Wait, for a one
        moveq   #1,%d2
        moveq   #1,%d3
        os      F_Event
        tst.w   (rest,%a6)
        beq     1f
        subq.w  #1,(rest,%a6)
        bra     loop
1:      move.w  (radius,%a6),%d0
        add.w   (step,%a6),%d0
        move.w  %d0,(radius,%a6)
        move.w  #HOLD,%d1
        cmp.w   #BIG,%d0
        beq     2f
        moveq   #DARK,%d1
        tst.w   %d0
        bne     3f
2:      neg.w   (step,%a6)
        move.w  %d1,(rest,%a6)
3:      bsr     draw
        bra     loop

| Makes the table for the radius.
draw:   moveq   #1,%d0                  | closing is sharp; opening, the blocks get smaller
        tst.w   (step,%a6)
        bmi     1f
        move.w  (radius,%a6),%d0
        lsr.w   #4,%d0
        lea     (blocks,%pc),%a0
        move.b  (%a0,%d0.w),%d0
1:      move.w  %d0,(block,%a6)
        move.l  #0xd9000000,%d5
        move.w  %d0,%d5
        cmp.w   #1,%d0
        beq     2f
        bset    #23,%d5                 | hold on
2:      move.w  (fct,%a6),%d3
        moveq   #(hold - table) / 4,%d4
        dc      DC_WrFI

        move.w  (radius,%a6),%d0        | the circle: x * x + y * y - r * r stays below one
        lea     (half,%a6),%a0
        moveq   #0,%d1                  | y
        moveq   #0,%d2                  | that sum
        move.w  %d0,%d3                 | x
        move.w  #150 - 1,%d4
3:      tst.w   %d2
        ble     4f
        tst.w   %d3
        beq     5f
        subq.w  #1,%d3                  | (x - 1) * (x - 1) is less by 2 * x - 1
        sub.w   %d3,%d2
        sub.w   %d3,%d2
        subq.w  #1,%d2
        bra     3b
4:      move.w  %d3,(%a0)+
        add.w   %d1,%d2                 | and (y + 1) * (y + 1) more by 2 * y + 1
        add.w   %d1,%d2
        addq.w  #1,%d2
        addq.w  #1,%d1
        dbra    %d4,3b
        bra     6f
5:      move.w  #-1,(%a0)+              | outside
        dbra    %d4,5b

6:      movea.l (picture,%a6),%a1       | the lines
        lea     (rows,%a6),%a2
        lea     (half + 2 * Y,%a6),%a0
        moveq   #-2,%d6                 | up to the nose, then down
        move.w  (block,%a6),%d7
        moveq   #0,%d5                  | lines until the next address
        moveq   #0,%d0                  | the line
7:      subq.w  #1,%d5
        bpl     8f
        move.w  %d7,%d5
        subq.w  #1,%d5
        move.l  (%a1),%d1
8:      addq.l  #4,%a1
        move.l  %d1,(%a2)+
        move.w  (%a0),%d2
        adda.w  %d6,%a0
        bmi     10f
        move.w  #X,%d3
        sub.w   %d2,%d3
        bpl     9f
        moveq   #0,%d3
9:      add.w   %d3,%d3
        add.l   #0xd0900000,%d3         | register 0: set the flag at the left edge
        move.l  %d3,(%a2)+
        moveq   #0,%d3
        move.w  #X + 1,%d3
        add.w   %d2,%d3
        add.w   %d3,%d3
        add.l   #0xd1800000,%d3         | and register 1: reset it at the right one
        move.l  %d3,(%a2)+
        moveq   #0,%d3
        bra     11f
10:     move.l  #0xd0000000,(%a2)+      | nothing of the circle here
        move.l  #0xd1000000,(%a2)+
11:     addq.w  #1,%d0
        cmp.w   #Y,%d0
        bne     12f
        moveq   #2,%d6
        lea     (half,%a6),%a0
12:     cmp.w   #LINES,%d0
        bne     7b

        move.w  (lct,%a6),%d3
        moveq   #0,%d4
        moveq   #0,%d5
        move.w  #LINES * 2,%d6
        moveq   #3,%d7
        lea     (rows,%a6),%a0
        dc      DC_WrLCT
        rts

failed: and.l   #0xffff,%d1
        trap    #0
        .word   F_Exit

        .balign 4
table:  .long   0xc0000003              | plane A has 7-bit pixels, B is off
        .long   0xc180000b              | no mixing; A is only there where matte flag 0 is set
        .long   0xc2000000              | A in front
        .long   0x78000002              | run-length lines, 8 bits
        .long   0xdb00003f              | A in full
        .long   0xd8000000              | black behind it
        .long   0xd2000000              | no more matte commands behind the first two
hold:   .long   0xd9000001
tableend:
        | by the radius, 16 pixels each
blocks: .byte   48, 40, 32, 24, 20, 16, 12, 10, 8, 6, 5, 4, 3, 2, 1, 1, 1
file:   .asciz  "PICTURES/IRIS.PIC"
video:  .asciz  "/vid"
evname: .asciz  "line_event"
name:   .asciz  "iris"
