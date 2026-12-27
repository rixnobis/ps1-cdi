| What a game with a side view asks for in every step: a wall of 768 by 240 pixels in plane B, of
| which 384 columns are seen and move by two in every step, by another address for each of the
| lines; and four figures of 48 by 64 pixels in plane A, that the program takes away and draws
| again itself, pixel by pixel. With FRAMES they are routines that draw them, one for each picture, and with
| LOADED those are copied to other memory first, as if they came from the disc.

        .equ    I_Open, 0x84
        .equ    I_SetStt, 0x8e
        .equ    F_Exit, 0x06
        .equ    F_Event, 0x53
        .equ    F_SRqCMem, 0x5c
        .equ    SS_DC, 0x56
        .equ    DC_CrFCT, 0
        .equ    DC_WrFCT, 2
        .equ    DC_CrLCT, 6
        .equ    DC_WrLCT, 8
        .equ    DC_WrLI, 10
        .equ    DC_FLnk, 12
        .equ    DC_Exec, 14
        .equ    WIDTH, 768
        .equ    FIGURES, 4
        .equ    WIDE, 48
        .equ    HIGH, 64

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
        .long   4300                    | data
        .long   512                     | stack
        .long   0                       | no initialized data
        .long   0

| The program's data, from a6.
        .equ    path, -0x8000
        .equ    lct, path + 2
        .equ    fcta, path + 4
        .equ    fctb, path + 6
        .equ    event, path + 8
        .equ    front, path + 12        | the pixels of plane A
        .equ    wall, path + 16         | and of plane B
        .equ    left, path + 20         | the first column that is seen
        .equ    step, path + 22
        .equ    count, path + 24
        .equ    places, path + 28       | where the figures are
        .equ    routines, path + 48
        .equ    figure, path + 64
        .equ    lines, figure + WIDE * HIGH

start:  moveq   #3,%d0                  | read and write
        lea     (video,%pc),%a0
        os      I_Open
        move.w  %d0,(path,%a6)
        moveq   #0,%d0
        moveq   #0,%d1
        lea     (evname,%pc),%a0
        os      F_Event                 | Ev$Link
        move.l  %d0,(event,%a6)
        move.l  #384 * 240,%d0
        move.l  #0x80,%d1
        os      F_SRqCMem
        move.l  %a2,(front,%a6)
        move.l  #WIDTH * 240,%d0
        move.l  #0x81,%d1
        os      F_SRqCMem
        move.l  %a2,(wall,%a6)

        .ifdef  FRAMES
        lea     (module,%pc),%a0
        add.l   #frames - module,%a0
        .ifdef  LOADED
        move.l  #framesend - frames,%d0
        move.l  #0x80,%d1
        os      F_SRqCMem
        movea.l %a2,%a1
        move.l  #(framesend - frames) / 4 - 1,%d0
1:      move.l  (%a0)+,(%a1)+
        dbra    %d0,1b
        movea.l %a2,%a0
        .endif
        move.l  %a0,(routines,%a6)
        .endif

        movea.l (front,%a6),%a0         | nothing in front
        move.w  #384 * 240 / 4 - 1,%d0
1:      clr.l   (%a0)+
        dbra    %d0,1b

        movea.l (wall,%a6),%a0          | bricks of 32 by 16, each with its own shade
        moveq   #0,%d1
2:      moveq   #0,%d0
3:      move.w  %d1,%d2
        and.w   #16,%d2                 | every other row is half a brick to the right
        add.w   %d0,%d2
        move.w  %d2,%d3
        and.w   #31,%d3
        cmp.w   #2,%d3
        bcs     4f
        move.w  %d1,%d4
        and.w   #15,%d4
        cmp.w   #2,%d4
        bcs     4f
        lsr.w   #5,%d2
        move.w  %d1,%d5
        lsr.w   #4,%d5
        mulu    #7,%d5
        add.w   %d5,%d2
        mulu    #37,%d2
        and.w   #63,%d2
        add.w   %d4,%d2                 | darker to the bottom
        lsr.w   #1,%d3
        add.w   %d3,%d2
        addq.w  #1,%d2
        bra     5f
4:      moveq   #0,%d2
5:      move.b  %d2,(%a0)+
        addq.w  #1,%d0
        cmp.w   #WIDTH,%d0
        bne     3b
        addq.w  #1,%d1
        cmp.w   #240,%d1
        bne     2b

        lea     (figure,%a6),%a0        | a figure: a lozenge with stripes
        moveq   #0,%d1
6:      moveq   #0,%d0
7:      move.w  %d0,%d2
        sub.w   #WIDE / 2,%d2
        bpl     8f
        neg.w   %d2
8:      move.w  %d1,%d3
        sub.w   #HIGH / 2,%d3
        bpl     9f
        neg.w   %d3
