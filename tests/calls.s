| Checks the kernel's smaller calls: dates, names, bit maps, checksums, data modules, memory, events
| and alarms, a process that unlinks its own module, and the rows of line control tables. Writes a line for each check and ends with
| the number of the ones that failed.

        .equ    I_WritLn, 0x8c
        .equ    F_Exit, 0x06

        .macro  os call
        trap    #0
        .word   \call
        .endm

| After a call: the error, or zero, has to be this. Prints the line.
        .macro  want error, text
        movem.l %d1/%d2/%a1,-(%sp)
        bcs     9001f
        moveq   #0,%d1
9001:   lea     (9002f,%pc),%a1
        move.l  #\error,%d2
        bsr     result
        bra     9003f
9002:   .ascii  "\text\r"
        .balign 2
9003:   movem.l (%sp)+,%d1/%d2/%a1
        .endm
| The same for a register that has to be equal to a number.
        .macro  equal register, value, text
        movem.l %d1/%d2/%a1,-(%sp)
        move.l  \register,%d1
        move.l  #\value,%d2
        lea     (9002f,%pc),%a1
        bsr     result
        bra     9003f
9002:   .ascii  "\text\r"
        .balign 2
9003:   movem.l (%sp)+,%d1/%d2/%a1
        .endm

        .text
module: .word   0x4afc,1
        .long   0,0,name - module
        .word   0x0555,0x0101,0x8001,1
        .space  0x16
        .word   0
        .long   start - module,0,8192,512,0,0

| The program's data, from a6.
        .equ    failed, -0x8000
        .equ    event, failed + 4
        .equ    count, failed + 8
        .equ    where, failed + 12
        .equ    buffer, failed + 16

start:  cmp.b   #'c',(%a5)              | a child of this one
        beq     child
        clr.w   (failed,%a6)

        moveq   #1,%d0
        os      0x15                    | F$Time, seconds and a Julian day
        equal   %d1, 2450000, "the first day"
        equal   %d2, 2, "is a Tuesday"
        move.l  #0x00040506,%d0
        move.l  #0x07d10203,%d1
        os      0x16                    | F$STime
        moveq   #1,%d0
        os      0x15
        equal   %d1, 2451943, "another date"
        lsr.l   #3,%d0
        equal   %d0, 1838, "and time"
        move.l  #0x00173b3b,%d0
        move.l  #0x07d0021d,%d1
        os      0x20                    | F$Julian
        want    0, "February 29th, 2000"
        move.l  #0x00173b3b,%d0
        move.l  #0x07d0021d,%d1
        os      0x20
        equal   %d0, 86399, "its last second"
        equal   %d1, 2451603, "its day"
        os      0x54                    | F$Gregor
        equal   %d0, 0x00173b3b, "and back, the time"
        equal   %d1, 0x07d0021d, "the date"

        lea     (path,%pc),%a0
        os      0x10                    | F$PrsNam
        equal   %d1, 2, "the first name of a path"
        and.l   #255,%d0
        equal   %d0, '/', "what ends it"
        suba.l  %a0,%a1
        equal   %a1, 2, "and where"
        lea     (path + 8,%pc),%a0
        os      0x10
        want    235, "no name"

        moveq   #5,%d1
        lea     (pattern,%pc),%a0
        lea     (target,%pc),%a1
        os      0x11                    | F$CmpNam
        want    0, "a*c?E is like ABCcde"
        moveq   #4,%d1
        os      0x11
        want    165, "a*c? is not"

        lea     (buffer,%a6),%a0
        clr.l   (%a0)
        clr.l   (4,%a0)
        moveq   #5,%d0
        moveq   #9,%d1
        os      0x13                    | F$AllBit
        move.l  (buffer,%a6),%d2
        equal   %d2, 0x07fc0000, "set 9 bits"
        moveq   #7,%d0
        moveq   #2,%d1
        os      0x14                    | F$DelBit
        move.l  (buffer,%a6),%d2
        equal   %d2, 0x067c0000, "clear 2 of them"
        lea     (buffer + 4,%a6),%a1
        moveq   #0,%d0
        moveq   #6,%d1
        os      0x12                    | F$SchBit
        equal   %d0, 14, "find 6"
        moveq   #0,%d0
        moveq   #40,%d1
        os      0x12
        bcs     1f
        moveq   #0,%d1
