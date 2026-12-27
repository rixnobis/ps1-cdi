| Plays music off the disc in real time, SS_Play, below a picture. The file has four
| kinds of sound at the same time, in channels 0 to 3, and this takes the next one each time
| that it starts again. A trigger comes with every beat, and the picture gets brighter for a
| moment then. song.py makes the disc.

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
        .equ    I_Seek, 0x88
        .equ    F_Icpt, 0x09
        .equ    F_RTE, 0x1e
        .equ    SS_Play, 0x2d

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
        .long   64                      | data
        .long   512                     | stack
        .long   0                       | no initialized data
        .long   0

| The program's data, from a6.
        .equ    path, -0x8000
        .equ    fct, path + 2
        .equ    lct, path + 4
        .equ    event, path + 6
        .equ    picture, path + 10
        .equ    fields, path + 14
        .equ    level, path + 16        | twice the brightness
        .equ    beat, path + 18         | the routine for signals sets it
        .equ    song, path + 20         | the path to the file
        .equ    pcb, path + 22

start:  moveq   #3,%d0                  | read and write
        lea     (video,%pc),%a0
        os      I_Open
        move.w  %d0,(path,%a6)
        moveq   #0,%d0
        moveq   #0,%d1
        lea     (evname,%pc),%a0
        os      F_Event                 | Ev$Link
        move.l  %d0,(event,%a6)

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
        move.l  (tops + 20 * 4,%pc),%d6 | the middle of the picture
        add.l   (picture,%a6),%d6
        or.l    #0x40000000,%d6
        move.w  (lct,%a6),%d3
        moveq   #0,%d4
        moveq   #0,%d5
        dc      DC_WrLI
        clr.w   (fields,%a6)
        move.w  #80,(level,%a6)
        clr.w   (beat,%a6)
        move.w  (fct,%a6),%d3
        moveq   #0,%d4
        dc      DC_Exec

        lea     (handler,%pc),%a0
        os      F_Icpt
        moveq   #1,%d0
        lea     (music,%pc),%a0
        os      I_Open
        move.w  %d0,(song,%a6)
        lea     (pcb,%a6),%a0
        moveq   #26 / 2 - 1,%d0
1:      clr.w   (%a0)+
        dbra    %d0,1b
        moveq   #8,%d0
        move.l  %d0,(pcb + 8,%a6)       | channel 3; the first turn makes it 0
        move.w  #0x100,(pcb,%a6)        | as if one had ended

loop:   move.l  (event,%a6),%d0
        moveq   #4,%d1                  | Ev$Wait, for a one
        moveq   #1,%d2
        moveq   #1,%d3
        os      F_Event
        btst    #0,(pcb,%a6)            | the play is finished
        beq     2f
        move.w  (song,%a6),%d0
        moveq   #0,%d1
        os      I_Seek
        move.l  (pcb + 8,%a6),%d0       | the next channel
        add.l   %d0,%d0
        btst    #4,%d0
        beq     1f
        moveq   #1,%d0
1:      move.l  %d0,(pcb + 8,%a6)
        move.w  (pcb + 10,%a6),(pcb + 12,%a6) | and all of it is to be heard
        clr.w   (pcb,%a6)
        move.w  #0x100,(pcb + 2,%a6)
        move.l  #0x7fff,(pcb + 4,%a6)
        move.w  (song,%a6),%d0
        moveq   #SS_Play,%d1
        lea     (pcb,%a6),%a0
        os      I_SetStt
2:      addq.w  #1,(fields,%a6)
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
        tst.w   (beat,%a6)
        beq     3f
        clr.w   (beat,%a6)
        move.w  #127,(level,%a6)
3:      cmp.w   #70,(level,%a6)
        ble     4f
        subq.w  #2,(level,%a6)
4:      moveq   #0,%d5
        move.w  (level,%a6),%d5
        lsr.w   #1,%d5
        or.l    #0xdb000000,%d5         | the share of A in the picture, 0 to 63
        move.w  (fct,%a6),%d3
        moveq   #(share - table) / 4,%d4
        dc      DC_WrFI
        bra     loop

handler: addq.w #1,(beat,%a6)
        trap    #0
        .word   F_RTE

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
share:  .long   0xdb00003f              | A in full
backdrop: .long 0xd800000f
        .incbin "fox.pal"
tableend:
tops:   .incbin "fox.top"
stars:  .byte   15, 11, 15, 14
video:  .asciz  "/vid"
evname: .asciz  "line_event"
music:  .asciz  "SONG.RTF"
name:   .asciz  "song"
        .balign 4
file:   .asciz  "PICTURES/FOX.RL7"