9:      mulu    #4,%d2
        mulu    #3,%d3
        add.w   %d2,%d3
        moveq   #0,%d4
        cmp.w   #110,%d3
        bcc     10f
        move.w  %d0,%d4
        add.w   %d1,%d4
        and.w   #31,%d4
        addq.w  #1,%d4
10:     move.b  %d4,(%a0)+
        addq.w  #1,%d0
        cmp.w   #WIDE,%d0
        bne     7b
        addq.w  #1,%d1
        cmp.w   #HIGH,%d1
        bne     6b

        moveq   #0,%d3
        move.w  #(tableb - tablea) / 4,%d4
        moveq   #0,%d5
        dc      DC_CrFCT
        move.w  %d0,(fcta,%a6)
        moveq   #1,%d3
        move.w  #(tableend - tableb) / 4,%d4
        moveq   #0,%d5
        dc      DC_CrFCT
        move.w  %d0,(fctb,%a6)
        moveq   #1,%d3
        move.w  #480,%d4
        moveq   #0,%d5
        dc      DC_CrLCT
        move.w  %d0,(lct,%a6)
        move.w  (fcta,%a6),%d3
        moveq   #0,%d4
        move.w  #(tableb - tablea) / 4,%d5
        lea     (tablea,%pc),%a0
        dc      DC_WrFCT
        move.w  (fctb,%a6),%d3
        moveq   #0,%d4
        move.w  #(tableend - tableb) / 4,%d5
        lea     (tableb,%pc),%a0
        dc      DC_WrFCT
        move.w  (fcta,%a6),%d3
        moveq   #(tableb - tablea) / 4 - 1,%d4
        move.l  (front,%a6),%d5
        or.l    #0x40000000,%d5
        dc      4                       | DC_WrFI
        move.w  (fctb,%a6),%d3
        move.w  (lct,%a6),%d4
        moveq   #0,%d5
        dc      DC_FLnk
        move.w  (lct,%a6),%d3           | the last line of the screen wakes us up
        move.w  #478,%d4
        moveq   #1,%d5
        move.l  #0x60000000,%d6
        dc      DC_WrLI
        clr.w   (left,%a6)
        clr.w   (count,%a6)
        move.w  #2,(step,%a6)
        lea     (places,%a6),%a0
        moveq   #FIGURES - 1,%d0
11:     move.l  (front,%a6),(%a0)+
        dbra    %d0,11b
        .ifdef  LINKS                   | every row has a link, to the next one
        moveq   #0,%d7
13:     move.w  (lct,%a6),%d3
        move.w  %d7,%d4
        move.w  (lct,%a6),%d5
        addq.w  #LINKS,%d7
        move.w  %d7,%d6
        dc      13                      | DC_LLnk
        cmp.w   #474,%d7
        blt     13b
        .endif
        .ifdef  EVERY                   | and every line sets what is set already
        lea     (lines,%a6),%a0
        move.w  #240 - 1,%d1
12:     move.l  #0xdc00003f,(%a0)+
        dbra    %d1,12b
        move.w  (lct,%a6),%d3
        moveq   #0,%d4
        moveq   #0,%d5
        move.w  #480,%d6
        moveq   #1,%d7
        lea     (lines,%a6),%a0
        dc      DC_WrLCT
        .endif
        bsr     place
        move.w  (fcta,%a6),%d3
        move.w  (fctb,%a6),%d4
        dc      DC_Exec

loop:   move.l  (event,%a6),%d0
        moveq   #4,%d1                  | Ev$Wait, for a one
        moveq   #1,%d2
        moveq   #1,%d3
        os      F_Event
        .ifdef  STEPS                   | so many, and then it stays
        cmp.w   #STEPS,(count,%a6)
        beq     loop
        .endif
        addq.w  #1,(count,%a6)
        move.w  (left,%a6),%d0
        add.w   (step,%a6),%d0
        move.w  %d0,(left,%a6)
        beq     1f
        cmp.w   #WIDTH - 384,%d0
        bne     2f
1:      neg.w   (step,%a6)
2:      bsr     place

        lea     (places,%a6),%a3        | takes the figures away
        moveq   #FIGURES - 1,%d3
        moveq   #0,%d0
3:      movea.l (%a3)+,%a1
        moveq   #HIGH - 1,%d2
4:      .rept   WIDE / 4
        move.l  %d0,(%a1)+
        .endr
        lea     (384 - WIDE,%a1),%a1
        dbra    %d2,4b
        dbra    %d3,3b

        lea     (places,%a6),%a3        | and draws them at other places
        moveq   #0,%d3
5:      move.w  (count,%a6),%d0
        move.w  %d3,%d1
        addq.w  #1,%d1
        mulu    %d1,%d0                 | each at another speed, to the right and back
        add.w   %d0,%d0                 | an even column, for the longs above
        and.w   #126,%d0
        cmp.w   #64,%d0
        bcs     6f
        neg.w   %d0
        add.w   #126,%d0
