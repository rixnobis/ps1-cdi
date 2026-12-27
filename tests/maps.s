| Makes sound maps, has them heard, repeats and mixes them, and checks the times. Writes a line for
| each check and ends with the number of the ones that failed. maps.py makes the disc for it.

        .equ    I_Open, 0x84
        .equ    I_Seek, 0x88
        .equ    I_Read, 0x89
        .equ    I_WritLn, 0x8c
        .equ    I_GetStt, 0x8d
        .equ    I_Close, 0x8f
        .equ    I_SetStt, 0x8e
        .equ    F_Exit, 0x06
        .equ    F_Icpt, 0x09
        .equ    F_Sleep, 0x0a
        .equ    F_Time, 0x15
        .equ    F_RTE, 0x1e
        .equ    F_SRqMem, 0x28
        .equ    F_SigMask, 0x57
        .equ    SS_SM, 0x3b
        .equ    SS_SD, 0x3c
        .equ    SS_SC, 0x3d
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
        .equ    ap, path + 4            | the path to the audio device
        .equ    disc, path + 6
        .equ    count, path + 8         | signals so far
        .equ    last, path + 10         | and the last one
        .equ    began, path + 12
        .equ    status, path + 16       | of a map
        .equ    stat, status + 4
        .equ    chime, stat + 8         | their numbers
        .equ    click, chime + 2
        .equ    blow, click + 2
        .equ    hum, blow + 2
        .equ    both, hum + 2
        .equ    where, both + 2         | the sound of the last one made
        .equ    size, where + 4
        .equ    pcb, size + 4
        .equ    line, pcb + 26

        .macro  sound function, map
        .ifnb   \map
        move.w  (\map,%a6),%d3
        .endif
        moveq   #\function,%d2
        moveq   #SS_SM,%d1
        move.w  (ap,%a6),%d0
        os      I_SetStt
        .endm
        .macro  change function
        moveq   #\function,%d2
        moveq   #SS_SD,%d1
        move.w  (ap,%a6),%d0
        os      I_SetStt
        .endm
| Has a map heard, with this signal at the end.
        .macro  out map, signal
        clr.w   (count,%a6)
        clr.w   (status,%a6)
        move.w  #\signal,(status + 2,%a6)
        bsr     clock
        move.l  %d0,(began,%a6)
        lea     (status,%a6),%a0
        sound   1, \map
        .endm
| Waits for a signal, and wants that it came after so many hundredths of a second, or two more or less.
        .macro  after hundredths, text
        bsr     wait
        bsr     clock
        sub.l   (began,%a6),%d0
        sub.l   #\hundredths - 3,%d0
        cmp.l   #7,%d0
        bcs     9020f
        move.l  %d0,(stat,%a6)
9020:   scc     %d0
        and.l   #1,%d0
        equal   %d0, 0, "\text"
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
        lea     (handler,%pc),%a0
        os      F_Icpt
        open    device, 1
        move.w  %d0,(ap,%a6)
        want    0, "open /ap"

        lea     (chimefile,%pc),%a0     | level C mono, four sectors
        moveq   #4,%d3
        moveq   #4 * 18,%d4
        bsr     load
        move.w  %d0,(chime,%a6)
        lea     (clickfile,%pc),%a0     | level A mono, three
        moveq   #0,%d3
        moveq   #3 * 18,%d4
        bsr     load
        move.w  %d0,(click,%a6)
        lea     (blowfile,%pc),%a0      | level B mono, eight
        moveq   #2,%d3
        move.w  #8 * 18 - 5,%d4         | is made a whole number of sectors
        bsr     load
        move.w  %d0,(blow,%a6)
        lea     (humfile,%pc),%a0       | and four
        moveq   #2,%d3
        moveq   #4 * 18,%d4
        bsr     load
        move.w  %d0,(hum,%a6)

        move.w  (blow,%a6),%d3
        moveq   #0,%d2                  | SM_Info
        moveq   #SS_SM,%d1
        move.w  (ap,%a6),%d0
        os      I_GetStt
        want    0, "SM_Info"
        move.l  (14,%a0),%d3
        equal   %d3, 8 * 2304, "its size"
        moveq   #0,%d3
        move.b  (30,%a0),%d3
        equal   %d3, 0x00, "its coding"
        bsr     state
        want    0x609, "SM_Stat when nothing plays"

| The signal comes when the last sector begins.
        out     chime, 0x201
        want    0, "a chime"
        same16  status, 0, "its status"
        after   64, "ends after three sectors of level C"
        same16  last, 0x201, "with its signal"
        same16  status, 1, "and is finished"
        bsr     rest
        out     click, 0x202
        after   11, "a click, level A"
        bsr     rest
        out     blow, 0x203
        moveq   #36,%d0
        os      F_Sleep
        bsr     state
        want    0, "SM_Stat while the fox blows"
        same32  stat, 0x00030008, "sector 3 of 8"
        after   75, "the end of it"
        bsr     rest

| Two rounds of the sectors 1 to 2, by the numbers of their sound groups.
        move.w  (blow,%a6),%d3
        moveq   #20,%d4
        moveq   #37,%d5
        moveq   #2,%d6
        change  2
        want    0, "SD_Loop"
        out     blow, 0x204
        after   32, "two times two sectors"
        bsr     rest

| One that is cut off by another one.
        out     hum, 0x205
        moveq   #5,%d0
        os      F_Sleep
        move.w  #0x206,(status + 2,%a6)
        lea     (status,%a6),%a0
        sound   1, click
        moveq   #0,%d7
        move.w  (count,%a6),%d7         | before that one is over too
        want    0, "a click in the middle of the humming"
        equal   %d7, 1, "ends that"
        bsr     rest