1:      equal   %d1, 18, "no 40, but 18"

        lea     (module,%pc),%a0
        move.l  (4,%a0),%d0
        moveq   #-1,%d1
        os      0x17                    | F$CRC
        equal   %d1, 0xff800fe3, "this module's checksum"

        move.l  #100,%d0
        move.w  #0x8001,%d1
        move.w  #0x0333,%d2
        moveq   #0,%d3
        lea     (shared,%pc),%a0
        os      0x25                    | F$DatMod
        want    0, "a data module"
        move.l  #0x12345678,(%a1)
        movea.l %a2,%a3
        movea.l %a2,%a0
        os      0x26                    | F$SetCRC
        moveq   #-1,%d1
        move.l  (4,%a3),%d0
        os      0x17
        equal   %d1, 0xff800fe3, "sealed again"
        moveq   #0,%d0
        lea     (shared,%pc),%a0
        os      0x00                    | F$Link
        equal   (%a1), 0x12345678, "linked, with its data"
        moveq   #0,%d0
        lea     (shared,%pc),%a0
        os      0x1d                    | F$UnLoad
        want    0, "unlinked by its name"
        moveq   #0,%d0
        lea     (shared,%pc),%a0
        os      0x1d
        want    0, "again"
        moveq   #0,%d0
        lea     (shared,%pc),%a0
        os      0x1d
        want    221, "it is gone"

        moveq   #0,%d0
        os      0x07                    | F$Mem
        move.l  %d0,%d4
        move.l  %a1,%d5
        add.l   #4096,%d0
        os      0x07
        want    0, "more memory"
        suba.l  %d5,%a1
        equal   %a1, 4096, "4096 bytes of it"
        moveq   #0,%d0
        moveq   #20,%d1
        lea     (buffer,%a6),%a0
        os      0x19                    | F$GBlkMp
        want    0, "a map of free memory"
        move.l  (buffer + 4,%a6),%d6
        bsr     largest
        cmp.l   %d6,%d0
        bcc     1f
        move.l  %d6,%d0
1:      sub.l   %d6,%d0
        equal   %d0, 0, "no piece is larger than the largest"

        moveq   #3,%d0
        moveq   #2,%d1
        moveq   #-1,%d2
        moveq   #2,%d3
        lea     (bell,%pc),%a0
        os      0x53                    | F$Event, create
        move.l  %d0,(event,%a6)
        want    0, "an event"
        moveq   #2,%d1
        lea     (bell,%pc),%a0
        os      0x53
        want    169, "not a second one of that name"
        move.l  (event,%a6),%d0
        moveq   #4,%d1
        moveq   #1,%d2
        moveq   #9,%d3
        os      0x53                    | wait
        equal   %d1, 3, "wait for 1 to 9, there is a 3"
        move.l  (event,%a6),%d0
        moveq   #8,%d1
        os      0x53                    | signal
        move.l  (event,%a6),%d0
        moveq   #6,%d1
        os      0x53                    | read
        equal   %d1, 4, "one less and two more"
        move.l  (event,%a6),%d0
        moveq   #11,%d1
        moveq   #-4,%d2
        os      0x53                    | set it 4 lower
        move.l  (event,%a6),%d0
        moveq   #6,%d1
        os      0x53
        equal   %d1, 0, "set to nothing"

| An alarm whose routine signals the event that the program waits for.
        clr.l   (count,%a6)
        lea     (routine,%pc),%a0
        os      0x09                    | F$Icpt
        moveq   #0,%d0
        moveq   #2,%d1
        move.l  #300,%d2
        moveq   #5,%d3
        os      0x56                    | F$Alarm, again and again
        move.l  %d0,(where,%a6)
        want    0, "an alarm"
1:      move.l  (event,%a6),%d0
        moveq   #4,%d1
        moveq   #6,%d2
        moveq   #100,%d3
        os      0x53
        cmp.l   #6,%d1
        blt     1b
        move.l  (count,%a6),%d4
        equal   %d4, 3, "it rang three times"
        move.l  (where,%a6),%d0
        moveq   #0,%d1
        os      0x56
        want    0, "and is taken back"
        move.l  (where,%a6),%d0
        moveq   #0,%d1
        os      0x56
        want    225, "only once"
        moveq   #12,%d0
        os      0x0a                    | F$Sleep
        move.l  (count,%a6),%d4
        equal   %d4, 3, "it is quiet now"
        moveq   #3,%d1
        lea     (bell,%pc),%a0
        os      0x53                    | delete
        want    169, "an event in use stays"
        move.l  (event,%a6),%d0
        moveq   #1,%d1
        os      0x53
        moveq   #3,%d1
        lea     (bell,%pc),%a0
        os      0x53
        want    0, "a free one goes"

| The rows of a line control table, one with the odd lines behind the even ones and one without.
        lea     (video,%pc),%a0
        moveq   #3,%d0
        os      0x84                    | I$Open
        move.w  %d0,(where + 2,%a6)
        want    0, "open /vid"
        moveq   #1,%d7                  | columns, or the resolution
2:      move.w  (where + 2,%a6),%d0
        moveq   #0x56,%d1               | SS_DC
        moveq   #6,%d2                  | an LCT
        moveq   #0,%d3
        moveq   #20,%d4
        moveq   #0,%d5
        move.b  %d7,%d5
        os      0x8e
        move.w  %d0,(where,%a6)
        move.l  #0x11111111,(buffer,%a6)
        move.l  #0x12222222,(buffer + 4,%a6)
        move.w  (where + 2,%a6),%d0
        move.w  (where,%a6),%d3
        moveq   #0x56,%d1
        moveq   #28,%d2                 | write
        moveq   #2,%d4
        moveq   #3,%d5
        moveq   #2,%d6
        move.l  %d7,-(%sp)
        moveq   #1,%d7
        lea     (buffer,%a6),%a0
        os      0x8e
        want    0, "write two rows as they are"
        clr.l   (buffer,%a6)
        move.w  (where + 2,%a6),%d0
        moveq   #0x56,%d1
        moveq   #27,%d2                 | read
        os      0x8e
        want    0, "and read them"
        equal   %d0, 2, "that is two"
        move.l  (buffer,%a6),%d6
        equal   %d6, 0x11111111, "the first one"
        move.l  (%sp)+,%d7
        move.w  (where + 2,%a6),%d0
        moveq   #0x56,%d1
        moveq   #9,%d2                  | one instruction
        moveq   #4,%d4                  | rows 2 and 3 are lines 4 and 6 in both
        os      0x8e
        equal   %d0, 0x11111111, "row 2 is line 4"
        move.w  (where + 2,%a6),%d0
        moveq   #0x56,%d1
        moveq   #6,%d4
        os      0x8e
        equal   %d0, 0x12222222, "row 3 is line 6"
        subq.l  #1,%d7
        bcc     2b
        move.w  (where + 2,%a6),%d0
        move.w  (where,%a6),%d3
        moveq   #0x56,%d1
        moveq   #28,%d2
        moveq   #9,%d4
        moveq   #2,%d6
        moveq   #1,%d7
        os      0x8e
        want    225, "there is no row 10"

| MOVE from CCR, which programs have to take instead of the one from SR. The assembler doesn't know it for this CPU.
        moveq   #-1,%d3
        move.w  #0x1b,%ccr
        .word   0x42c3                  | MOVE.W CCR,D3
        equal   %d3, 0xffff001b, "MOVE from CCR"
        moveq   #0,%d3
        moveq   #1,%d4
        sub.l   %d4,%d3                 | borrows: X, N and C
        .word   0x42c4                  | MOVE.W CCR,D4
        equal   %d4, 0x19, "after a subtraction"
        clr.l   (buffer,%a6)
        moveq   #0,%d4
        .word   0x42ee, buffer          | MOVE.W CCR,(buffer,A6)
        move.l  (buffer,%a6),%d3
        equal   %d3, 0x00140000, "to memory"

| The system globals, by F$SetSys and by the pointer at the start of memory.
        moveq   #0x3c,%d0               | D_ModDir
        move.l  #0x80000004,%d1
        os      0x27                    | F$SetSys
        want    0, "where the module directory is"
        movea.w #0,%a0
        movea.l (%a0),%a0
        move.l  %d2,%d3
        sub.l   (0x3c,%a0),%d3
        equal   %d3, 0, "the same by the pointer at 0"
        move.w  0,%d3
        swap    %d3
        move.w  2,%d3
        cmp.l   %a0,%d3
        sne     %d3
        and.l   #1,%d3
        equal   %d3, 0, "read by halves"
        movea.w #0,%a0
        movea.l (%a0),%a0
        movea.l (0x40,%a0),%a1
        movea.l %d2,%a0
        lea     (module,%pc),%a2
        moveq   #0,%d4                  | modules that are there, and this one
        moveq   #0,%d5
1:      cmpa.l  %a1,%a0
        bcc     3f
        tst.l   (%a0)
        beq     2f
        addq.l  #1,%d4
        cmpa.l  (%a0),%a2
        bne     2f
        move.w  (12,%a0),%d5
2:      lea     (16,%a0),%a0
        bra     1b
3:      equal   %d4, 12, "modules in it"
        equal   %d5, 1, "this one, with a link"
        movea.w #0,%a0
        movea.l (%a0),%a0
        movea.l (0x4c,%a0),%a1          | D_Proc
        move.l  (0x38,%a1),%d3
        lea     (module,%pc),%a2
        sub.l   %a2,%d3
        equal   %d3, 0, "this one runs, by the descriptor of the process"
        move.l  #70000,%d4
        move.l  (0x54,%a0),%d3          | D_Ticks
4:      moveq   #1,%d0
        os      0x0a                    | F$Sleep
        subq.l  #1,%d4
        cmp.l   (0x54,%a0),%d3
        bne     5f
        tst.l   %d4
        bne     4b
5:      tst.l   %d4
        sne     %d4
        and.l   #1,%d4
        equal   %d4, 1, "ticks that move"
        move.w  #0x3c8,%d0
        move.l  #0x80000004,%d1
        os      0x27
        equal   %d2, 68070, "the processor"
        move.w  #0x3c8,%d0
        moveq   #4,%d1
        os      0x27
        want    164, "nobody can change that"
        lea     (buffer,%a6),%a0
        moveq   #16,%d1
        os      0x1a                    | F$GModDr
        want    0, "a copy of the directory"
        movea.l (buffer,%a6),%a0
        move.l  (0x30,%a0),%d3
        equal   %d3, 0x6b65726e, "the kernel is the first in it"