6:      move.w  %d3,%d1
        mulu    #80,%d1
        add.w   %d1,%d0
        move.w  %d3,%d1
        mulu    #40 * 384,%d1
        add.w   %d0,%d1
        add.l   #20 * 384,%d1
        add.l   (front,%a6),%d1
        move.l  %d1,(%a3)+
        movea.l %d1,%a1
        .ifdef  FRAMES                  | figures as code, one routine for each frame
        move.w  (count,%a6),%d0
        add.w   %d3,%d0
        and.w   #FRAMES - 1,%d0
        lsl.w   #2,%d0
        movea.l (routines,%a6),%a0
        move.l  (%a0,%d0.w),%d0
        jsr     (%a0,%d0.l)
        addq.w  #1,%d3
        cmp.w   #FIGURES,%d3
        bne     5b
        bra     loop
        .endif
        lea     (figure,%a6),%a0
        moveq   #HIGH - 1,%d2
7:      moveq   #WIDE - 1,%d1
8:      move.b  (%a0)+,%d0
        beq     9f
        move.b  %d0,(%a1)
9:      addq.l  #1,%a1
        dbra    %d1,8b
        lea     (384 - WIDE,%a1),%a1
        dbra    %d2,7b
        addq.w  #1,%d3
        cmp.w   #FIGURES,%d3
        bne     5b
        bra     loop

| Puts the address of every line of the wall into the line table.
place:  moveq   #0,%d0
        move.w  (left,%a6),%d0
        add.l   (wall,%a6),%d0
        or.l    #0x40000000,%d0
        lea     (lines,%a6),%a0
        move.w  #240 - 1,%d1
1:      move.l  %d0,(%a0)+
        add.l   #WIDTH,%d0
        dbra    %d1,1b
        move.w  (lct,%a6),%d3
        moveq   #0,%d4
        .ifdef  COLUMN                  | not in front
        moveq   #COLUMN,%d5
        .else
        moveq   #0,%d5
        .endif
        move.w  #480,%d6
        moveq   #1,%d7
        lea     (lines,%a6),%a0
        dc      DC_WrLCT
        rts

failed: and.l   #0xffff,%d1
        trap    #0
        .word   F_Exit

        .balign 4
tablea: .long   0xc0000303              | both planes have 7-bit pixels
        .long   0xc1800801              | no mixing; A is transparent at the key
        .long   0xc2000000              | A in front
        .long   0x78000001
        .long   0xc4101010              | the key: color 0
        .long   0xc7000000              | all bits of it
        .long   0xdb00003f              | both in full
        .long   0xd8000000
        .long   0xc3000000
        .long   0x80101010
        .set    n, 1
        .rept   32                      | the figures, orange
        .long   (0x80 + n) << 24 + (110 + n * 4) << 16 + (50 + n * 3) << 8 + 20
        .set    n, n + 1
        .endr
        .long   0                       | the address of the pixels
tableb: .long   0x78000001
        .long   0xdc00003f
        .long   0xc3000002
        .long   0x801c1c20
        .set    n, 1
        .rept   63                      | the bricks, blue
        .long   (0x80 + n) << 24 + (24 + n) << 16 + (30 + n) << 8 + (50 + n)
        .set    n, n + 1
        .endr
        .long   0xc3000003
        .set    n, 0
        .rept   64
        .long   (0x80 + n) << 24 + (87 + n) << 16 + (93 + n) << 8 + (113 + n)
        .set    n, n + 1
        .endr
tableend:
video:  .asciz  "/vid"
evname: .asciz  "line_event"
name:   .asciz  "walk"
        .balign 4

| At the end, as what is behind it is out of reach.
        .ifdef  FRAMES
        .balign 4
frames: .set    n, 0
        .rept   FRAMES
        .long   frame0 - frames + n * (frame1 - frame0)
        .set    n, n + 1
        .endr
        .macro  row color
        .set    x, 0
        .rept   WIDE / 4
        .if     (x + y / 2 + n * 2) % 16 < 10
        move.l  #(\color + x) * 0x01010101,(x * 4,%a1)
        .else
        move.l  #(\color + x) * 0x01010101 + 0x01000100,(x * 4,%a1)
        .endif
        .set    x, x + 1
        .endr
        lea     (384,%a1),%a1
        .endm
        .set    n, 0
        .rept   FRAMES
        .if     n == 0
frame0:
        .endif
        .if     n == 1
frame1:
        .endif
        .set    y, 0
        .rept   HIGH
        row     ((y + n * 8) % 64) / 4 + 1
        .set    y, y + 1
        .endr
        rts
        .set    n, n + 1
        .endr
        .balign 4
framesend:
        .endif
        .balign 4
