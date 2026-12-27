| Reads a DYUV picture from the disc, fades it in, and out and in again every
| few seconds. The picture stays packed in memory. aurora.py makes it.

        .equ    I_Open, 0x84
        .equ    I_Read, 0x89
        .equ    I_SetStt, 0x8e
        .equ    I_Close, 0x8f
        .equ    F_Exit, 0x06
        .equ    F_Event, 0x53
        .equ    F_SRqCMem, 0x5c
        .equ    SS_DC, 0x56
        .equ    DC_CrFCT, 0
        .equ    DC_WrFCT, 2
        .equ    DC_WrFI, 4
        .equ    DC_CrLCT, 6
        .equ    DC_WrLI, 10
        .equ    DC_FLnk, 12
        .equ    DC_Exec, 14
        .equ    BYTES, 384 * 280
        .equ    HOLD, 300               | fields between two fades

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
        .long   32                      | data
        .long   512                     | stack
        .long   0                       | no initialized data
        .long   0

| The program's data, from a6.
        .equ    path, -0x8000
        .equ    fct, path + 2
        .equ    lct, path + 4
        .equ    event, path + 6
        .equ    picture, path + 10
        .equ    level, path + 14        | twice the brightness
        .equ    step, path + 16
        .equ    rest, path + 18

start:  moveq   #1,%d0
        lea     (file,%pc),%a0
        os      I_Open
        move.w  %d0,%d7
        move.l  #BYTES,%d0              | in the memory of plane A
        move.l  #0x80,%d1
        os      F_SRqCMem
        move.l  %a2,(picture,%a6)
        move.w  %d7,%d0
        move.l  #BYTES,%d1
        movea.l %a2,%a0
        os      I_Read
        move.w  %d7,%d0
        os      I_Close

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
        moveq   #(tableend - table) / 4,%d4
        moveq   #0,%d5
        dc      DC_CrFCT
        move.w  %d0,(fct,%a6)
        moveq   #0,%d3
        move.w  #480,%d4
        moveq   #0,%d5
        dc      DC_CrLCT
        move.w  %d0,(lct,%a6)
        move.w  (fct,%a6),%d3
        moveq   #0,%d4
        moveq   #(tableend - table) / 4,%d5
        lea     (table,%pc),%a0
        dc      DC_WrFCT
        move.w  (fct,%a6),%d3
        move.w  (lct,%a6),%d4
        moveq   #0,%d5
        dc      DC_FLnk
        move.w  (lct,%a6),%d3           | the last line of the screen wakes us up
        move.w  #478,%d4
        moveq   #0,%d5
        move.l  #0x60000000,%d6
        dc      DC_WrLI
        move.w  (lct,%a6),%d3           | the middle 240 of the 280 lines
        moveq   #0,%d4
        moveq   #0,%d5
        move.l  (picture,%a6),%d6
        add.l   #384 * 20,%d6
        or.l    #0x40000000,%d6
        dc      DC_WrLI
        clr.w   (level,%a6)
        move.w  #1,(step,%a6)
        clr.w   (rest,%a6)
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
1:      move.w  (level,%a6),%d0
        add.w   (step,%a6),%d0
        move.w  %d0,(level,%a6)
        beq     3f
        cmp.w   #126,%d0
        bne     2f
        move.w  #HOLD,(rest,%a6)
3:      neg.w   (step,%a6)
2:      moveq   #0,%d5
        move.w  %d0,%d5
        lsr.w   #1,%d5
        or.l    #0xdb000000,%d5         | the share of A in the picture, 0 to 63
        move.w  (fct,%a6),%d3
        moveq   #(share - table) / 4,%d4
        dc      DC_WrFI
        bra     loop

failed: and.l   #0xffff,%d1
        trap    #0
        .word   F_Exit

        .balign 4
table:  .long   0xc0000005              | plane A has DYUV, B is off
        .long   0xc1800008              | no mixing; A has no holes
        .long   0xc2000000              | A in front
        .long   0x78000001              | plain lines, 8 bits
        .long   0xca108080              | Y, U and V at the start of each line
share:  .long   0xdb000000
        .long   0xd8000000              | black behind it
tableend:
file:   .asciz  "PICTURES/AURORA.DYU"
video:  .asciz  "/vid"
evname: .asciz  "line_event"
name:   .asciz  "aurora"