| Two in one: the fox on the left, the moon on the right, from their third sector on.
        moveq   #3,%d3
        move.w  #8 * 18,%d4
        moveq   #0,%d2
        sound   0
        move.w  %d0,(both,%a6)
        movea.l %a0,%a4
        want    0, "a map for both"
        move.w  (blow,%a6),%d3
        move.w  (hum,%a6),%d4
        move.w  (both,%a6),%d5
        moveq   #2,%d6
        change  0
        want    0, "SD_MMix"
        move.w  (blow,%a6),%d3
        bsr     address
        lea     (2 * 2304,%a0),%a0
        moveq   #0,%d3
        move.b  (4 + 1,%a0),%d3
        moveq   #0,%d4
        move.b  (4 + 2,%a4),%d4         | unit 1 has become 2, which is in the second pair of headers
        sub.l   %d3,%d4
        equal   %d4, 0, "a header"
        moveq   #0,%d3
        move.b  (16,%a0),%d3            | units 0 and 1
        lsr.w   #4,%d3
        moveq   #0,%d4
        move.b  (17,%a4),%d4            | units 2 and 3
        and.w   #15,%d4
        sub.l   %d3,%d4
        equal   %d4, 0, "a sample"
        out     both, 0x207
        after   37, "both"
        bsr     rest
        move.l  #0xff00ff00,%d3
        bsr     atten
        want    0, "the same with the sides swapped"
        out     both, 0x207
        bsr     wait
        bsr     rest
        move.l  #0x06ff14ff,%d3
        bsr     atten
        want    0, "6 decibels less on the left, 20 on the right"
        out     both, 0x207
        bsr     wait
        bsr     rest
        move.l  #0x00ff00ff,%d3
        bsr     atten
        move.w  (chime,%a6),%d3
        move.w  (hum,%a6),%d4
        move.w  (both,%a6),%d5
        moveq   #0,%d6
        change  0
        want    0x600, "but not of two levels"

| Over the sound of the disc, if it has any.
        open    song, 1
        bcs     1f
        move.w  %d0,(disc,%a6)
        lea     (pcb,%a6),%a0
        moveq   #26 / 2 - 1,%d0
3:      clr.w   (%a0)+
        dbra    %d0,3b
        move.l  #0x7fff,(pcb + 4,%a6)
        move.w  #1,(pcb + 10,%a6)
        move.w  #1,(pcb + 12,%a6)
        move.w  (disc,%a6),%d0
        moveq   #SS_Play,%d1
        lea     (pcb,%a6),%a0
        os      I_SetStt
        want    0, "music from the disc"
        move.l  #200,%d0
        os      F_Sleep
        out     chime, 0x208
        after   64, "a chime over it"
        move.l  #200,%d0
        os      F_Sleep
        move.w  (disc,%a6),%d0
        moveq   #SS_Abort,%d1
        os      I_SetStt

1:      sound   4, chime
        want    0, "SM_Close"
        lea     (status,%a6),%a0
        sound   1, chime
        want    0x604, "and it is gone"

        moveq   #0,%d1
        move.w  (failed,%a6),%d1
        bne     7f
        lea     (good,%pc),%a0
        moveq   #1,%d0
        moveq   #80,%d1
        os      I_WritLn
        moveq   #0,%d1
7:      os      F_Exit

| The volume, d3: decibels from left to left, left to right, right to right and right to left.
atten:  moveq   #0,%d2
        moveq   #SS_SC,%d1
        move.w  (ap,%a6),%d0
        os      I_SetStt
        rts

| Makes a map of level d3 with d4 sound groups, and reads file a0 into it. d0 is its number.
load:   movea.l %a0,%a4
        moveq   #0,%d2
        sound   0
        move.l  %a0,(where,%a6)
        move.w  %d0,-(%sp)
        movea.l %a4,%a0
        moveq   #1,%d0
        os      I_Open
        move.w  %d0,(path,%a6)
        movea.l (where,%a6),%a0
        move.l  #8 * 2304,%d1
        os      I_Read
        move.w  (path,%a6),%d0
        os      I_Close
        move.w  (%sp)+,%d0
        rts

| The address of the sound of map d3, in a0.
address: moveq  #0,%d2
        moveq   #SS_SM,%d1
        move.w  (ap,%a6),%d0
        os      I_GetStt
        movea.l (10,%a0),%a0
        rts

state:  moveq   #1,%d2                  | SM_Stat
        moveq   #SS_SM,%d1
        move.w  (ap,%a6),%d0
        lea     (stat,%a6),%a0
        os      I_GetStt
        rts

| The time in hundredths of a second, in d0.
clock:  moveq   #3,%d0
        os      F_Time
        and.l   #0xffff,%d3
        mulu    #100,%d0
        add.l   %d3,%d0
        rts

wait:   moveq   #0,%d0
        moveq   #1,%d1
        os      F_SigMask
        tst.w   (count,%a6)
        bne     1f
        moveq   #0,%d0
        os      F_Sleep
        bra     wait
1:      moveq   #0,%d0
        moveq   #0,%d1
        os      F_SigMask
        rts

| So that each of them can be told from the next.
rest:   moveq   #60,%d0
        os      F_Sleep
        rts

handler: addq.w #1,(count,%a6)
        move.w  %d1,(last,%a6)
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
device: .asciz  "/ap"
chimefile: .asciz "CHIME"
clickfile: .asciz "CLICK"
blowfile: .asciz "BLOW"
humfile: .asciz "HUM"
song:   .asciz  "SONG.RTF"
name:   .asciz  "maps"
        .balign 2
end:
