| Loads a file with two modules, a program and one with data only, and finds both by their names. Then
| reads through a null pointer, which a player lets happen. family.py puts it on its disc: PAIR is
| this program, TWO are white.mod and pairdata.mod, and SAME and NEW have the name of the latter.

        .macro  os call
        trap    #0
        .word   \call
        bcs     failed
        .endm

        .text
module: .word   0x4afc,1
        .long   0,0,name - module
        .word   0x0555,0x0101,0x8001,1
        .space  0x16
        .word   0
        .long   start - module,0,64,256,0,0

start:  moveq   #1,%d0                  | read
        lea     (file,%pc),%a0
        os      0x01                    | F$Load
        cmpa.l  #0,%a2
        beq     failed
        movea.l %a2,%a3
        moveq   #0,%d0
        lea     (data,%pc),%a0
        os      0x00                    | F$Link
        move.w  %d0,%d4                 | its type
        cmp.w   #0x0400,%d4
        bne     failed
        cmp.l   #0x12345678,(%a1)       | where its data starts
        bne     failed
        cmpa.l  %a3,%a2                 | behind the first one
        bls     failed
        os      0x02                    | F$UnLink
        moveq   #1,%d0
        lea     (same,%pc),%a0
        os      0x01                    | one of the same name and revision
        cmp.l   #0x12345678,(%a1)       | changes nothing
        bne     failed
        moveq   #1,%d0
        lea     (new,%pc),%a0
        os      0x01                    | one with a higher revision
        cmp.l   #0x22222222,(%a1)
        bne     failed
        moveq   #0,%d0
        lea     (data,%pc),%a0
        os      0x00                    | is there from now on
        cmp.l   #0x22222222,(%a1)
        bne     failed
        suba.l  %a0,%a0
        tst.l   (0x1f4,%a0)
        bne     failed
        moveq   #0,%d1
        lea     (good,%pc),%a0
        bra     1f
failed: moveq   #1,%d1
        lea     (bad,%pc),%a0
1:      move.l  %d1,%d5
        moveq   #1,%d0
        moveq   #80,%d1
        trap    #0
        .word   0x8c                    | I$WritLn
        move.l  %d5,%d1
        trap    #0
        .word   0x06                    | F$Exit
good:   .ascii  "No check failed.\r"
bad:    .ascii  "BAD a file with two modules\r"
file:   .asciz  "TWO"
same:   .asciz  "SAME"
new:    .asciz  "NEW"
data:   .asciz  "Pair_Data"
name:   .asciz  "pair"