| Files in /nvr.
        moveq   #1,%d0
        lea     (nvr,%pc),%a0
        os      0x84
        move.w  %d0,(where,%a6)
        want    0, "open /nvr"
        moveq   #0x43,%d1               | SS_Free
        os      0x8d
        want    0, "how much is free"
        move.l  %d0,%d7
        moveq   #3,%d0
        moveq   #3,%d1
        move.l  #1000,%d2
        lea     (save,%pc),%a0
        os      0x83                    | I$Create
        move.w  %d0,(where + 2,%a6)
        want    0, "a file of 1000 bytes"
        move.w  (where,%a6),%d0
        moveq   #0x43,%d1
        os      0x8d
        sub.l   %d0,%d7
        equal   %d7, 1062, "that much less"
        move.l  #0x41424344,(buffer,%a6)
        move.w  (where + 2,%a6),%d0
        moveq   #4,%d1
        lea     (buffer,%a6),%a0
        os      0x8a                    | I$Write
        want    0, "write"
        move.w  (where + 2,%a6),%d0
        move.l  #996,%d1
        os      0x88                    | I$Seek
        moveq   #3,%d0
        moveq   #3,%d1
        moveq   #0,%d2
        lea     (other,%pc),%a0
        os      0x83
        move.w  %d0,%d7
        want    0, "another one behind it"
        moveq   #4,%d1
        lea     (buffer,%a6),%a0
        os      0x8a
        move.w  (where + 2,%a6),%d0
        moveq   #8,%d1
        lea     (buffer,%a6),%a0
        os      0x8a
        want    0, "write over the end"
        move.w  %d7,%d0
        moveq   #0,%d1
        os      0x88
        move.w  %d7,%d0
        moveq   #8,%d1
        lea     (buffer + 16,%a6),%a0
        os      0x89                    | I$Read
        equal   %d1, 4, "the other one has 4 bytes"
        move.l  (buffer + 16,%a6),%d0
        equal   %d0, 0x41424344, "the same as before"
        moveq   #3,%d0
        lea     (save,%pc),%a0
        os      0x87                    | I$Delete
        want    250, "an open file stays"
        move.w  (where + 2,%a6),%d0
        os      0x8f
        moveq   #3,%d0
        lea     (save,%pc),%a0
        os      0x87
        want    0, "a closed one goes"
        move.w  %d7,%d0
        moveq   #0,%d1
        os      0x88
        move.w  %d7,%d0
        moveq   #4,%d1
        lea     (buffer + 20,%a6),%a0
        os      0x89
        move.l  (buffer + 20,%a6),%d0
        equal   %d0, 0x41424344, "and leaves the other one alone"
        move.w  (where,%a6),%d0
        moveq   #96,%d1
        lea     (buffer,%a6),%a0
        os      0x89
        equal   %d1, 64, "two in the directory"
        move.l  (buffer + 32,%a6),%d0
        equal   %d0, 0x6f746865, "the second by its name"
        moveq   #3,%d0
        moveq   #3,%d1
        lea     (save,%pc),%a0
        move.l  #9000,%d2
        moveq   #0x23,%d0
        os      0x83
        want    207, "no room for 9000"

| A process of this module that unlinks it more often than it was linked.
        bsr     largest
        move.l  %d0,%d6
        moveq   #0,%d0
        moveq   #0,%d1
        moveq   #2,%d2
        moveq   #3,%d3
        moveq   #0,%d4
        lea     (name,%pc),%a0
        lea     (letter,%pc),%a1
        os      0x03                    | F$Fork
        want    0, "a second process"
        os      0x04                    | F$Wait
        equal   %d1, 7, "it unlinked itself and went on"
        bsr     largest
        sub.l   %d6,%d0
        equal   %d0, 0, "all memory is back"

        move.w  (failed,%a6),%d1
        bne     9f
        lea     (good,%pc),%a0
        moveq   #1,%d0
        moveq   #80,%d1
        os      I_WritLn
        moveq   #0,%d1
9:      os      F_Exit

child:  moveq   #5,%d7
1:      moveq   #0,%d0
        lea     (name,%pc),%a0
        os      0x1d
        subq.l  #1,%d7
        bne     1b
        moveq   #7,%d1
        os      F_Exit

routine: addq.l #1,(count,%a6)
        move.l  (event,%a6),%d0
        moveq   #8,%d1
        os      0x53
        os      0x1e                    | F$RTE

| The largest free piece of memory, in d0.
largest: movem.l %d1/%a2,-(%sp)
        moveq   #-1,%d0
        os      0x28                    | F$SRqMem
        move.l  %d0,-(%sp)
        os      0x29                    | F$SRtMem
        move.l  (%sp)+,%d0
        movem.l (%sp)+,%d1/%a2
        rts

result: movem.l %d0-%d7/%a0-%a3,-(%sp)
        lea     (ok,%pc),%a0
        cmp.l   #0x10000,%d2
        bcc     1f
        and.l   #0xffff,%d1             | only the low word of an error counts
1:      cmp.l   %d1,%d2
        beq     2f
        addq.w  #1,(failed,%a6)
        lea     (bad,%pc),%a0
2:      lea     (buffer + 6000,%a6),%a2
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
letter: .ascii  "c\r"
path:   .asciz  "/nv/a.b/!"
pattern: .ascii "a*c?E"
target: .asciz  "ABCcde"
shared: .asciz  "Shared_Data"
bell:   .asciz  "bell"
video:  .asciz  "/vid"
nvr:    .asciz  "/nvr"
save:   .asciz  "/nvr/save"
other:  .asciz  "/nvr/other"
name:   .asciz  "calls"
        .balign 2
end:
