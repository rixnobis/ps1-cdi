| Processes that run at the same time: one that counts and never stops, one that waits for an event, one
| that sleeps until a signal, and one that reads the same file. Writes a line for each check and ends with
| the number of the ones that failed. tasks.py makes a disc with the file.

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
        .equ    count, failed + 8           | of the signals that came
        .equ    share, failed + 12
        .equ    child, failed + 20
        .equ    path, failed + 24
        .equ    buffer, failed + 64

| What they share, in a data module.
        .equ    s_count, 0
        .equ    s_main, 4
        .equ    s_sum, 8
        .equ    c_file, 131072

| Starts this program again. The parameter says as what.
        .macro  fork role, priority
        moveq   #0,%d0
        moveq   #0,%d1
        moveq   #1,%d2
        moveq   #3,%d3
        move.l  #\priority,%d4
        lea     (name,%pc),%a0
        lea     (\role,%pc),%a1
        os      0x03                    | F$Fork
        .endm

start:  tst.l   %d5
        beq     counter                 | only that one has no parameters
        cmp.b   #'e',(%a5)
        beq     waiter
        cmp.b   #'s',(%a5)
        beq     sleeper
        cmp.b   #'r',(%a5)
        beq     reader

        clr.w   (failed,%a6)
        clr.l   (count,%a6)
        lea     (signal,%pc),%a0
        os      0x09                    | F$Icpt
        os      0x04                    | F$Wait
        want    226, "F$Wait without a child"
        moveq   #64,%d0
        move.w  #0x8001,%d1
        move.w  #0x0333,%d2
        moveq   #0,%d3
        moveq   #0,%d4
        lea     (shared,%pc),%a0
        os      0x25                    | F$DatMod
        want    0, "F$DatMod"
        move.l  %a1,(share,%a6)
        movea.l %a1,%a4
        os      0x0c                    | F$ID
        move.w  %d0,(s_main + 2,%a4)
        moveq   #0,%d0
        moveq   #2,%d1
        moveq   #-1,%d2
        moveq   #1,%d3
        lea     (go,%pc),%a0
        os      0x53                    | F$Event, create
        want    0, "an event"
        move.l  %d0,(event,%a6)

| No parameters, with their address zero.
        moveq   #0,%d0
        moveq   #0,%d1
        moveq   #0,%d2
        moveq   #3,%d3
        moveq   #0,%d4
        lea     (name,%pc),%a0
        suba.l  %a1,%a1
        os      0x03
        want    0, "F$Fork without parameters"
        move.w  %d0,(child,%a6)
        moveq   #10,%d0
        os      0x0a                    | F$Sleep
        move.l  (s_count,%a4),%d0
        sne     %d1
        ext.w   %d1
        ext.l   %d1
        equal   %d1, -1, "it counts while this one sleeps"
        move.l  #20000000,%d1           | and in the middle of a loop without a call
1:      cmp.l   (s_count,%a4),%d0
        bne     2f
        subq.l  #1,%d1
        bne     1b
2:      tst.l   %d1
        sne     %d1
        ext.w   %d1
        ext.l   %d1
        equal   %d1, -1, "and while this one is in a loop"
        move.w  (child,%a6),%d0
        moveq   #1,%d1
        os      0x0d                    | F$SPrior
        want    0, "F$SPrior of the other one"
        os      0x0c
        move.w  #0xfffc,%d1
        os      0x0d
        want    0, "F$SPrior of this one"
        moveq   #2,%d0
        os      0x0a
        move.l  (s_count,%a4),%d0
        move.l  #300000,%d1
3:      subq.l  #1,%d1
        bne     3b
        sub.l   (s_count,%a4),%d0
        equal   %d0, 0, "a much higher priority keeps it for itself"
        os      0x0c
        move.w  #128,%d1
        os      0x0d
        move.w  (child,%a6),%d0
        moveq   #0,%d1
        os      0x08                    | F$Send, the end
        want    0, "F$Send of a zero"
        os      0x04
        want    0, "F$Wait"
        sub.w   (child,%a6),%d0
        ext.l   %d0
        equal   %d0, 0, "that one has ended"
        move.w  (child,%a6),%d0
        moveq   #1,%d1
        os      0x08
        want    224, "and gets no signals"

        fork    asE, 0
        want    0, "one that waits for an event"
        moveq   #2,%d0
        os      0x0a
        move.l  (event,%a6),%d0
        moveq   #8,%d1
        os      0x53                    | signal
        want    0, "the event"
        os      0x04
        equal   %d1, 42, "it has ended with 42"
        move.l  (event,%a6),%d0
        moveq   #6,%d1
        os      0x53
        equal   %d1, 0, "and taken the event back"

        fork    asS, 200
        move.w  %d0,(child,%a6)
        os      0x04
        ext.l   %d0
        equal   %d0, 0, "a signal ends F$Wait, with no child"
        move.l  (count,%a6),%d0
        equal   %d0, 1, "and has come once"
        move.w  (child,%a6),%d0
        move.w  #400,%d1
        os      0x08
        want    0, "a signal for the child"
        os      0x04
        equal   %d1, 7, "that ends with 7"

        lea     (file,%pc),%a0
        moveq   #1,%d0
        os      0x84                    | I$Open
        bcs     8f                      | there is no disc
        move.w  %d0,(path,%a6)
        fork    asR, 0
        want    0, "one that reads the same file"
        bsr     sum
        equal   %d7, 0x7fff8000, "the numbers in it"
        os      0x04
        equal   %d1, 0, "that one is done"
        move.l  (s_sum,%a4),%d0
        equal   %d0, 0x7fff8000, "and has read the same"

8:      moveq   #0,%d1
        move.w  (failed,%a6),%d1
        bne     9f
        lea     (good,%pc),%a0
        moveq   #1,%d0
        moveq   #80,%d1
        os      I_WritLn
        moveq   #0,%d1
9:      os      F_Exit

signal: addq.l  #1,(count,%a6)
        os      0x1e                    | F$RTE

| The address of the data module, in a4.
find:   moveq   #0,%d0
        lea     (shared,%pc),%a0
        os      0x00                    | F$Link
        movea.l %a1,%a4
        rts

counter: bsr    find
1:      addq.l  #1,(s_count,%a4)
        bra     1b

waiter: moveq   #0,%d1
        lea     (go,%pc),%a0
        os      0x53                    | link
        moveq   #4,%d1
        moveq   #1,%d2
        moveq   #1,%d3
        os      0x53                    | wait
        moveq   #42,%d1
        os      F_Exit

sleeper: bsr    find
        clr.l   (count,%a6)
        lea     (signal,%pc),%a0
        os      0x09
        move.w  (s_main + 2,%a4),%d0
        move.w  #300,%d1
        os      0x08
1:      moveq   #0,%d0
        os      0x0a
        tst.l   (count,%a6)
        beq     1b
        moveq   #7,%d1
        os      F_Exit

reader: bsr     find
        lea     (file,%pc),%a0
        moveq   #1,%d0
        os      0x84
        bcs     1f
        move.w  %d0,(path,%a6)
        bsr     sum
        move.l  %d7,(s_sum,%a4)
        moveq   #0,%d1
1:      os      F_Exit

| Adds the words of the file, in pieces of odd sizes.
sum:    moveq   #0,%d7
        move.l  #c_file,%d6
1:      move.l  #3010,%d1
        cmp.l   %d6,%d1
        bls     2f
        move.l  %d6,%d1
2:      move.w  (path,%a6),%d0
        lea     (buffer,%a6),%a0
        os      0x89                    | I$Read
        bcs     4f
        sub.l   %d1,%d6
        lsr.l   #1,%d1
3:      moveq   #0,%d0
        move.w  (%a0)+,%d0
        add.l   %d0,%d7
        subq.l  #1,%d1
        bne     3b
        tst.l   %d6
        bne     1b
4:      rts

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

ok:     .ascii  "ok  "
bad:    .ascii  "BAD "
good:   .ascii  "No check failed.\r"
asE:    .ascii  "e"
asS:    .ascii  "s"
asR:    .ascii  "r"
name:   .asciz  "tasks"
shared: .asciz  "tasks_share"
go:     .asciz  "tasks_go"
file:   .asciz  "/cd/NUMBERS.BIN"
        .balign 2
end:
