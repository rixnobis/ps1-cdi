| Plays a file in real time, SS_Play, and checks what comes: the buffers, the signals and
| the times. Writes a line for each check and ends with the number of the ones that
| failed. play.py makes the disc for it.

        .equ    I_Open, 0x84
        .equ    I_Seek, 0x88
        .equ    I_Read, 0x89
        .equ    I_WritLn, 0x8c
        .equ    I_GetStt, 0x8d
        .equ    I_Close, 0x8f
        .equ    I_SetStt, 0x8e
        .equ    F_Exit, 0x06
        .equ    F_Send, 0x08
        .equ    F_Icpt, 0x09
        .equ    F_Sleep, 0x0a
        .equ    F_Time, 0x15
        .equ    F_RTE, 0x1e
        .equ    F_SRqMem, 0x28
        .equ    F_SigMask, 0x57
        .equ    SS_Pos, 5
        .equ    SS_Play, 0x2d
        .equ    SS_Abort, 0x31

        .macro  os call
        trap    #0
        .word   \call
        .endm

| After a call: the error, or zero, has to be this. Prints the line.
        .macro  want error, text
        bcs     9001f
        moveq   #0,%d1
9001:   lea     (9002f,%pc),%a1
        move.l  #\error,%d2
        bsr     result
        bra     9003f
9002:   .ascii  "\text\r"
        .balign 2
9003:
        .endm
| The same for a register that has to be equal to a number.
        .macro  equal register, value, text
        move.l  \register,%d1
        move.l  #\value,%d2
        lea     (9002f,%pc),%a1
        bsr     result
        bra     9003f
9002:   .ascii  "\text\r"
        .balign 2
9003:
        .endm
        .macro  open name, mode
        lea     (\name,%pc),%a0
        moveq   #\mode,%d0
        os      I_Open
        .endm
        .macro  close
        move.w  (path,%a6),%d0
        os      I_Close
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
        .long   8192                    | data
        .long   512                     | stack
        .long   0                       | no initialized data
        .long   0

| The program's data, from a6.
        .equ    path, -0x8000
        .equ    failed, path + 2
        .equ    pcb, path + 4
        .equ    video, pcb + 26         | lists of buffers by channel
        .equ    audio, video + 128
        .equ    data, audio + 64
        .equ    v1, data + 128          | control blocks of buffers
        .equ    v2, v1 + 28
        .equ    d1b, v2 + 28
        .equ    a1b, d1b + 28
        .equ    keep, a1b + 28          | leave a full buffer as it is
        .equ    count, keep + 2         | signals so far
        .equ    log, count + 2          | a word for each of them
        .equ    times, log + 32         | and the time in hundredths
        .equ    word, times + 64
        .equ    line, word + 16
        .equ    c_buffers, 2 * 4 * 2324 + 8 * 2048 + 2 * 2304

        .macro  seek sector
        move.w  (path,%a6),%d0
        move.l  #\sector * 2048,%d1
        os      I_Seek
        .endm
        .macro  play
        clr.w   (count,%a6)
        clr.w   (pcb,%a6)
        move.w  #0x110,(pcb + 2,%a6)
        move.w  (path,%a6),%d0
        moveq   #SS_Play,%d1
        lea     (pcb,%a6),%a0
        os      I_SetStt
        .endm
| Sleeps until there were so many signals. They are masked while this looks, so that none
| comes between that and the sleep, which takes the mask away.
        .macro  until signals
9010:   moveq   #0,%d0
        moveq   #1,%d1
        os      F_SigMask
        cmp.w   #\signals,(count,%a6)
        bge     9011f
        moveq   #0,%d0
        os      F_Sleep
        bra     9010b
9011:   moveq   #0,%d0
        moveq   #0,%d1
        os      F_SigMask
        .endm
        .macro  same16 at, value, text
        moveq   #0,%d3
        move.w  (\at,%a6),%d3
        equal   %d3, \value, "\text"
        .endm
        .macro  same32 at, value, text
        move.l  (\at,%a6),%d3
        equal   %d3, \value, "\text"
        .endm

start:  clr.w   (failed,%a6)
        clr.w   (count,%a6)
        clr.w   (keep,%a6)
        lea     (handler,%pc),%a0
        os      F_Icpt
        want    0, "F$Icpt"

| Signals from the program to itself.
        move.l  #0x12345678,%d4
        move.l  #0x9abcdef0,%d7
        movea.l %d4,%a4
        moveq   #2,%d0
        move.l  #0x300,%d1
        os      F_Send
        cmp.l   #0x12345678,%d4
        bne     1f
        cmp.l   #0x9abcdef0,%d7
        bne     1f
        cmpa.l  %d4,%a4
        bne     1f
        cmp.l   #0x300,%d1
1:      sne     %d0
        and.l   #1,%d0
        equal   %d0, 0, "a signal leaves the registers alone"
        same16  count, 1, "and its routine was called"
        same16  log, 0x300, "with its number"
        moveq   #0,%d0
        moveq   #1,%d1
        os      F_SigMask
        moveq   #2,%d0
        move.w  #0x301,%d1
        os      F_Send
        moveq   #2,%d0
        move.w  #0x302,%d1
        os      F_Send
        same16  count, 1, "a mask holds them back"
        moveq   #0,%d0
        moveq   #-1,%d1
        os      F_SigMask
        same16  count, 3, "until it is gone"
        same32  log + 2, 0x03010302, "and they come in order"

| The buffers: two for video that take turns, one for data, one for sound.
        move.l  #c_buffers,%d0
        os      F_SRqMem
        want    0, "F$SRqMem"
        movea.l %a2,%a4
        lea     (pcb,%a6),%a0
        move.w  #(line - pcb) / 2 - 1,%d0
2:      clr.w   (%a0)+
        dbra    %d0,2b
        lea     (v1,%a6),%a1
        lea     (v2,%a6),%a2
        move.w  #0x101,(4,%a1)
        move.w  #0x102,(4,%a2)
        move.l  %a2,(6,%a1)
        move.l  %a1,(6,%a2)
        moveq   #4,%d0
        move.l  %d0,(14,%a1)
        move.l  %d0,(14,%a2)
        move.l  %a4,(10,%a1)
        lea     (4 * 2324,%a4),%a0
        move.l  %a0,(10,%a2)
        lea     (4 * 2324,%a0),%a0
        move.w  #0x103,(d1b + 4,%a6)
        move.l  #8,(d1b + 14,%a6)
        move.l  %a0,(d1b + 10,%a6)
        lea     (8 * 2048,%a0),%a0
        move.w  #0x104,(a1b + 4,%a6)
        move.l  #2,(a1b + 14,%a6)
        move.l  %a0,(a1b + 10,%a6)
        move.l  %a1,(video,%a6)
        lea     (d1b,%a6),%a0
        move.l  %a0,(data + 8,%a6)
        lea     (a1b,%a6),%a0
        move.l  %a0,(audio + 12,%a6)
        lea     (video,%a6),%a0
        move.l  %a0,(pcb + 14,%a6)
        lea     (audio,%a6),%a0
        move.l  %a0,(pcb + 18,%a6)
        lea     (data,%a6),%a0
        move.l  %a0,(pcb + 22,%a6)

        open    movie, 1
        move.w  %d0,(path,%a6)
        want    0, "open MOVIE.RTF"
        move.l  #1,(pcb + 4,%a6)
        move.l  #0xd,(pcb + 8,%a6)
        play
        want    0, "SS_Play, one record of channels 0, 2 and 3"
        until   8
        same16  count, 8, "eight signals"
        same32  log, 0x01040101, "sound, first picture"
        same32  log + 4, 0x01100102, "a trigger, second picture"
        same32  log + 8, 0x01010103, "picture, data"
        same32  log + 12, 0x01020110, "picture, end of the record"
        same16  pcb, 0x163, "PCB_Stat"
        same32  pcb + 4, 0, "PCB_Rec"
        same16  a1b, 0x0100, "PCL_Ctrl of the sound"
        same16  a1b + 2, 0x645a, "PCL_SMode and PCL_Type"
        same32  a1b + 24, 2 * 2304, "PCL_Cnt"
        same32  audio + 12, 0, "no buffer after it"
        move.l  (4 * 2324,%a4),%d3
        equal   %d3, 0x22000006, "the last picture's first sector"
        move.l  (7 * 2324,%a4),%d3
        equal   %d3, 0x2200006b, "its last"
        moveq   #0,%d3
        move.w  (8 * 2324 - 2,%a4),%d3
        equal   %d3, 1161, "and the end of that"
        movea.l (d1b + 10,%a6),%a0
        move.l  (7 * 2048,%a0),%d3
        equal   %d3, 0x08020007, "the last of the data"
        movea.l (a1b + 10,%a6),%a0
        move.l  (2304,%a0),%d3
        equal   %d3, 0x24030001, "the second of the sound"
        move.w  (path,%a6),%d0
        moveq   #SS_Pos,%d1
        os      I_GetStt
        equal   %d2, 48 * 2048, "SS_Pos"

| From there on: a second record, by its triggers. The last is in a channel that isn't
| selected.
        move.l  #1,(pcb + 4,%a6)
        move.l  #1,(pcb + 8,%a6)
        clr.l   (pcb + 22,%a6)
        play
        want    0, "play the next record"
        move.w  (path,%a6),%d0
        moveq   #SS_Play,%d1
        lea     (pcb,%a6),%a0
        os      I_SetStt
        want    250, "not twice at the same time"
        open    other, 1
        want    0, "open another file"
        lea     (word,%a6),%a0
        moveq   #4,%d1
        os      I_Read
        want    250, "but not read it"
| This time without a sleep. The signals come in the middle of something.
        moveq   #0,%d3
        moveq   #0,%d4
        moveq   #0,%d5
4:      addq.l  #1,%d4
        addq.l  #1,%d5
        cmp.l   %d4,%d5
        beq     5f
        addq.l  #1,%d3
5:      cmp.w   #3,(count,%a6)
        blt     4b
        equal   %d3, 0, "three signals, and nothing gets lost"
        move.l  (times + 4,%a6),%d3
        sub.l   (times,%a6),%d3
        move.l  %d3,(word,%a6)
        cmp.l   #140,%d3                | 112 sectors, 149 hundredths of a second
        blt     3f
        cmp.l   #160,%d3
        bgt     3f
        moveq   #0,%d3
3:      equal   %d3, 0, "at the speed of a player"
        same16  pcb, 0x149, "PCB_Stat"

| To the end of the file.
        seek    162
        lea     (data,%a6),%a0
        move.l  %a0,(pcb + 22,%a6)
        lea     (d1b,%a6),%a0
        move.l  %a0,(data,%a6)
        clr.w   (d1b,%a6)
        clr.l   (d1b + 24,%a6)
        move.l  #99,(pcb + 4,%a6)
        play
        until   1
        same16  pcb, 0x1c9, "the end of the file"
        same32  pcb + 4, 99, "that is no record"
        same32  d1b + 24, 4 * 2048, "four sectors"

| A buffer that nobody empties.
        seek    0
        move.w  #1,(keep,%a6)
        lea     (v1,%a6),%a0
        move.l  %a0,(6,%a0)
        move.l  %a0,(video,%a6)
        clr.w   (%a0)
        clr.l   (24,%a0)
        play
        until   2
        same32  log, 0x01010110, "full, and an end"
        same16  pcb, 0x8100, "with an error"
        same16  pcb + 2, 244, "this one"

| And one that is stopped.
        seek    0
        clr.l   (pcb + 14,%a6)
        play
        want    0, "play again"
        move.w  (path,%a6),%d0
        moveq   #SS_Abort,%d1
        os      I_SetStt
        want    0, "SS_Abort"
        until   1
        same16  pcb, 0x8100, "its status"
        same16  pcb + 2, 0x60a, "and E$Abort"
        open    other, 1
        lea     (word,%a6),%a0
        moveq   #4,%d1
        os      I_Read
        same32  word, 0x4f746865, "now the other file can be read"

        moveq   #0,%d1
        move.w  (failed,%a6),%d1
        bne     7f
        lea     (good,%pc),%a0
        moveq   #1,%d0
        moveq   #80,%d1
        os      I_WritLn
        moveq   #0,%d1
7:      os      F_Exit

| Writes the signal down, and makes a full picture buffer free again.
handler: move.w (count,%a6),%d2
        cmp.w   #16,%d2
        bge     1f
        add.w   %d2,%d2
        lea     (log,%a6),%a0
        move.w  %d1,(%a0,%d2.w)
        add.w   %d2,%d2
        move.w  %d2,%d7
        move.w  %d1,%d6
        moveq   #3,%d0
        os      F_Time
        and.l   #0xffff,%d3
        mulu    #100,%d0                | the lower half is enough
        add.l   %d3,%d0
        lea     (times,%a6),%a0
        move.l  %d0,(%a0,%d7.w)
        addq.w  #1,(count,%a6)
        tst.w   (keep,%a6)
        bne     1f
        lea     (v1,%a6),%a0
        cmp.w   #0x101,%d6
        beq     2f
        lea     (v2,%a6),%a0
        cmp.w   #0x102,%d6
        bne     1f
2:      clr.w   (%a0)
        clr.l   (24,%a0)
1:      moveq   #-1,%d4                 | the registers are not its own
        movea.l %d4,%a4
        os      F_RTE

| d1 and d2 have to be the same; a1 is what this was about.
result: movem.l %d0-%d7/%a0-%a3,-(%sp)
        lea     (ok,%pc),%a0
        cmp.l   #0x10000,%d2
        bcc     1f
        and.l   #0xffff,%d1             | only the low word of an error counts
1:      cmp.l   %d1,%d2
        beq     2f
        addq.w  #1,(failed,%a6)
        lea     (bad,%pc),%a0
2:      lea     (line,%a6),%a2
        movea.l %a2,%a3
        moveq   #4 - 1,%d0
3:      move.b  (%a0)+,(%a2)+
        dbra    %d0,3b
4:      move.b  (%a1)+,(%a2)+
        cmp.b   #13,(-1,%a2)
        bne     4b
        movea.l %a3,%a0
        moveq   #1,%d0
        moveq   #80,%d1
        os      I_WritLn
        movem.l (%sp)+,%d0-%d7/%a0-%a3
        rts

        .balign 2
ok:     .ascii  "ok  "
bad:    .ascii  "BAD "
good:   .ascii  "No check failed.\r"
movie:  .asciz  "MOVIE.RTF"
other:  .asciz  "OTHER.TXT"
name:   .asciz  "play"
        .balign 2
end:
