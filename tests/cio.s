| Checks the C library module of the player, which a program links to TRAP 13. Its functions get two arguments
| in d0 and d1 and the others on the stack, and are called by small pieces of code that a program has for them.
| Writes a line for each check and ends with the number of the ones that failed. From a disc that cio.py makes,
| it reads files there too.

        .equ    I_WritLn, 0x8c
        .equ    F_Exit, 0x06

        .macro  os call
        trap    #0
        .word   \call
        .endm

| Pushes an argument: s for the address of something in this module, d for the one of something in the data,
| v for a value.
        .macro  push kind, value
        .ifc    \kind,s
        pea     (\value,%pc)
        .endif
        .ifc    \kind,d
        pea     (\value,%a6)
        .endif
        .ifc    \kind,v
        move.l  \value,-(%sp)
        .endif
        .endm
        .macro  call function, k0=v, v0=#0, k1=v, v1=#0, k2, v2, k3, v3, k4, v4, k5, v5, k6, v6, k7, v7
        movea.l %sp,%a4
        .ifnb   \k7
        push    \k7, "\v7"
        .endif
        .ifnb   \k6
        push    \k6, "\v6"
        .endif
        .ifnb   \k5
        push    \k5, "\v5"
        .endif
        .ifnb   \k4
        push    \k4, "\v4"
        .endif
        .ifnb   \k3
        push    \k3, "\v3"
        .endif
        .ifnb   \k2
        push    \k2, "\v2"
        .endif
        push    \k1, "\v1"
        push    \k0, "\v0"
        movem.l (%sp)+,%d0/%d1
        bsr     \function
        movea.l %a4,%sp
        .endm

| A value that has to be a number.
        .macro  equal value, number, text
        move.l  \value,%d1
        move.l  #\number,%d2
        lea     (9002f,%pc),%a1
        bsr     result
        bra     9003f
9002:   .ascii  "\text\r"
        .balign 2
9003:
        .endm
| What a function gave back.
        .macro  gives number, text
        equal   %d0, \number, "\text"
        .endm
| The text in `buffer`.
        .macro  same text
        lea     (9002f,%pc),%a1
        bsr     compare
        bra     9003f
9002:   .asciz  "\text"
        .balign 2
9003:
        .endm

| The way most of these are in a program, and one that takes the error itself.
        .macro  library name, number
\name:  trap    #13
        .word   \number
        rts
        .endm
        .macro  careful name, number
\name:  trap    #13
        .word   \number
        bcc     9001f
        move.l  %d1,(other,%a6)
9001:   rts
        .endm

        .text
module: .word   0x4afc,1
        .long   0,0,name - module
        .word   0x0555,0x0101,0x8001,1
        .space  0x16
        .word   0
        .long   start - module,default - module,3072,1024,0,0

        .equ    failed, -0x8000
        .equ    errno, failed + 4
        .equ    other, errno + 4
        .equ    file, other + 4
        .equ    where, file + 4
        .equ    number, where + 4
        .equ    double, number + 8
        .equ    broken, double + 8
        .equ    line, broken + 40
        .equ    buffer, line + 140
        .equ    large, buffer + 200

| A program has several like this one, around its system calls.
broken_call:
        move.l  %d1,(errno,%a6)
        moveq   #-1,%d0
        rts

        library fopen, 0x00
        library fdopen, 0x01
        library freopen, 0x02
        library setbuf, 0x03
        library fseek, 0x04
        library rewind, 0x05
        library fread, 0x06
        library gets, 0x07
        library fgets, 0x08
        library getc, 0x09
        library ungetc, 0x0a
        library getw, 0x0b
        library printf, 0x0c
        library fprintf, 0x0d
        library sprintf, 0x0e
        library fwrite, 0x0f
        library puts, 0x10
        library fputs, 0x11
        library putc, 0x12
        library putw, 0x13
        library fflush, 0x14
        library fclose, 0x15
        library ftell, 0x16
        library errmsg, 0x17
        library sscanf, 0x1a
        library fscanf, 0x19
        library access, 0x1b
        library create, 0x1c
        library creat, 0x1d
        careful open, 0x1e
        library unlink, 0x20
        library dup, 0x22
        library read, 0x23
        library readln, 0x24
        library write, 0x25
        library writeln, 0x26
        library lseek, 0x27
        library getstat, 0x28
        library setstat, 0x29
        library close, 0x2a
        library prgname, 0x33
        library getenv, 0x35
        library asctime, 0x36
        library gmtime, 0x37
        library mktime, 0x39
        library time, 0x3a
        library malloc, 0x3b
        library calloc, 0x3c
        library realloc, 0x3d
        library free, 0x3e
        library lmalloc, 0x41
        library lfree, 0x42
        library lrealloc, 0x43
| One with a frame of its own.
framed: link    %a5,#0
        trap    #13
        .word   0x0e
        unlk    %a5
        rts

| Links the module when it is called for the first time, and does that call again.
default: movem.l %d0/%d1/%a0-%a2,-(%sp)
        moveq   #13,%d0
        moveq   #0,%d1
        lea     (cio,%pc),%a0
        os      0x21                    | F$TLink
        bcs     1f
        movem.l (%sp)+,%d0/%d1/%a0-%a2
        movea.l (%sp),%a6
        addq.l  #8,%sp
        subq.l  #4,(%sp)
        rts
1:      os      F_Exit

start:  clr.l   (failed,%a6)
        clr.l   (errno,%a6)
        clr.l   (other,%a6)
        movea.l %sp,%a3

| Text
        call    printf, s, percent, v, #100, s, words, v, #-5
        gives   32, "printf"
        call    puts, s, words
        call    sprintf, d, buffer, s, integers, v, #-42, v, #42, v, #0xbeef, v, #0xbeef, v, #8, v, #0xffffffff
        gives   30, "the length of a text"
        same    "-42 42 beef BEEF 10 4294967295"
        call    sprintf, d, buffer, s, widths, v, #42, v, #42, v, #-42, v, #6, v, #7
        same    "[   42][42   ][-0042][     7]"
        call    sprintf, d, buffer, s, strings, s, words, s, words, s, words, v, #'x'
        same    "[some words][  some words][some][x]%"
        call    framed, d, buffer, s, integers, v, #1, v, #2, v, #3, v, #4, v, #5, v, #6
        same    "1 2 3 4 5 6"
        call    sprintf, d, buffer, s, reals, v, #0x400921fb, v, #0x54442d18, v, #0xc0590000, v, #0
        same    "3.141593 -1.000e+002"
        call    sprintf, d, buffer, s, short, v, #0x3fb99999, v, #0x9999999a, v, #0x412e8480, v, #0
        same    "0.1 1e+006"
        call    sprintf, d, buffer, s, short, v, #0x40590000, v, #0, v, #0, v, #0
        same    "100 0"
        call    sprintf, d, buffer, s, few, v, #0x3f747ae1, v, #0x47ae147b, v, #0x44000000, v, #0
        same    "0.01 36893488147419103000"

        call    sscanf, s, input, s, takes, d, number, d, buffer, d, double, d, number + 4
        gives   4, "sscanf"
        equal   "(number,%a6)", -12, "a number"
        same    "abc"
        equal   "(double,%a6)", 0x40040000, "half of a double"
        equal   "(number + 4,%a6)", 0x1f, "a hexadecimal one"
        call    sscanf, s, input, s, set, d, buffer, d, number
        gives   2, "sscanf with a set, and one that is not kept"
        same    "-12 "
        call    sscanf, s, nothing, s, takes, d, number
        gives   -1, "nothing to scan"
        call    sscanf, s, words, s, takes, d, number
        gives   0, "and something else than a number"

| Files
        call    fopen, s, missing, s, r
        gives   0, "a file that isn't there"
        equal   "(errno,%a6)", 216, "errno"
        equal   "(other,%a6)", 0, "not where another function has it"
        clr.l   (errno,%a6)
        call    open, s, missing, v, #1
        gives   -1, "the same with open()"
        equal   "(other,%a6)", 216, "that takes its error itself"
        equal   "(errno,%a6)", 0, "and is left alone"
        call    access, s, saved, v, #0
        gives   -1, "access"
        call    fopen, s, saved, s, w
        move.l  %d0,(file,%a6)
        tst.l   %d0
        sne     %d0
        and.l   #1,%d0
        gives   1, "fopen to write"
        call    fprintf, v, "(file,%a6)", s, percent, v, #7, s, words, v, #9
        gives   29, "fprintf"
        call    fputs, s, words, v, "(file,%a6)"
        call    putc, v, #13, v, "(file,%a6)"
        gives   13, "putc"
        call    putw, v, #-2, v, "(file,%a6)"
        call    fwrite, s, words, v, #2, v, #5, v, "(file,%a6)"
        gives   5, "fwrite"
        call    ftell, v, "(file,%a6)"
        gives   52, "ftell"
        call    fclose, v, "(file,%a6)"
        gives   0, "fclose"
        call    access, s, saved, v, #1
        gives   0, "now it is there"

        call    fopen, s, saved, s, r
        move.l  %d0,(file,%a6)
        call    fgets, d, buffer, v, #100, v, "(file,%a6)"
        sub.l   %a6,%d0
        gives   buffer, "fgets"
        call    sprintf, d, large, s, asis, d, buffer
        gives   29, "its length"
        call    getc, v, "(file,%a6)"
        gives   's', "getc"
        call    ungetc, v, #'S', v, "(file,%a6)"
        gives   'S', "ungetc"
        call    fgets, d, buffer, v, #5, v, "(file,%a6)"
        same    "Some"
        call    ftell, v, "(file,%a6)"
        gives   33, "ftell in the buffer"
        call    fseek, v, "(file,%a6)", v, #7, v, #1
        gives   0, "fseek from here"
        call    getw, v, "(file,%a6)"
        gives   -2, "getw"
        call    fread, d, buffer, v, #4, v, #100, v, "(file,%a6)"
        gives   2, "fread to the end"
        call    getc, v, "(file,%a6)"
        gives   -1, "nothing more"
        movea.l (file,%a6),%a0
        moveq   #0,%d0
        move.w  (12,%a0),%d0
        and.w   #0x30,%d0
        gives   0x10, "feof"
        call    fseek, v, "(file,%a6)", v, #-3, v, #2
        call    getc, v, "(file,%a6)"
        gives   'r', "fseek from the end"
        call    rewind, v, "(file,%a6)"
        call    fscanf, v, "(file,%a6)", s, line_in, d, number, d, buffer
        gives   2, "fscanf"
        equal   "(number,%a6)", 7, "a number from a file"
        same    "of"
        call    freopen, s, saved, s, a, v, "(file,%a6)"
        sub.l   (file,%a6),%d0
        gives   0, "freopen, to add something"
        call    fputs, s, words, v, "(file,%a6)"
        call    fclose, v, "(file,%a6)"
        call    fclose, v, "(file,%a6)"
        gives   0, "fclose again is no error"

        call    open, s, saved, v, #3
        move.l  %d0,(where,%a6)
        call    lseek, v, "(where,%a6)", v, #0, v, #2
        gives   62, "lseek"
        call    getstat, v, #2, v, "(where,%a6)", d, number
        gives   0, "getstat"
        equal   "(number,%a6)", 62, "the size"
        call    lseek, v, "(where,%a6)", v, #29, v, #0
        call    readln, v, "(where,%a6)", d, buffer, v, #100
        gives   11, "readln"
        call    lseek, v, "(where,%a6)", v, #-7, v, #1
        call    read, v, "(where,%a6)", d, buffer, v, #6
        clr.b   (buffer + 6,%a6)
        same    " words"
        call    write, v, "(where,%a6)", s, words, v, #4
        gives   4, "write"
        call    dup, v, "(where,%a6)"
        move.l  %d0,%d7
        call    fdopen, v, %d7, s, r
        move.l  %d0,(file,%a6)
        call    fseek, v, "(file,%a6)", v, #0, v, #0
        call    setbuf, v, "(file,%a6)", v, #0
        call    getc, v, "(file,%a6)"
        gives   '7', "fdopen"
        call    lseek, v, "(where,%a6)", v, #0, v, #1
        gives   1, "one byte at a time without a buffer"
        call    fclose, v, "(file,%a6)"
        call    close, v, "(where,%a6)"
        gives   0, "close"
        call    close, v, "(where,%a6)"
        gives   -1, "close again"
        equal   "(errno,%a6)", 201, "is an error"
        call    creat, s, saved, v, #3
        move.l  %d0,(where,%a6)
        call    getstat, v, #6, v, "(where,%a6)"
        gives   -1, "creat makes it empty"
        call    close, v, "(where,%a6)"
        call    create, s, saved, v, #2, v, #3
        gives   -1, "create does not"
        call    unlink, s, saved
        gives   0, "unlink"
        call    unlink, s, saved
        gives   -1, "unlink again"

| Memory
        call    malloc, v, #100
        move.l  %d0,(where,%a6)
        and.l   #7,%d0
        gives   0, "malloc"
        movea.l (where,%a6),%a0
        moveq   #100 / 4 - 1,%d0
1:      move.l  #0x55aa1234,(%a0)+
        dbra    %d0,1b
        call    malloc, v, #20
        move.l  %d0,%d7
        call    realloc, v, "(where,%a6)", v, #5000
        move.l  %d0,(where,%a6)
        movea.l %d0,%a0
        equal   "(96,%a0)", 0x55aa1234, "realloc keeps what is in it"
        call    calloc, v, #10, v, #10
        movea.l %d0,%a2
        movea.l %d0,%a0
        moveq   #100 / 4 - 1,%d1
        moveq   #0,%d0
1:      or.l    (%a0)+,%d0
        dbra    %d1,1b
        gives   0, "calloc is all zero"
        call    free, v, %a2
        call    free, v, %d7
        call    free, v, "(where,%a6)"
        call    malloc, v, #0x7000000
        gives   0, "too much"
        equal   "(errno,%a6)", 207, "says errno"
| Many blocks that come and go
        moveq   #0,%d5
        moveq   #0,%d6
        lea     (large,%a6),%a2
        moveq   #64 - 1,%d1
1:      clr.l   (%a2)+
        dbra    %d1,1b
        move.l  #3000,%d6
        move.l  #12345,%d4
2:      mulu    #25173,%d4
        add.w   #13849,%d4
        moveq   #63,%d3
        move.w  %d4,%d1
        lsr.w   #4,%d1
        and.w   %d1,%d3
        lsl.w   #2,%d3
        lea     (large,%a6),%a2
        adda.w  %d3,%a2
        move.l  (%a2),%d0
        beq     4f
        movea.l %d0,%a0                 | is it still what was put there?
        move.l  (%a0),%d1
        lea     (-4,%a0,%d1.l),%a1
        cmp.l   (%a1),%d1
        beq     3f
        addq.l  #1,%d5
3:      bsr     free
        clr.l   (%a2)
        bra     5f
4:      moveq   #0,%d0
        move.w  %d4,%d0
        lsr.w   #6,%d0
        and.w   #0x3fc,%d0
        addq.l  #8,%d0
        move.l  %d0,%d7
        bsr     malloc
        move.l  %d0,(%a2)
        beq     5f
        movea.l %d0,%a0
        move.l  %d7,(%a0)
        move.l  %d7,(-4,%a0,%d7.l)
5:      subq.l  #1,%d6
        bne     2b
        equal   %d5, 0, "3000 times malloc or free"
        lea     (large,%a6),%a2
        moveq   #64 - 1,%d6
6:      move.l  (%a2)+,%d0
        bsr     free
        dbra    %d6,6b
        call    lmalloc, v, #24
        move.l  %d0,(where,%a6)
        movea.l %d0,%a0
        move.l  #77,(20,%a0)
        call    lrealloc, v, "(where,%a6)", v, #48, v, #24
        movea.l %d0,%a0
        equal   "(20,%a0)", 77, "_lrealloc"
        call    lfree, v, %a0, v, #48

| Time
        move.l  #951782400,(number,%a6)
        call    gmtime, d, number
        movea.l %d0,%a2
        equal   "(16,%a2)", 1, "gmtime: February"
        equal   "(12,%a2)", 29, "the 29th"
        equal   "(24,%a2)", 2, "a Tuesday"
        equal   "(28,%a2)", 59, "day 59"
        call    asctime, v, %a2
        move.l  %d0,%d7
        call    sprintf, d, buffer, s, date, v, %d7
        same    "Tue Feb 29 00:00:00 2000"
        lea     (broken,%a6),%a0
        moveq   #9 - 1,%d1
1:      move.l  (%a2)+,(%a0)+
        dbra    %d1,1b
        add.l   #25,(broken + 8,%a6)    | hours
        call    mktime, d, broken
        gives   951872400, "mktime"
        equal   "(broken + 12,%a6)", 1, "it is March then"
        call    time, d, number
        sub.l   (number,%a6),%d0
        gives   0, "time"

        call    prgname
        move.l  %d0,%d7
        call    sprintf, d, buffer, s, asis, v, %d7
        same    "cio"
        call    getenv, s, words
        gives   0, "getenv"
        call    errmsg, v, #1234, s, percent, v, #1, s, words, v, #2
        gives   1234, "_errmsg"
        suba.l  %sp,%a3
        equal   %a3, 0, "the stack is as before"

| From the disc
        call    fopen, s, disc, s, r
        move.l  %d0,(file,%a6)
        beq     8f
        call    fgets, d, buffer, v, #100, v, "(file,%a6)"
        clr.b   (buffer + 17,%a6)
        same    "This is the first"
        call    ftell, v, "(file,%a6)"
        gives   46, "one line of a file on the disc"
        call    fclose, v, "(file,%a6)"
        call    fopen, s, numbers, s, r
        move.l  %d0,(file,%a6)
        call    getw, v, "(file,%a6)"
        call    fread, d, large, v, #2, v, #700, v, "(file,%a6)"
        gives   700, "fread over several buffers"
        moveq   #0,%d0
        move.w  (large + 1398,%a6),%d0
        gives   700, "the last number"
        call    malloc, v, #60000
        move.l  %d0,(where,%a6)
        call    fread, v, "(where,%a6)", v, #2, v, #30000, v, "(file,%a6)"
        gives   30000, "30 sectors"
        movea.l (where,%a6),%a0
        adda.l  #59998,%a0
        moveq   #0,%d0
        move.w  (%a0),%d0
        gives   30700, "and that one's last"
        call    getw, v, "(file,%a6)"
        gives   30701, "the one after them"
        call    fseek, v, "(file,%a6)", v, #-2, v, #2
        call    getw, v, "(file,%a6)"
        gives   -1, "the end of the file"
        call    getc, v, "(file,%a6)"
        gives   -1, "nothing more"
        call    fclose, v, "(file,%a6)"
        bra     9f
8:      call    puts, s, no_disc
9:
        move.l  (failed,%a6),%d7
        beq     1f
        call    printf, s, some, v, %d7
        bra     2f
1:      call    puts, s, good
2:      move.l  %d7,%d1
        os      F_Exit

| d1 has to be d2, a1 is the text for that.
result: movem.l %d0-%d7/%a0-%a3,-(%sp)
        lea     (ok,%pc),%a0
        cmp.l   %d1,%d2
        beq     2f
        move.l  %d1,-(%sp)
        addq.l  #1,(failed,%a6)
        lea     (was,%pc),%a0
        move.l  %a0,%d0
        bsr     printf
        addq.l  #4,%sp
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
| The buffer has to have the text at a1.
compare: movem.l %d0-%d7/%a0-%a3,-(%sp)
        movea.l %a1,%a2
        lea     (buffer,%a6),%a0
1:      cmpm.b  (%a0)+,(%a1)+
        bne     2f
        tst.b   (-1,%a0)
        bne     1b
        lea     (fits,%pc),%a0
        bra     3f
2:      addq.l  #1,(failed,%a6)
        pea     (buffer,%a6)
        lea     (is,%pc),%a0
        move.l  %a0,%d0
        lea     (buffer,%a6),%a1
        move.l  %a1,%d1
        bsr     printf
        addq.l  #4,%sp
        lea     (misses,%pc),%a0
3:      move.l  %a0,%d0
        move.l  %a2,%d1
        bsr     printf
        movem.l (%sp)+,%d0-%d7/%a0-%a3
        rts

ok:     .ascii  "ok  "
bad:    .ascii  "BAD "
was:    .asciz  "    is %x\r"
is:     .asciz  "    is \"%s\"\r"
fits:   .asciz  "ok  \"%s\"\r"
misses: .asciz  "BAD \"%s\"\r"
good:   .asciz  "No check failed."
some:   .asciz  "%d checks failed\r"
no_disc: .asciz "(no files on a disc)"
percent: .asciz "%d%% of %s, and %d more\r"
words:  .asciz  "some words"
integers: .asciz "%d %u %x %X %o %lu"
widths: .asciz  "[%5d][%-5d][%05d][%*d]"
strings: .asciz "[%s][%12s][%.4s][%c]%%"
reals:  .asciz  "%f %.3e"
short:  .asciz  "%g %g"
few:    .asciz  "%.2f %.0f"
input:  .asciz  "-12 abc 2.5e0 0x1f"
takes:  .asciz  "%d %s %lf %x"
set:    .asciz  "%[-0-9 ]%*c%*s %*f 0x%x"
line_in: .asciz "%d%% %s"
nothing: .asciz ""
asis:   .asciz  "%s"
date:   .asciz  "%.24s"
r:      .asciz  "r"
w:      .asciz  "w"
a:      .asciz  "a"
missing: .asciz "/nvr/nobody"
saved:  .asciz  "/nvr/words"
disc:   .asciz  "/cd/TEXT/HELLO.TXT"
numbers: .asciz "/cd/DATA/NUMBERS.BIN"
cio:    .byte   'c','i','o'
        .byte   0
name:   .asciz  "cio"
        .balign 2
end:
