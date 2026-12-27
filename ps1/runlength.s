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

/* unpackRuns() of os/runlength.hh.

   A run is written in whole words, from the word its first pixel is in to the
   one its last pixel is in. What that leaves too much behind the run is
   overwritten by the next one, and a line ends on a whole word. SWR leaves the
   pixels before the run alone.

   The words of a run are stored by a row of SW, without a loop: the jump into
   it goes as far from its end as there are words. After it comes the next code.

   Memory has the packed bytes in pairs, as a big-endian CPU sees them, so one
   halfword is a whole run if that starts at an even address. There is one loop
   for those, and one for the others, which always has the first byte of the
   next code left over from the last halfword. */

    .set noreorder
    .set noat
    .section .text.unpackRuns, "ax", @progbits
    .align 4
    .global unpackRuns
    .type unpackRuns, @function

    .set FROM, $a0    /* always even */
    .set TO, $a1
    .set WIDTH, $a2
    .set LINES, $a3
    .set LAST, $v0    /* the ends of the two rows of SW, plus 4 */
    .set LASTODD, $v1
    .set PAIR, $t0
    .set COUNT, $t1
    .set COLOR, $t2
    .set NEXT, $t3    /* the end of the run */
    .set END, $t4     /* that, rounded up to a word */
    .set SKIP, $t5
    .set LEFT, $t6    /* in the loop for odd addresses: the byte at FROM - 1 */
    .set FOUR, $t7    /* 0x01010101 */
    .set MASK, $t8    /* -4 */
    .set EOL, $t9     /* the end of the line in the output */

    /* From the count and the color to the row of SW, where END and SKIP are
       expected. END is rounded there. */
    .macro run fill, over
    multu COLOR, FOUR
    addu  NEXT, TO, COUNT
    sltu  $at, EOL, NEXT
    bnez  $at, \over
    addiu END, NEXT, 3
    b     \fill
    and   SKIP, TO, MASK
    .endm
    .macro fill last
    and   END, END, MASK
    subu  SKIP, SKIP, END
    addu  SKIP, SKIP, \last
    mflo  COLOR
    jr    SKIP
    swr   COLOR, 0(TO)
    .set  at, -4 * 96
    .rept 96
    sw    COLOR, at(END)
    .set  at, at + 4
    .endr
    .endm
    /* A run to the end of the line. */
    .macro line fill, none, last
    andi  COLOR, COLOR, 0x7f
    multu COLOR, FOUR
    move  NEXT, EOL
    addiu LINES, LINES, -1
    beqz  LINES, \last
    addiu END, NEXT, 3
    beq   TO, EOL, \none
    addu  EOL, EOL, WIDTH
    b     \fill
    and   SKIP, TO, MASK
    .endm

unpackRuns:
    lui   FOUR, 0x0101
    ori   FOUR, 0x0101
    li    MASK, -4
    la    LAST, .Leven + 4
    la    LASTODD, .Lodd + 4
    beqz  LINES, .Lempty
    addu  EOL, TO, WIDTH
    andi  $at, FROM, 1
    beqz  $at, .Leven
    move  NEXT, TO
    lhu   PAIR, -1(FROM)
    addiu FROM, FROM, 1
    b     .Lodd
    andi  LEFT, PAIR, 0xff

.LevenRow:
    fill LAST
.Leven:
    move  TO, NEXT
.LevenHere:
    lhu   PAIR, 0(FROM)
    addiu FROM, FROM, 2
    sll   $at, PAIR, 16
    bgez  $at, .LevenPixel
    andi  COUNT, PAIR, 0xff
    beqz  COUNT, .LevenLine
    srl   COLOR, PAIR, 8
    andi  COLOR, COLOR, 0x7f
    run .LevenRow, .LevenOver
.LevenLine:
    line .LevenRow, .Leven, .Llast
.LevenOver:
    bne   TO, EOL, .LevenCut
    lw    PAIR, 16($sp)
    move  NEXT, TO
    sltu  $at, FROM, PAIR
    bnez  $at, .Leven
    nop
.Lnothing:
    jr    $ra
    li    $v0, 0
.LevenCut:
    move  NEXT, EOL
    addiu END, NEXT, 3
    b     .LevenRow
    and   SKIP, TO, MASK
.LevenPixel:
    srl   COLOR, PAIR, 8
    beq   TO, EOL, 1f
    move  LEFT, COUNT
    sb    COLOR, 0(TO)
    b     .LoddHere
    addiu TO, TO, 1
1:  lw    PAIR, 16($sp)
    nop
    sltu  $at, FROM, PAIR
    bnez  $at, .LoddHere
    nop
    b     .Lnothing
    nop

.LoddRow:
    fill LASTODD
.Lodd:
    move  TO, NEXT
.LoddHere:
    andi  $at, LEFT, 0x80
    beqz  $at, .LoddPixel
    andi  COLOR, LEFT, 0x7f
    lhu   PAIR, 0(FROM)
    addiu FROM, FROM, 2
    srl   COUNT, PAIR, 8
    beqz  COUNT, .LoddLine
    andi  LEFT, PAIR, 0xff
    run .LoddRow, .LoddOver
.LoddLine:
    line .LoddRow, .Lodd, .LlastOdd
.LoddOver:
    bne   TO, EOL, .LoddCut
    lw    PAIR, 16($sp)
    move  NEXT, TO
    sltu  $at, FROM, PAIR
    bnez  $at, .Lodd
    nop
    b     .Lnothing
    nop
.LoddCut:
    move  NEXT, EOL
    addiu END, NEXT, 3
    b     .LoddRow
    and   SKIP, TO, MASK
.LoddPixel:
    beq   TO, EOL, 1f
    nop
    sb    COLOR, 0(TO)
    b     .LevenHere
    addiu TO, TO, 1
1:  lw    PAIR, 16($sp)
    nop
    sltu  $at, FROM, PAIR
    bnez  $at, .LevenHere
    nop
    b     .Lnothing
    nop

    /* The last run of the last line; FROM is one too far if LEFT is in use. */
.LlastOdd:
    addiu FROM, FROM, -1
.Llast:
    mflo  COLOR
    beq   TO, EOL, 2f
    move  $v0, FROM
    swr   COLOR, 0(TO)
    and   TO, TO, MASK
    addiu TO, TO, 4
    sltu  $at, TO, EOL
1:  beqz  $at, 2f
    addiu TO, TO, 4
    sltu  $at, TO, EOL
    b     1b
    sw    COLOR, -4(TO)
2:  jr    $ra
    nop
.Lempty:
    jr    $ra
    move  $v0, FROM

    .size unpackRuns, .-unpackRuns
