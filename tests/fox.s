| Shows a run-length coded picture (RL7) that is 40 lines taller than the
| screen, and moves it up and down by one line in every field, as the Green
| Book has it in V.5.3.2.2: another address for the first line. It rests for a
| second at both ends. The stars are holes with the backdrop behind them.
| fox.py makes the picture. With DISC it is not in the module, but in a file on
| the disc.

        .equ    I_Open, 0x84
        .equ    I_Read, 0x89
        .equ    I_GetStt, 0x8d
        .equ    I_SetStt, 0x8e
        .equ    I_Close, 0x8f
        .equ    SS_Size, 2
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
        .equ    MOVES, 40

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
        .equ    line, path + 14         | the line of the picture at the top
        .equ    step, path + 16
        .equ    rest, path + 18
        .equ    fields, path + 20

start:  moveq   #3,%d0                  | read and write
        lea     (video,%pc),%a0
        os      I_Open
        move.w  %d0,(path,%a6)
        moveq   #0,%d0
        moveq   #0,%d1
        lea     (evname,%pc),%a0
        os      F_Event                 | Ev$Link
        move.l  %d0,(event,%a6)

        .ifdef  DISC
        moveq   #1,%d0
        lea     (file,%pc),%a0
        os      I_Open
        move.w  %d0,%d7
        moveq   #SS_Size,%d1
        os      I_GetStt
        move.l  %d2,%d6
        move.l  %d2,%d0
        move.l  #0x80,%d1
        os      F_SRqCMem
        move.l  %a2,(picture,%a6)
        move.w  %d7,%d0
        move.l  %d6,%d1
        movea.l %a2,%a0
        os      I_Read
        move.w  %d7,%d0
        os      I_Close
        .else
        move.l  #packedend - packed,%d0 | the picture has to be in the memory of plane A
        move.l  #0x80,%d1
        os      F_SRqCMem
        move.l  %a2,(picture,%a6)
        lea     (packed,%pc),%a0
        move.w  #(packedend - packed + 3) / 4 - 1,%d0
1:      move.l  (%a0)+,(%a2)+
        dbra    %d0,1b
        .endif

        moveq   #0,%d3                  | tables for plane A
        move.w  #(tableend - table) / 4,%d4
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
        move.w  #(tableend - table) / 4,%d5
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
        clr.w   (line,%a6)
        clr.w   (fields,%a6)
        move.w  #1,(step,%a6)
        move.w  #60,(rest,%a6)
        bsr     place
        move.w  (fct,%a6),%d3
        moveq   #0,%d4
        dc      DC_Exec

loop:   move.l  (event,%a6),%d0
        moveq   #4,%d1                  | Ev$Wait, for a one
        moveq   #1,%d2
        moveq   #1,%d3
        os      F_Event
        addq.w  #1,(fields,%a6)
        move.w  (fields,%a6),%d5        | the stars: white, cyan, white, yellow
        lsr.w   #4,%d5
        and.w   #3,%d5
        lea     (stars,%pc),%a0
        move.b  (%a0,%d5.w),%d5
        and.l   #15,%d5
        or.l    #0xd8000000,%d5
        move.w  (fct,%a6),%d3
        moveq   #(backdrop - table) / 4,%d4
        dc      DC_WrFI
        tst.w   (rest,%a6)
        beq     2f
        subq.w  #1,(rest,%a6)
        bra     loop
2:      move.w  (line,%a6),%d0
        add.w   (step,%a6),%d0
        move.w  %d0,(line,%a6)
        beq     3f
        cmp.w   #MOVES,%d0
        bne     4f
3:      neg.w   (step,%a6)
        move.w  #60,(rest,%a6)
4:      bsr     place
        bra     loop

| Puts the address of the first line into the line table.
place:  move.w  (line,%a6),%d0
        lsl.w   #2,%d0
        lea     (tops,%pc),%a0
        move.l  (%a0,%d0.w),%d6
        add.l   (picture,%a6),%d6
        or.l    #0x40000000,%d6
        move.w  (lct,%a6),%d3
        moveq   #0,%d4
        moveq   #0,%d5
        dc      DC_WrLI
        rts

failed: and.l   #0xffff,%d1
        trap    #0
        .word   F_Exit

        .balign 4
table:  .long   0xc0000003              | plane A has 7-bit pixels, B is off
        .long   0xc1800001              | no mixing; A is transparent at the key
        .long   0xc2000000              | A in front
        .long   0x78000002              | run-length lines, 8 bits
        .long   0xc4eb10eb              | the key: the last color
        .long   0xc7000000              | all bits of it
        .long   0xdb00003f              | A in full
backdrop: .long 0xd800000f
        .incbin "fox.pal"
tableend:
tops:   .incbin "fox.top"
stars:  .byte   15, 11, 15, 14
video:  .asciz  "/vid"
evname: .asciz  "line_event"
name:   .asciz  "fox"
        .balign 4
        .ifdef  DISC
file:   .asciz  "PICTURES/FOX.RL7"
        .else
packed: .incbin "fox.rl7"
        .balign 4
packedend:
        .endif
