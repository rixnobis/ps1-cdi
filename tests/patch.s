| Checks that code which is replaced by other code is not run as it was before: a program puts routines into memory,
| calls them often enough to have them translated, and changes them, all of one or a bit in the middle, by itself, with
| system calls and in the field before. Writes a line for each check and ends with the number of the ones that failed.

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
        .long   start - module,0,4096,512,0,0

        .equ    failed, -0x8000
        .equ    path, failed + 4
        .equ    line, failed + 16
        .equ    code, failed + 256      | a routine of 200 times ADDQ.L #n,D0, and RTS
        .equ    other, failed + 1024    | the same, to be copied

start:  clr.w   (failed,%a6)

| All of it, by the program itself.
        moveq   #0,%d5                  | how many sums were wrong
        moveq   #40,%d4
1:      move.l  %d4,%d1
        and.l   #7,%d1
        addq.l  #1,%d1
        lea     (code,%a6),%a0
        bsr     write
        bsr     sums
        subq.l  #1,%d4
        bne     1b
        equal   %d5, 0, "written again and called at once"

| One instruction far behind the start of it.
        moveq   #0,%d5
        moveq   #40,%d4
        moveq   #1,%d1
        lea     (code,%a6),%a0
        bsr     write
        bsr     sums
2:      move.l  %d4,%d0
        and.w   #7,%d0
        ror.w   #7,%d0
        or.w    #0x5080,%d0             | ADDQ.L #n,D0, where 0 is 8
        move.w  (code + 300,%a6),%d2
        bsr     value
        sub.l   %d2,%d3
        move.w  %d0,(code + 300,%a6)
        move.w  %d0,%d2
        bsr     value
        add.l   %d2,%d3
        bsr     again
        subq.l  #1,%d4
        bne     2b
        equal   %d5, 0, "one instruction of it"

| By a system call.
        moveq   #0,%d5
        moveq   #40,%d4
3:      move.l  %d4,%d1
        and.l   #7,%d1
        addq.l  #1,%d1
        lea     (other,%a6),%a0
        bsr     write
        moveq   #0,%d0
        move.l  #402,%d1
        lea     (other,%a6),%a0
        lea     (code,%a6),%a1
        os      0x1b                    | F$CpyMem
        bsr     sums
        subq.l  #1,%d4
        bne     3b
        equal   %d5, 0, "copied by the system"

| Some fields before it is called.
        moveq   #0,%d5
        moveq   #20,%d4
4:      move.l  %d4,%d1
        and.l   #7,%d1
        addq.l  #1,%d1
        lea     (code,%a6),%a0
        bsr     write
        moveq   #5,%d0
        os      0x0a                    | F$Sleep
        bsr     sums
        moveq   #5,%d0
        os      0x0a
        subq.l  #1,%d4
        bne     4b
        equal   %d5, 0, "with some time in between"

| Out of a file.
        move.l  #402,%d2
        moveq   #0x23,%d0
        moveq   #3,%d1
        lea     (save,%pc),%a0
        os      0x83                    | I$Create
        want    0, "a file for it"
        move.w  %d0,(path,%a6)
        moveq   #0,%d5
        moveq   #20,%d4
5:      move.l  %d4,%d1
        and.l   #7,%d1
        addq.l  #1,%d1
        lea     (other,%a6),%a0
        bsr     write
        bsr     begin
        move.w  (path,%a6),%d0
        move.l  #402,%d1
        lea     (other,%a6),%a0
        os      0x8a                    | I$Write
        bsr     begin
        move.w  (path,%a6),%d0
        move.l  #402,%d1
        lea     (code,%a6),%a0
        os      0x89                    | I$Read
        bsr     sums
        subq.l  #1,%d4
        bne     5b
        equal   %d5, 0, "read from a file"

        move.w  (failed,%a6),%d1
        bne     9f
        lea     (good,%pc),%a0
        moveq   #1,%d0
        moveq   #80,%d1
        os      I_WritLn
        moveq   #0,%d1
9:      os      F_Exit

begin:  move.w  (path,%a6),%d0
        moveq   #0,%d1
        os      0x88                    | I$Seek
        rts

| The routine with ADDQ.L #d1,D0 at a0; what it adds is in d3 then.
write:  move.l  %d1,%d3
        mulu    #200,%d3
        and.w   #7,%d1
        ror.w   #7,%d1
        or.w    #0x5080,%d1
        move.w  #200 - 1,%d2
1:      move.w  %d1,(%a0)+
        dbra    %d2,1b
        move.w  #0x4e75,(%a0)
        rts

| What the ADDQ in d2 adds.
value:  lsr.w   #8,%d2
        lsr.w   #1,%d2
        and.l   #7,%d2
        bne     1f
        moveq   #8,%d2
1:      rts

| Calls it 1 to 12 times, and counts in d5 how often the sum was not d3.
sums:
again:  move.l  %d4,%d6
        divu    #12,%d6
        swap    %d6
1:      moveq   #0,%d0
        jsr     (code,%a6)
        cmp.l   %d3,%d0
        beq     2f
        addq.l  #1,%d5
2:      dbra    %d6,1b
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
save:   .asciz  "/nvr/code"
name:   .asciz  "patch"
        .balign 2
end:
