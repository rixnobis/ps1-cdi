| The graphics cursor alone, in front of the backdrop: an arrow that goes around on its own and over all
| edges of the screen. Then it blinks, with pixels of half the width, in the other color, and not at all.
| With STEPS it stays where it is after so many fields.

        .equ    SS_GC, 0x52
        .equ    GC_Pos, 0
        .equ    GC_Show, 1
        .equ    GC_Ptn, 3
        .equ    GC_Col, 4
        .equ    GC_Blnk, 5
        .equ    GC_Org, 6
        .equ    PART, 256               | fields for each way to show it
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

        .macro  gc function
        moveq   #\function,%d2
        moveq   #SS_GC,%d1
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
        .equ    count, path + 10

start:  moveq   #3,%d0                  | read and write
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
        move.w  (fct,%a6),%d3
        moveq   #0,%d4
        dc      DC_Exec

        moveq   #0,%d3                  | the tip of the arrow
        move.l  #0x00100010,%d4
        moveq   #0,%d5
        lea     (arrow,%pc),%a0
        gc      GC_Ptn
        move.l  #0xffff8000,%d3         | yellow
        gc      GC_Col
        moveq   #0x10,%d3               | always on
        gc      GC_Blnk
        move.l  #0xffe0ffe0,%d3         | 16 lines up, and as much to the left
        gc      GC_Org
        gc      GC_Show
        clr.w   (count,%a6)

loop:   move.l  (event,%a6),%d0
        moveq   #4,%d1                  | Ev$Wait, for a one
        moveq   #1,%d2
        moveq   #1,%d3
        os      F_Event
        .ifdef  STEPS
        cmp.w   #STEPS,(count,%a6)
        beq     loop
        .endif
        addq.w  #1,(count,%a6)
        move.w  (count,%a6),%d3
        move.w  %d3,%d4
        mulu    #5,%d3
        divu    #832,%d3                | the remainder is the column, then the line below it
        mulu    #3,%d4
        divu    #544,%d4
        clr.w   %d3
        swap    %d4
        move.w  %d4,%d3
        gc      GC_Pos

        move.w  (count,%a6),%d0
        cmp.w   #PART,%d0
        bne     1f
        moveq   #0x21,%d3
        gc      GC_Blnk
1:      cmp.w   #PART * 2,(count,%a6)
        bne     2f
        moveq   #0,%d3
        move.l  #0x00100010,%d4
        moveq   #1,%d5
        lea     (arrow,%pc),%a0
        gc      GC_Ptn
        move.l  #0x8011,%d3
        gc      GC_Blnk
2:      cmp.w   #PART * 3,(count,%a6)
        bne     loop
        moveq   #0,%d3
        move.l  #0x00100010,%d4
        moveq   #0,%d5
        lea     (arrow,%pc),%a0
        gc      GC_Ptn
        moveq   #0x10,%d3
        gc      GC_Blnk
        clr.w   (count,%a6)
        bra     loop

failed: and.l   #0xffff,%d1
        trap    #0
        .word   F_Exit

        .balign 4
table:  .long   0xc0000000              | both planes are off
        .long   0xc1800008
        .long   0xc2000000
        .long   0xd8000001              | blue behind it
tableend:
arrow:  .word   0x8000,0xc000,0xe000,0xf000,0xf800,0xfc00,0xfe00,0xff00
        .word   0xff80,0xffc0,0xfc00,0xee00,0xce00,0x8700,0x0700,0x0300
video:  .asciz  "/vid"
evname: .asciz  "line_event"
name:   .asciz  "cursor"
        .balign 2
end:
