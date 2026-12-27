| Checks the math module of the player, TRAP #15. The numbers of its functions are in the order of the manual's tables
| here, not the true ones, so this needs a loader that is made with EXTRA=-DMATH_BY_ORDER. Writes a line for each check and
| ends with the number of the ones that failed.

        .equ    I_WritLn, 0x8c
        .equ    F_Exit, 0x06

        .macro  os call
        trap    #0
        .word   \call
        .endm

| What goes into d0 to d3, what comes out in d0 and d1, and the flags N, Z, V and C.
        .macro  check function, a, b, c, d, high, low, flags, text
        move.l  #\a,%d0
        move.l  #\b,%d1
        move.l  #\c,%d2
        move.l  #\d,%d3
        lea     (number,%a6),%a0
        trap    #15
        .word   \function
        bsr     keep
        .word   \flags
        .long   \high,\low
        .ascii  "\text\r"
        .balign 2
        .endm
| The same with a text to read, and how much of it is left.
        .macro  read function, from, left, high, low, flags, text
        moveq   #0,%d1
        lea     (9001f,%pc),%a0
        trap    #15
        .word   \function
        bra     9002f
9001:   .asciz  "\from"
        .balign 2
9002:   bsr     keep
        .word   \flags
        .long   \high,\low
        .ascii  "\text\r"
        .balign 2
        lea     (9001b,%pc),%a1
        bsr     behind
        .word   \left
        .endm
| What a function has written.
        .macro  wrote what
        bsr     compare
        .asciz  "\what"
        .balign 2
        .endm

        .equ    LMul, 1
        .equ    UMul, 2
        .equ    LDiv, 3
        .equ    LMod, 4
        .equ    UDiv, 5
        .equ    UMod, 6
        .equ    FAdd, 7
        .equ    FInc, 8
        .equ    FSub, 9
        .equ    FDec, 10
        .equ    FMul, 11
        .equ    FDiv, 12
        .equ    FCmp, 13
        .equ    FNeg, 14
        .equ    DAdd, 15
        .equ    DInc, 16
        .equ    DSub, 17
        .equ    DDec, 18
        .equ    DMul, 19
        .equ    DDiv, 20
        .equ    DCmp, 21
        .equ    DNeg, 22
        .equ    AtoN, 23
        .equ    AtoL, 24
        .equ    AtoU, 25
        .equ    AtoF, 26
        .equ    AtoD, 27
        .equ    LtoA, 28
        .equ    UtoA, 29
        .equ    FtoA, 30
        .equ    DtoA, 31
        .equ    LtoF, 32
        .equ    LtoD, 33
        .equ    UtoF, 34
        .equ    UtoD, 35
        .equ    FtoL, 36
        .equ    DtoL, 37
        .equ    FtoU, 38
        .equ    DtoU, 39
        .equ    FtoD, 40
        .equ    DtoF, 41
        .equ    FTrn, 42
        .equ    DTrn, 43
        .equ    FInt, 44
        .equ    DInt, 45
        .equ    DNrm, 46
        .equ    Sin, 47
        .equ    Cos, 48
        .equ    Tan, 49
        .equ    Asn, 50
        .equ    Acs, 51
        .equ    Atn, 52
        .equ    Log, 53
        .equ    Log10, 54
        .equ    Sqrt, 55
        .equ    Exp, 56
        .equ    Power, 57

        .equ    N, 8
        .equ    Z, 4
        .equ    V, 2
        .equ    C, 1

        .text
module: .word   0x4afc,1
        .long   0,0,name - module
        .word   0x0555,0x0101,0x8001,1
        .space  0x16
        .word   0
        .long   start - module,0,1024,512,0,0

        .equ    failed, -0x8000
        .equ    number, failed + 4
        .equ    line, failed + 40

start:  moveq   #15,%d0
        moveq   #0,%d1
        lea     (math,%pc),%a0
        os      0x21                    | F$TLink
        bcs     9f

        check   LMul, 0xfffffffd,0x00000007,0,0, 0xffffffeb,0x00000007, N, "LMul"
        check   LMul, 0x00010000,0x00010000,0,0, 0x00000000,0x00010000, Z+V, "LMul, too large"
        check   UMul, 0x0000ea60,0x0000ea60,0,0, 0xd693a400,0x0000ea60, N, "UMul"
        check   UMul, 0x00010000,0x00010001,0,0, 0x00010000,0x00010001, V, "UMul, too large"
        check   LDiv, 0xffffffea,0x00000007,0,0, 0xfffffffd,0x00000007, N, "LDiv"
        check   LDiv, 0xffffffea,0x00000000,0,0, 0x80000000,0x00000000, N+V, "LDiv by zero"
        check   LMod, 0xffffffea,0x00000007,0,0, 0xffffffff,0x00000007, N, "LMod"
        check   LMod, 0x00000016,0x00000000,0,0, 0x00000000,0x00000000, Z+V, "LMod by zero"
        check   UDiv, 0xee6b2800,0x00000007,0,0, 0x220f4edb,0x00000007, 0, "UDiv"
        check   UDiv, 0x00000005,0x00000000,0,0, 0xffffffff,0x00000000, N+V, "UDiv by zero"
        check   UMod, 0xee6b2800,0x00000007,0,0, 0x00000003,0x00000007, 0, "UMod"
        check   FAdd, 0x3fc00000,0xc0880000,0,0, 0xc0300000,0xc0880000, N, "FAdd"
        check   FInc, 0x3f000000,0x41100000,0,0, 0x3fc00000,0x41100000, 0, "FInc"
        check   FSub, 0x3fc00000,0x3fc00000,0,0, 0x00000000,0x3fc00000, Z, "FSub"
        check   FDec, 0x3f000000,0x41100000,0,0, 0xbf000000,0x41100000, N, "FDec"
        check   FMul, 0x3dcccccd,0x40400000,0,0, 0x3e99999a,0x40400000, 0, "FMul"
        check   FMul, 0x7149f2ca,0x7149f2ca,0,0, 0x7f800000,0x7149f2ca, V, "FMul, too large"
        check   FMul, 0x0da24260,0x0da24260,0,0, 0x00000000,0x0da24260, Z+V, "FMul, too small"
        check   FDiv, 0x3f800000,0x40400000,0,0, 0x3eaaaaab,0x40400000, 0, "FDiv"
        check   FDiv, 0xbf800000,0x00000000,0,0, 0xff800000,0x00000000, N+V+C, "FDiv by zero"
        check   FCmp, 0x3f800000,0x40000000,0,0, 0x3f800000,0x40000000, N, "FCmp"
        check   FNeg, 0x00000000,0x3f800000,0,0, 0x00000000,0x3f800000, Z, "FNeg of zero"
        check   FNeg, 0x40000000,0x3f800000,0,0, 0xc0000000,0x3f800000, N, "FNeg"
        check   DAdd, 0x3fb99999,0x9999999a,0x3fc99999,0x9999999a, 0x3fd33333,0x33333334, 0, "DAdd"
        check   DInc, 0xc0080000,0x00000000,0x00000000,0x00000000, 0xc0000000,0x00000000, N, "DInc"
        check   DSub, 0x3ff00000,0x00000000,0x3e112e0b,0xe826d695, 0x3fefffff,0xff768fa1, 0, "DSub"
        check   DDec, 0x3ff00000,0x00000000,0x00000000,0x00000000, 0x00000000,0x00000000, Z, "DDec"
        check   DMul, 0x3fb99999,0x9999999a,0xbfd33333,0x33333333, 0xbf9eb851,0xeb851eb8, N, "DMul"
        check   DMul, 0x6974e718,0xd7d7625a,0x6974e718,0xd7d7625a, 0x7ff00000,0x00000000, V, "DMul, too large"
        check   DDiv, 0x3ff00000,0x00000000,0x40080000,0x00000000, 0x3fd55555,0x55555555, 0, "DDiv"
        check   DDiv, 0x3ff00000,0x00000000,0x00000000,0x00000000, 0x7ff00000,0x00000000, V+C, "DDiv by zero"
        check   DCmp, 0xbff00000,0x00000000,0xc0000000,0x00000000, 0xbff00000,0x00000000, 0, "DCmp, more"
        check   DCmp, 0xc0000000,0x00000000,0xbff00000,0x00000000, 0xc0000000,0x00000000, N, "DCmp, less"
        check   DCmp, 0x40140000,0x00000000,0x40140000,0x00000000, 0x40140000,0x00000000, Z, "DCmp, the same"
        check   DNeg, 0x40140000,0x00000000,0x40140000,0x00000000, 0xc0140000,0x00000000, N, "DNeg"
        read    AtoN, "-12 ", 3, -12,0, N, "AtoN, a negative number"
        read    AtoN, "4000000000", 10, 4000000000,0, 0, "AtoN, one without a sign bit"
        read    AtoN, "4300000000", 10, 0x41f004cc,0xb0000000, V, "AtoN, a large one"
        read    AtoN, "2.5e3x", 5, 0x40a38800,0x00000000, V, "AtoN, one with a point"
        read    AtoL, "+77,", 3, 77,0, 0, "AtoL"
        read    AtoL, "x", 0, -1,66, -1, "AtoL without a digit"
        read    AtoU, "123", 3, 123,0, 0, "AtoU"
        read    AtoU, "-1", 0, -1,66, -1, "AtoU with a sign"
        read    AtoF, "0.1", 3, 0x3fb99999,0xa0000000, 0, "AtoF"
        read    AtoD, "-0.1E-5;", 7, 0xbeb0c6f7,0xa0b5ed8d, N, "AtoD"
        read    AtoD, "1.5E+", -1, -1,65, -1, "AtoD with half an exponent"
        read    AtoD, "1e400", 5, 0x7ff00000,0x00000000, V, "AtoD, too large"
        check   LtoA, 0xfffe1dc0,0x00000000,0,0, 0xfffe1dc0,0x00000000, N, "LtoA"
        wrote   "0000123456"
        check   UtoA, 0xee6b2800,0x00000000,0,0, 0xee6b2800,0x00000000, 0, "UtoA"
        wrote   "4000000000"
        check   DtoA, 0xc071bc00,0x00000000,0x00140006,0, 3,0x00000000, N, "DtoA"
        wrote   "283750"
        check   DtoA, 0x400921fb,0x54442d18,0x00020010,0, 1,0x54442d18, 0, "DtoA, two behind the point"
        wrote   "314"
        check   DtoA, 0x3f8475a3,0x1a4bdba1,0x000a0002,0, -1,0x1a4bdba1, 0, "DtoA, rounded up"
        wrote   "10"
        check   FtoA, 0x501502f9,5,0x00140003,0, 11,5, 0, "FtoA"
        wrote   "100"
        check   LtoF, -7,5,0,0, 0xc0e00000,5, N, "LtoF"
        check   LtoD, -7,5,0,0, 0xc01c0000,0x00000000, N, "LtoD"
        check   UtoF, 0xffffffff,5,0,0, 0x4f800000,5, 0, "UtoF, rounded"
        check   UtoD, 0xffffffff,5,0,0, 0x41efffff,0xffe00000, 0, "UtoD"
        check   FtoL, 0xc0fccccd,5,0,0, -7,5, N, "FtoL"
        check   DtoL, 0xc01f9999,0x9999999a,0,0, -7,0x9999999a, N, "DtoL"
        check   DtoL, 0x41e65a0b,0xc0000000,0,0, 0x7fffffff,0xc0000000, V, "DtoL, too large"
        check   FtoU, 0x4f32d05e,5,0,0, 3000000000,5, N, "FtoU"
        check   DtoU, 0x41e65a0b,0xc0000000,0,0, 3000000000,0xc0000000, N, "DtoU"
        check   FtoD, 0x3f000000,5,0,0, 0x3fe00000,0x00000000, 0, "FtoD"
        check   DtoF, 0x3fb99999,0x9999999a,0,0, 0x3dcccccd,0x9999999a, 0, "DtoF"
        check   FTrn, 0xc0300000,5,0,0, 0xc0000000,5, N, "FTrn"
        check   FInt, 0x41c40000,5,0,0, 0x41c00000,5, 0, "FInt, to the even number"
        check   DInt, 0x40378000,0x00000000,0,0, 0x40380000,0x00000000, 0, "DInt"
        check   DTrn, 0x4071bc00,0x00000000,0,0, 0x4071b000,0x00000000, 0, "DTrn"
        check   DNrm, 0,3,-1,0, 0x3ff80000,0x00000000, 0, "DNrm"
        check   Sin, 0x3fe00000,0x00000000,0x3d06849b,0x86a12b9c, 0x3fdeaee8,0x744b05f0, 0, "Sin"
        check   Cos, 0x40000000,0x00000000,0x3d06849b,0x86a12b9c, 0xbfdaa226,0x57537205, N, "Cos"
        check   Tan, 0x40000000,0x00000000,0x3d06849b,0x86a12b9c, 0xc0017af6,0x2e0950f8, N, "Tan"
        check   Asn, 0xbff00000,0x00000000,0x3d06849b,0x86a12b9c, 0xbff921fb,0x54442d18, N, "Asn"
        check   Acs, 0xbff00000,0x00000000,0x3d06849b,0x86a12b9c, 0x400921fb,0x54442d18, 0, "Acs"
        check   Atn, 0x3ff00000,0x00000000,0x3d06849b,0x86a12b9c, 0x3fe921fb,0x54442d18, 0, "Atn"
        check   Log, 0x40240000,0x00000000,0x3d06849b,0x86a12b9c, 0x40026bb1,0xbbb55516, 0, "Log"
        check   Log10, 0x408f4000,0x00000000,0x3d06849b,0x86a12b9c, 0x40080000,0x00000000, 0, "Log10"
        check   Sqrt, 0x40000000,0x00000000,0x3d06849b,0x86a12b9c, 0x3ff6a09e,0x667f3bcd, 0, "Sqrt"
        check   Exp, 0x40000000,0x00000000,0x3d06849b,0x86a12b9c, 0x401d8e64,0xb8d4ddae, 0, "Exp"
        check   Log, 0xbff00000,0x00000000,0x3d06849b,0x86a12b9c, 0xbff00000,67, -1, "Log of a negative number"
        check   Asn, 0x40000000,0x00000000,0x3d06849b,0x86a12b9c, 0x40000000,67, -1, "Asn of 2"
        check   Power, 0x40000000,0x00000000,0x40240000,0x00000000, 0x40900000,0x00000000, 0, "Power"

        move.w  (failed,%a6),%d1
        bne     9f
        lea     (good,%pc),%a0
        moveq   #1,%d0
        moveq   #80,%d1
        os      I_WritLn
        moveq   #0,%d1
9:      os      F_Exit

| After a function: compares the flags, d0 and d1 with what follows the call, and prints the text behind that. For the
| flags -1 is an error: C, and the low word of d1 has the number.
keep:   .word   0x42c7                  | MOVE.W CCR,D7
        movea.l (%sp)+,%a5
        movem.l %d0-%d1/%a0,-(%sp)
        moveq   #0,%d6
        and.w   #15,%d7
        move.w  (%a5)+,%d5
        bpl     1f
        moveq   #1,%d5
        and.w   #1,%d7
        and.l   #0xffff,%d1
        move.l  (%a5),%d0
1:      cmp.w   %d5,%d7
        beq     2f
        moveq   #1,%d6
2:      cmp.l   (%a5)+,%d0
        beq     3f
        moveq   #1,%d6
3:      cmp.l   (%a5)+,%d1
        beq     4f
        moveq   #1,%d6
4:      bsr     print
        movem.l (%sp)+,%d0-%d1/%a0
        jmp     (%a5)

| Whether a0 is so far behind a1, -1 is anywhere.
behind: movea.l (%sp)+,%a5
        move.w  (%a5)+,%d5
        bmi     1f
        move.l  %a0,%d0
        sub.l   %a1,%d0
        cmp.w   %d5,%d0
        beq     1f
        move.l  %a5,-(%sp)
        lea     (left,%pc),%a5
        moveq   #1,%d6
        bsr     print
        movea.l (%sp)+,%a5
1:      jmp     (%a5)

compare: movea.l (%sp)+,%a5
        lea     (number,%a6),%a0
        moveq   #0,%d6
1:      move.b  (%a5)+,%d0
        cmp.b   (%a0)+,%d0
        beq     2f
        moveq   #1,%d6
2:      tst.b   %d0
        bne     1b
        move.l  %a5,-(%sp)
        lea     (digits,%pc),%a5
        bsr     print
        move.l  (%sp)+,%d0
        addq.l  #1,%d0
        and.b   #0xfe,%d0
        movea.l %d0,%a5
        jmp     (%a5)

| Prints the text at a5 with "ok" or "BAD" before it, by d6, and leaves a5 behind it at an even address.
print:  lea     (ok,%pc),%a0
        tst.w   %d6
        beq     1f
        addq.w  #1,(failed,%a6)
        lea     (bad,%pc),%a0
1:      lea     (line,%a6),%a2
        moveq   #4 - 1,%d0
2:      move.b  (%a0)+,(%a2)+
        dbra    %d0,2b
3:      move.b  (%a5)+,(%a2)+
        cmp.b   #13,(-1,%a2)
        bne     3b
        lea     (line,%a6),%a0
        moveq   #1,%d0
        moveq   #80,%d1
        os      I_WritLn
        move.l  %a5,%d0
        addq.l  #1,%d0
        and.b   #0xfe,%d0
        movea.l %d0,%a5
        rts

ok:     .ascii  "ok  "
bad:    .ascii  "BAD "
left:   .ascii  "  and a0 is somewhere else\r"
digits: .ascii  "  and what it wrote\r"
good:   .ascii  "No check failed.\r"
math:   .asciz  "math"
name:   .asciz  "maths"
        .balign 2
end:
