| Shows the scenes that scenes.py made, for five seconds each, from the files
| SCENES/0, SCENES/1 and so on, over and over. A scene is
|       number of instructions for the FCT of plane A, and of plane B
|       the two FCTs
|       an LCT of 240 lines for plane A
|       the pixels of both
| and a Load Display Line Start Pointer instruction in it has an offset into the
| pixels.

        .equ    I_Open, 0x84
        .equ    I_Read, 0x89
        .equ    I_GetStt, 0x8d
        .equ    I_SetStt, 0x8e
        .equ    I_Close, 0x8f
        .equ    F_Exit, 0x06
        .equ    F_Event, 0x53
        .equ    F_SRtMem, 0x29
        .equ    F_SRqCMem, 0x5c
        .equ    SS_Size, 2
        .equ    SS_DC, 0x56
        .equ    DC_CrFCT, 0
        .equ    DC_WrFCT, 2
        .equ    DC_DlFCT, 5
        .equ    DC_CrLCT, 6
        .equ    DC_WrLCT, 8
        .equ    DC_DlLCT, 11
        .equ    DC_FLnk, 12
        .equ    DC_Exec, 14
        .equ    FIELDS, 300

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
        .equ    lct, path + 2
        .equ    old, path + 4           | the tables and the memory of the scene before
        .equ    event, path + 16
        .equ    next, path + 20
        .equ    file, path + 24         | the name of the scene
        .equ    oldsize, path + 40
        .equ    size, path + 44

start:  moveq   #3,%d0                  | read and write
        lea     (video,%pc),%a0
        os      I_Open
        move.w  %d0,(path,%a6)
        moveq   #0,%d0
        moveq   #0,%d1
        lea     (evname,%pc),%a0
        os      F_Event                 | Ev$Link
        move.l  %d0,(event,%a6)
        clr.l   (old,%a6)
        lea     (scene,%pc),%a0
        lea     (file,%a6),%a1
        moveq   #5 - 1,%d0
1:      move.w  (%a0)+,(%a1)+
        dbra    %d0,1b

again:  move.b  #'0',(file + 7,%a6)
show:   moveq   #1,%d0
        lea     (file,%a6),%a0
        trap    #0
        .word   I_Open
        bcs     again
        move.w  %d0,%d7
        moveq   #SS_Size,%d1
        os      I_GetStt
        move.l  %d2,(size,%a6)
        move.l  %d2,%d6
        move.l  %d2,%d0
        move.l  #0x80,%d1
        os      F_SRqCMem
        move.l  %a2,%a4
        move.w  %d7,%d0
        move.l  %d6,%d1
        movea.l %a4,%a0
        os      I_Read
        move.w  %d7,%d0
        os      I_Close

        movem.l (%a4),%d3-%d4           | the addresses of the pixels
        add.l   %d4,%d3
        add.l   #240 * 8,%d3
        move.l  %d3,%d0
        lsl.l   #2,%d0
        add.l   %a4,%d0
        addq.l  #8,%d0
        lea     (8,%a4),%a0
2:      cmp.b   #0x40,(%a0)
        bne     3f
        add.l   %d0,(%a0)
3:      addq.l  #4,%a0
        subq.l  #1,%d3
        bne     2b

        lea     (8,%a4),%a3
        moveq   #0,%d3                  | plane A
        move.l  (%a4),%d7
        bsr     table
        move.w  %d5,%a5
        moveq   #1,%d3                  | and B
        move.l  (4,%a4),%d7
        bsr     table
        move.w  %d5,(next,%a6)
        moveq   #0,%d3
        move.w  #480,%d4
        moveq   #0,%d5
        dc      DC_CrLCT
        move.w  %d0,(lct,%a6)
        move.w  %d0,%d3
        moveq   #0,%d4
        moveq   #0,%d5
        move.w  #480,%d6
        moveq   #8,%d7
        movea.l %a3,%a0
        dc      DC_WrLCT
        move.w  %a5,%d3
        move.w  (lct,%a6),%d4
        moveq   #0,%d5
        dc      DC_FLnk
        move.w  %a5,%d3
        move.w  (next,%a6),%d4
        dc      DC_Exec

        move.l  (old,%a6),%d0           | the scene before is not needed anymore
        beq     4f
        move.w  (old + 4,%a6),%d3
        dc      DC_DlFCT
        move.w  (old + 6,%a6),%d3
        dc      DC_DlFCT
        move.w  (old + 8,%a6),%d3
        dc      DC_DlLCT
        movea.l (old,%a6),%a2
        move.l  (oldsize,%a6),%d0
        os      F_SRtMem
4:      move.l  %a4,(old,%a6)
        move.l  (size,%a6),(oldsize,%a6)
        move.w  %a5,(old + 4,%a6)
        move.w  (next,%a6),(old + 6,%a6)
        move.w  (lct,%a6),(old + 8,%a6)
        move.w  #FIELDS - 1,%d7
5:      move.l  (event,%a6),%d0
        moveq   #4,%d1                  | Ev$Wait, for a one
        moveq   #1,%d2
        moveq   #1,%d3
        os      F_Event
        dbra    %d7,5b
        addq.b  #1,(file + 7,%a6)
        bra     show

| Makes an FCT for plane d3 from the d7 instructions at a3, to d5.
table:  move.w  %d7,%d4
        moveq   #0,%d5
        dc      DC_CrFCT
        move.w  %d0,%d6
        move.w  %d0,%d3
        moveq   #0,%d4
        move.w  %d7,%d5
        movea.l %a3,%a0
        dc      DC_WrFCT
        lsl.l   #2,%d7
        adda.l  %d7,%a3
        move.w  %d6,%d5
        rts

failed: and.l   #0xffff,%d1
        trap    #0
        .word   F_Exit

        .balign 2
scene:  .asciz  "SCENES/0"
video:  .asciz  "/vid"
evname: .asciz  "line_event"
name:   .asciz  "scenes"
