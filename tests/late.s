| Shows a run-length picture that isn't there yet: its memory is all zero, and the program writes one
| line of it in each field, as a picture arrives that is shown while it is still being read. No line of what is missing has
| an end. Says at last how many hundredths of a second it took, which should be about 400.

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
        .equ    F_Time, 0x15
        .equ    I_WritLn, 0x8c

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
        .equ    level, path + 14        | when it began
        .equ    step, path + 18         | the next line
        .equ    line, path + 20

start:  move.l  #BYTES,%d0
        move.l  #0x80,%d1
        os      F_SRqCMem
        move.l  %a2,(picture,%a6)
        move.l  #BYTES / 4 - 1,%d1
1:      clr.l   (%a2)+
        subq.l  #1,%d1
        bpl     1b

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
        or.l    #0x40000000,%d6
        dc      DC_WrLI
        move.w  (fct,%a6),%d3
        moveq   #0,%d4
        dc      DC_Exec
        clr.w   (step,%a6)
        bsr     clock
        move.l  %d0,(level,%a6)

loop:   move.l  (event,%a6),%d0
        moveq   #4,%d1                  | Ev$Wait, for a one
        moveq   #1,%d2
        moveq   #1,%d3
        os      F_Event
        movea.l (picture,%a6),%a0
        move.w  (step,%a6),%d0
        move.w  %d0,%d1
        add.w   %d1,%d1
        lsr.w   #2,%d0
        or.w    #0x80,%d0
        lsl.w   #8,%d0
        move.w  %d0,(%a0,%d1.w)         | a color from here to the end of the line
        addq.w  #1,(step,%a6)
        cmp.w   #240,(step,%a6)
        bne     loop
        bsr     clock
        sub.l   (level,%a6),%d0
        lea     (line,%a6),%a1
        moveq   #5 - 1,%d1
2:      divu    #10,%d0
        swap    %d0
        add.b   #'0',%d0
        move.b  %d0,(%a1,%d1.w)
        clr.w   %d0
        swap    %d0
        dbra    %d1,2b
        move.b  #13,(5,%a1)
        movea.l %a1,%a0
        moveq   #1,%d0
        moveq   #6,%d1
        os      I_WritLn
        moveq   #0,%d1
        os      F_Exit

| Hundredths of a second, near enough.
clock:  moveq   #3,%d0
        os      F_Time
        mulu    #100,%d0
        and.l   #0xffff,%d3
        add.l   %d3,%d0
        rts

failed: and.l   #0xffff,%d1
        trap    #0
        .word   F_Exit

        .balign 4
table:  .long   0xc0000003              | plane A has 7-bit pixels, B is off
        .long   0xc1800008              | no mixing; A has no holes
        .long   0xc2000000              | A in front
        .long   0x78000002              | run-length lines, 8 bits
        .long   0xdb00003f              | A in full
        .long   0xd8000000
        .long   0xc3000000              | the first colors
        .set    n, 0
        .rept   64
        .long   0x80101010 + n * 0x01030201
        .set    n, n + 1
        .endr
tableend:
video:  .asciz  "/vid"
evname: .asciz  "line_event"
name:   .asciz  "late"
