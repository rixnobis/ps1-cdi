| Checks trap handlers: a module that a program links to one of its TRAP instructions with F$TLink. With
| HANDLER this is that module, otherwise the program; the Makefile puts both in one file. Writes a line for each
| check and ends with the number of the ones that failed.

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

        .macro  tcall trap, function
        trap    #\trap
        .word   \function
        .endm

        .text
        .ifdef  HANDLER

module: .word   0x4afc,1
        .long   0,0,name - module
        .word   0x0555,0x0b01,0x8001,1
        .space  0x16
        .word   0
        .long   entry - module,0,64,0,data - module,pointers - module,first - module,0

| Its data, from a6.
        .equ    count, -0x8000          | calls so far
        .equ    text, count + 8         | a pointer into this module
        .equ    here, count + 12        | and one into the data
        .equ    value, count + 16

| Called once. The stack: a6 of the program, a long zero, where to go on.
first:  move.l  (4,%sp),%d7
        move.l  #100,(count,%a6)
        movea.l (%sp),%a6
        addq.l  #8,%sp
        rts

| For each call. The stack: a6 of the program, the function, the vector, where to go on.
entry:  addq.l  #1,(count,%a6)
        cmp.w   #1,(4,%sp)
        beq     1f
        cmp.w   #2,(4,%sp)
        beq     2f
        cmp.w   #3,(4,%sp)
        beq     3f
| 0: the count, the vector, and what is in the data
        move.l  (count,%a6),%d0
        moveq   #0,%d1
        move.w  (6,%sp),%d1
        movea.l (text,%a6),%a0
        move.l  (%a0),%d2
        movea.l (here,%a6),%a0
        move.l  (%a0),%d3
        move.l  (120,%a6,%d4.l),%d5
        bra     9f
| 1: an error
1:      movem.l (%sp),%a6
        addq.l  #8,%sp
        move.w  #0x1234,%d1
        ori     #1,%ccr
        rts
| 2: a system call from in here
2:      lea     (hello,%pc),%a0
        moveq   #1,%d0
        moveq   #80,%d1
        os      I_WritLn
        bra     9f
| 3: stores in the extra memory
3:      move.l  %d0,(-0x8000 + 64 + 1000,%a6)
        move.l  (-0x8000 + 64 + 1000,%a6),%d6
9:      movem.l (%sp),%a6
        addq.l  #8,%sp
        cmp.w   %d0,%d0                 | no carry
        rts

        .balign 4
word:   .long   0x600df00d
data:   .long   8,12
        .long   word - module,16,0xcafe0001
pointers: .word 0,1,8,0,0               | text
        .word   0,1,12,0,0              | here
hello:  .ascii  "    (written by the handler)\r"
name:   .asciz  "handler"

        .else

module: .word   0x4afc,1
        .long   0,0,name - module
        .word   0x0555,0x0101,0x8001,1
        .space  0x16
        .word   0
        .long   start - module,default - module,1024,512,0,0

        .equ    failed, -0x8000
        .equ    late, failed + 4        | how often a trap had no handler
        .equ    line, failed + 16

start:  cmp.b   #'c',(%a5)
        beq     child
        clr.w   (failed,%a6)
        clr.l   (late,%a6)
        bsr     largest
        move.l  %d0,-(%sp)

        movea.l %a6,%a4
        moveq   #5,%d0
        move.l  #2000,%d1
        lea     (handler,%pc),%a0
        moveq   #-1,%d7
        os      0x21                    | F$TLink
        want    0, "linked"
        equal   %d7, 0, "its first routine ran, with a zero on the stack"
        lea     (behind,%pc),%a1
        suba.l  %a0,%a1
        equal   %a1, 1, "a0 is at the zero that ends the name"
        equal   "(0x12,%a2)", 0x0b018001, "a2 is the module"
        suba.l  %a4,%a6
        move.l  %a6,%d0
        movea.l %a4,%a6
        equal   %d0, 0, "a6 is the program's"

        moveq   #0,%d4
        moveq   #77,%d7
        movea.l %sp,%a3
        tcall   5, 0
        want    0, "function 0"
        equal   %d0, 101, "it keeps its data between calls"
        equal   %d1, 37, "the vector"
        equal   %d2, 0x600df00d, "a pointer into the handler"
        equal   %d3, 0xcafe0001, "a pointer into its data"
        equal   %d7, 77, "d7 as before"
        suba.l  %a4,%a6
        move.l  %a6,%d0
        movea.l %a4,%a6
        equal   %d0, 0, "a6 too"
        suba.l  %sp,%a3
        equal   %a3, 0, "and the stack"
        tcall   5, 1
        want    0x1234, "an error of the handler's"
        tcall   5, 2
        want    0, "a system call in the handler"
        move.l  #0x11223344,%d0
        tcall   5, 3
        equal   %d6, 0x11223344, "the extra memory"

        moveq   #5,%d0
        moveq   #0,%d1
        lea     (handler,%pc),%a0
        os      0x21
        want    227, "a second handler for the same trap"
        moveq   #0,%d0
        lea     (handler,%pc),%a0
        os      0x21
        want    227, "trap 0 can't be had"
        moveq   #16,%d0
        lea     (handler,%pc),%a0
        os      0x21
        want    227, "and there are only 15"
        moveq   #7,%d0
        moveq   #0,%d1
        lea     (nobody,%pc),%a0
        os      0x21
        bcs     1f
        moveq   #0,%d1
        bra     2f
1:      moveq   #1,%d1
2:      move.l  %d1,%d0
        equal   %d0, 1, "a handler that doesn't exist"
        moveq   #15,%d0
        moveq   #0,%d1
        lea     (math,%pc),%a0
        os      0x21
        want    0, "the math module of the player"

        moveq   #5,%d0
        suba.l  %a0,%a0
        os      0x21
        want    0, "unlinked"
        equal   "(late,%a6)", 0, "nothing was called without a handler"
        moveq   #0,%d4
        tcall   5, 0
        want    0, "linked again when it is called"
        equal   %d0, 101, "with new data"
        equal   "(late,%a6)", 1, "by the program's routine for that"
        tcall   5, 0
        equal   %d0, 102, "the next call goes there at once"
        equal   "(late,%a6)", 1, "without that routine"
        moveq   #5,%d0
        lea     (nothing,%pc),%a0
        os      0x21
        want    0, "unlinked by an empty name"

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
        equal   %d1, 101, "has handlers of its own"
        bsr     largest
        sub.l   (%sp)+,%d0
        equal   %d0, 0, "all memory is back"

        move.w  (failed,%a6),%d1
        bne     9f
        lea     (good,%pc),%a0
        moveq   #1,%d0
        moveq   #80,%d1
        os      I_WritLn
        moveq   #0,%d1
9:      os      F_Exit

child:  moveq   #0,%d4
        tcall   5, 0
        move.l  %d0,%d1
        os      F_Exit

| The stack: a6, the function, the vector, where to go on. As the manual does it: link the handler, and call it again.
default: addq.l #8,%sp
        addq.l  #1,(late,%a6)
        movem.l %d0-%d1/%a0-%a2,-(%sp)
        moveq   #5,%d0
        moveq   #0,%d1
        lea     (handler,%pc),%a0
        os      0x21
        bcs     9b
        movem.l (%sp)+,%d0-%d1/%a0-%a2
        subq.l  #4,(%sp)
        rts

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
letter: .ascii  "c\r"
handler: .asciz "handler"
behind:
nobody: .asciz  "nobody"
math:   .asciz  "math"
nothing: .byte  0
name:   .asciz  "traps"
        .endif
        .balign 2
end:
