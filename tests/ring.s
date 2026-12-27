| Takes a stream off the disc the way an animation does: 60 pictures of five sectors each go into three buffers
| that take turns, and the program empties one of them in every fourth field, by its count of the display's
| signals. All the rest of the time it looks at the controller. If it gets too slow for the disc, or the count
| too low, a buffer is still full when its turn comes, and the play ends. ring.py makes the disc. With STALL
| (stall.mod) it is too slow on purpose: the loader has to hold the disc back then.

        .equ    I_Open, 0x84
        .equ    I_WritLn, 0x8c
        .equ    I_GetStt, 0x8d
        .equ    I_SetStt, 0x8e
        .equ    F_Exit, 0x06
        .equ    F_Icpt, 0x09
        .equ    F_RTE, 0x1e
        .equ    F_SRqMem, 0x28
        .equ    SS_Play, 0x2d
        .equ    SS_DC, 0x56
        .equ    SS_PT, 0x59
        .equ    SECTORS, 5
        .equ    PICTURES, 60

        .macro  os call
        trap    #0
        .word   \call
        bcs     failed
        .endm
        .macro  dc function
        moveq   #\function,%d2
        moveq   #SS_DC,%d1
        move.w  (vid,%a6),%d0
        os      I_SetStt
        .endm

        .text
module: .word   0x4afc,1
        .long   0,0,name - module
        .word   0x0555,0x0101,0x8001,1
        .space  0x16
        .word   0
        .long   start - module,0,1024,512,0,0

| The program's data, from a6.
        .equ    vid, -0x8000
        .equ    lct, vid + 2
        .equ    path, vid + 4
        .equ    fields, vid + 6         | so many signals of the display
        .equ    ended, vid + 8
        .equ    pcb, vid + 10
        .equ    list, pcb + 26          | buffers by channel
        .equ    ring, list + 128
        .equ    fct, ring + 3 * 28

start:  lea     (handler,%pc),%a0
        os      F_Icpt
        moveq   #3,%d0
        lea     (video,%pc),%a0
        os      I_Open
        move.w  %d0,(vid,%a6)
        moveq   #0,%d3                  | tables for plane A
        moveq   #1,%d4
        moveq   #0,%d5
        dc      0                       | DC_CrFCT
        move.w  %d0,(fct,%a6)
        moveq   #0,%d3
        move.w  #480,%d4
        moveq   #0,%d5
        dc      6                       | DC_CrLCT
        move.w  %d0,(lct,%a6)
        move.w  %d0,%d4
        move.w  (fct,%a6),%d3
        moveq   #0,%d5
        dc      12                      | DC_FLnk
        move.w  (lct,%a6),%d3
        move.w  #478,%d4
        moveq   #7,%d5
        move.l  #0x60000000,%d6
        dc      10                      | DC_WrLI: a signal in the last line
        move.w  (fct,%a6),%d3
        moveq   #0,%d4
        dc      14                      | DC_Exec
        move.w  #500,%d3
        moveq   #0,%d4
        dc      17                      | DC_SSig

        move.l  #3 * SECTORS * 2048,%d0
        os      F_SRqMem
        lea     (ring,%a6),%a0
        moveq   #3 - 1,%d1
1:      clr.l   (%a0)
        move.w  #504,(4,%a0)
        lea     (28,%a0),%a1
        move.l  %a1,(6,%a0)
        move.l  %a2,(10,%a0)
        move.l  #SECTORS,(14,%a0)
        clr.l   (18,%a0)
        clr.l   (24,%a0)
        lea     (SECTORS * 2048,%a2),%a2
        movea.l %a1,%a0
        dbra    %d1,1b
        lea     (ring,%a6),%a1
        move.l  %a1,(ring + 2 * 28 + 6,%a6)
        lea     (list,%a6),%a0
        clr.l   (%a0)
        move.l  %a1,(4,%a0)
        lea     (pcb,%a6),%a1
        clr.w   (%a1)
        move.w  #501,(2,%a1)
        move.l  #1,(4,%a1)
        move.l  #2,(8,%a1)
        clr.w   (12,%a1)
        clr.l   (14,%a1)
        clr.l   (18,%a1)
        move.l  %a0,(22,%a1)
        moveq   #1,%d0
        lea     (movie,%pc),%a0
        os      I_Open
        move.w  %d0,(path,%a6)
        moveq   #SS_Play,%d1
        lea     (pcb,%a6),%a0
        os      I_SetStt

        lea     (ring,%a6),%a3          | the next picture
        moveq   #0,%d7                  | and its number
        moveq   #0,%d5                  | and its last digit
2:      move.w  (vid,%a6),%d0           | wait for the second one, there may be delays
        moveq   #SS_PT,%d1
        moveq   #0,%d2
        os      I_GetStt
        tst.w   (ended,%a6)
        bne     failed
        btst    #0,(ring + 28,%a6)
        beq     2b
        move.w  (fields,%a6),%d6
        subq.w  #4,%d6                  | the first one is for now

3:      move.w  (vid,%a6),%d0
        moveq   #SS_PT,%d1
        moveq   #0,%d2
        os      I_GetStt
        .ifdef  STALL                   | is busy with something else for 24 fields, every tenth picture
        cmp.w   #9,%d5
        bne     5f
        move.w  (fields,%a6),%d0
        sub.w   %d6,%d0
        cmp.w   #4 + 24,%d0
        blt     3b
5:
        .endif
        move.w  (fields,%a6),%d0
        sub.w   %d6,%d0
        cmp.w   #4,%d0
        blt     3b
        btst    #0,(%a3)
        beq     3b
        addq.w  #4,%d6
        movea.l (10,%a3),%a0            | is it the right one?
        cmp.w   (%a0),%d7
        bne     failed
        movea.l (6,%a3),%a0
        clr.l   (24,%a3)
        clr.b   (%a3)
        movea.l %a0,%a3
        addq.w  #1,%d7
        addq.w  #1,%d5
        cmp.w   #10,%d5
        bne     6f
        moveq   #0,%d5
6:      cmp.w   #PICTURES,%d7
        bne     3b

        moveq   #0,%d5
        lea     (good,%pc),%a0
        move.w  (pcb,%a6),%d0
        bpl     4f
failed: moveq   #1,%d5
        lea     (bad,%pc),%a0
4:      moveq   #1,%d0
        moveq   #80,%d1
        trap    #0
        .word   I_WritLn
        move.l  %d5,%d1
        trap    #0
        .word   F_Exit

handler: cmp.w  #500,%d1
        bne     1f
        addq.w  #1,(fields,%a6)
        move.w  #500,%d3
        moveq   #0,%d4
        dc      17
1:      cmp.w   #501,%d1
        bne     2f
        st      (ended,%a6)
2:      os      F_RTE

good:   .ascii  "No check failed.\r"
bad:    .ascii  "BAD the stream broke off\r"
video:  .asciz  "/vid"
movie:  .asciz  "MOVIE.RTF"
name:   .asciz  "ring"
