/*

MIT License

Copyright (c) 2026 PCSX-Redux authors

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.

*/

/* dyuvLine() of os/dyuv.hh, two pixels from each 16-bit word of the program.

   The scratchpad has a table of 256 words, one for every byte of the picture:
       upper half: difference of Y << 8,  lower half: difference of U or V << 6
   Y stays in the upper half of a register as (Y - 128) << 8 and wraps around
   by itself. One MTC2 to VXY0 or VXY1 then has U and Y, and one to VZ0 or VZ1
   takes V and leaves the upper half alone.

   For every pixel an MVMVA makes red, green and blue out of a vector, and
   reading ORGB cuts them off and packs them into 15 bits. While it works on
   one vector the next one is loaded. The first pixel of a pair has the matrix
   RT, the second one LL, with half of the factors and the sum of two U or V.
   MFC2 takes the console three cycles, so the first pixel goes to memory
   by SWC2 and the second one over the zeros next to it.

   Memory has the program's words in our byte order. */

#include "common/hardware/cop2.h"
        .set noreorder
        .set noat
        .section .text.dyuvLine, "ax", @progbits

#define SRC $a0
#define DST $a1
#define APART $a2
#define START $a3
#define w_  $t0
#define i_  $t1
#define d0  $t2             /* of the byte with U and Y */
#define d1  $t3             /* of the byte with V and the second Y */
#define m_  $t4             /* difference of the second Y */
#define A   $t5             /* Y and U */
#define V   $t6
#define A2  $t7             /* the same of the next pair, in turn */
#define V2  $v0
#define q1  $t8
#define TBL $t9
#define HI  $a3             /* 0xffff0000, once START is done */
#define CLR $v1             /* 0xff003fc0 */
#define END $at
#define s_  $s0
#define LAST $s1

        .macro index shift
    .if \shift < 0
        sll     i_, w_, 2
    .else
        srl     i_, w_, \shift
    .endif
        .endm

/* 26 instructions for a pair, and the load of a word for every second one. At
   the start the vector for its first pixel is not loaded yet, and the one for
   the second pixel of the pair before is. */
.macro inpair A, B, V, X, off, newword, sh0, sh1, last
        cop2    COP2_MVMVA(1, COP2_MX_LL, 1, COP2_CV_TR, 1)        # previous pixel 1
        mtc2    \A, $0
        mtc2    \V, $1
    .if \newword
        lw      w_, \newword(SRC)
    .endif
        addu    \A, \A, m_                  # Y1
        index   \sh0
        andi    i_, i_, 0x3fc
        addu    i_, i_, TBL
        lw      d0, 0(i_)
        mfc2    q1, $29
        cop2    COP2_MVMVA(1, COP2_MX_RT, 0, COP2_CV_TR, 1)        # pixel 0
        sh      q1, (\off - 2)(DST)         # over the zeros of the swc2
        index   \sh1
        andi    i_, i_, 0x3fc
        addu    i_, i_, TBL
        lw      d1, 0(i_)
        addu    \B, \A, d0
        and     \B, \B, CLR                 # next pair (U, Y0)
        andi    s_, \B, 0xffff
        addu    s_, \A, s_                  # (U + next U, Y1)
        mtc2    s_, $2
        addu    \X, \V, d1
        andi    \X, \X, 0x3fc0
        addu    s_, \V, \X
        mtc2    s_, $3
        swc2    $29, \off(DST)             # pixel 0, high half zero
    .if \last
        addiu   SRC, SRC, 8
        addiu   DST, DST, 16
        bne     SRC, END, 2b
    .endif
        and     m_, d1, HI
.endm

        .globl  dyuvLine
        .type   dyuvLine, @function
        .align  4
dyuvLine:
        addiu   $sp, $sp, -8
        sw      s_, 0($sp)
        sw      LAST, 4($sp)
        lui     TBL, 0x1f80
        lui     CLR, 0xff00
        ori     CLR, CLR, 0x3fc0
        /* START has Y, U and V as bytes. */
        srl     A2, START, 16
        addiu   A2, A2, -128
        sll     A2, A2, 24
        srl     i_, START, 2
        andi    i_, i_, 0x3fc0
        or      A2, A2, i_
        sll     V2, START, 6
        andi    V2, V2, 0x3fc0
        lui     HI, 0xffff
        lw      w_, 0(SRC)
        nop
        srl     i_, w_, 6
        andi    i_, i_, 0x3fc
        addu    i_, i_, TBL
        lw      d0, 0(i_)
        sll     i_, w_, 2
        andi    i_, i_, 0x3fc
        addu    i_, i_, TBL
        lw      d1, 0(i_)
        addu    A, A2, d0
        and     A, A, CLR
        and     m_, d1, HI
        addu    V, V2, d1
        andi    V, V, 0x3fc0
        addiu   END, SRC, 192
        addiu   LAST, SRC, 384
2:      inpair  A, A2, V, V2,  0, 0, 22, 14, 0
        inpair  A2, A, V2, V,  4, 4, 6, -1, 0
        inpair  A, A2, V, V2,  8, 0, 22, 14, 0
        inpair  A2, A, V2, V, 12, 8, 6, -1, 1
        beq     END, LAST, 3f
        nop
        move    END, LAST
        b       2b
        addu    DST, DST, APART
3:      /* The last pixel has no pair behind it, and takes its own U and V twice. */
        andi    s_, A2, 0xffff
        addu    s_, A2, s_
        mtc2    s_, $2
        addu    s_, V2, V2
        mtc2    s_, $3
        nop
        nop
        cop2    COP2_MVMVA(1, COP2_MX_LL, 1, COP2_CV_TR, 1)
        lw      s_, 0($sp)
        lw      LAST, 4($sp)
        mfc2    q1, $29
        addiu   $sp, $sp, 8
        jr      $ra
        sh      q1, -2(DST)
        .size   dyuvLine, .-dyuvLine
