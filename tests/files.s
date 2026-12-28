| Reads files off the disc in every way that a program has, and compares. Writes
| a line for each check and ends with the number of the ones that failed.
| files.py makes the disc for it.

        .equ    I_Open, 0x84
        .equ    I_ChgDir, 0x86
        .equ    I_Seek, 0x88
        .equ    I_Read, 0x89
        .equ    I_ReadLn, 0x8b
        .equ    I_WritLn, 0x8c
        .equ    I_GetStt, 0x8d
        .equ    I_Close, 0x8f
        .equ    F_Exit, 0x06
        .equ    F_Load, 0x01
        .equ    F_SRqMem, 0x28
        .equ    F_SRtMem, 0x29
        .equ    F_SRqCMem, 0x5c
        .equ    SS_Size, 2
        .equ    SS_Pos, 5
        .equ    SS_EOF, 6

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
        .macro  load name
        lea     (\name,%pc),%a0
        moveq   #1,%d0
        os      F_Load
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
        .equ    block, path + 4
        .equ    buffer, path + 16
        .equ    c_room, 8000

start:  clr.w   (failed,%a6)

| A text, line by line.
        open    text, 1
        move.w  %d0,(path,%a6)
        want    0, "open TEXT/HELLO.TXT"
1:      move.w  (path,%a6),%d0
        lea     (buffer,%a6),%a0
        move.l  #80,%d1
        os      I_ReadLn
        bcs     2f
        moveq   #1,%d0
        lea     (buffer,%a6),%a0
        os      I_WritLn
        bra     1b
2:      equal   %d1, 211, "end of the text"
        close
        want    0, "close it"

| Numbers, each word one more than the last, read in pieces of odd sizes to odd
| and even addresses.
        open    numbers, 1
        move.w  %d0,(path,%a6)
        want    0, "open /cd/data/NUMBERS.BIN"
        move.w  (path,%a6),%d0
        moveq   #SS_Size,%d1
        os      I_GetStt
        equal   %d2, 131072, "its size"
        moveq   #0,%d7                  | the position
        moveq   #0,%d6                  | bytes that are wrong
        lea     (sizes,%pc),%a2
3:      moveq   #0,%d1
        move.w  (%a2)+,%d1
        bne     4f
        lea     (sizes,%pc),%a2
        bra     3b
4:      lea     (buffer,%a6),%a0
        move.l  %d1,%d0
        and.w   #3,%d0
        adda.w  %d0,%a0
        movea.l %a0,%a3
        move.w  (path,%a6),%d0
        os      I_Read
        bcs     6f
        move.l  %d1,%d0
5:      subq.l  #1,%d0
        bmi     3b
        move.l  %d7,%d2                 | byte n is the high or low one of word n / 2
        lsr.l   #1,%d2
        btst    #0,%d7
        bne     51f
        lsr.w   #8,%d2
51:     addq.l  #1,%d7
        cmp.b   (%a3)+,%d2
        beq     5b
        addq.l  #1,%d6
        bra     5b
6:      equal   %d1, 211, "read to its end"
        equal   %d7, 131072, "all of it"
        equal   %d6, 0, "every byte right"
        move.w  (path,%a6),%d0
        moveq   #SS_EOF,%d1
        os      I_GetStt
        want    211, "SS_EOF at the end"
        move.w  (path,%a6),%d0
        move.l  #100000,%d1
        os      I_Seek
        move.w  (path,%a6),%d0
        lea     (buffer,%a6),%a0
        moveq   #4,%d1
        os      I_Read
        move.l  (buffer,%a6),%d0
        equal   %d0, 0xc350c351, "seek to 100000 and read"
        move.w  (path,%a6),%d0
        moveq   #SS_Pos,%d1
        os      I_GetStt
        equal   %d2, 100004, "SS_Pos"
        close

| Directories.
        open    missing, 1
        want    216, "a file that is not there"
        open    data, 1
        want    214, "a directory as a file"
        lea     (data,%pc),%a0
        moveq   #1,%d0
        os      I_ChgDir
        want    0, "change to DATA"
        open    short, 1
        want    0, "NUMBERS.BIN from there"
        os      I_Close
        open    up, 1
        want    0, "../TEXT/HELLO.TXT"
        os      I_Close
        open    last, 1
        want    0, "the last one of 100 files"
        os      I_Close

| The sectors themselves.
        open    raw, 1
        move.w  %d0,(path,%a6)
        want    0, "open /cd@"
        move.w  (path,%a6),%d0
        move.l  #16 * 2048,%d1
        os      I_Seek
        move.w  (path,%a6),%d0
        lea     (buffer,%a6),%a0
        move.l  #3 * 2048,%d1
        os      I_Read
        equal   %d1, 2 * 2048, "a read ends with the disc label"
        move.l  (buffer,%a6),%d0
        equal   %d0, 0x0143442d, "and it is one"
        close

| Files with sectors of others in between, and of the kind for real time.
        open    one, 1
        move.w  %d0,(path,%a6)
        want    0, "open MIXED/ONE"
        move.w  (path,%a6),%d0
        lea     (buffer,%a6),%a0
        move.l  #c_room,%d1
        os      I_Read
        equal   %d1, 3 * 2048, "all of it"
        move.l  (buffer,%a6),%d0
        equal   %d0, 0x11110000, "its first sector"
        move.l  (buffer + 2048,%a6),%d0
        equal   %d0, 0x11110001, "its second"
        move.l  (buffer + 4096,%a6),%d0
        equal   %d0, 0x11110002, "its third"
        close
        open    two, 1
        move.w  %d0,(path,%a6)
        want    0, "open MIXED/TWO"
        move.w  (path,%a6),%d0
        lea     (buffer,%a6),%a0
        move.l  #c_room,%d1
        os      I_Read
        move.l  (buffer + 4096,%a6),%d0
        equal   %d0, 0x22220002, "its third sector"
        close
        open    realtime, 1
        move.w  %d0,(path,%a6)
        want    0, "open MIXED/REALTIME"
        move.w  (path,%a6),%d0
        lea     (buffer,%a6),%a0
        moveq   #4,%d1
        os      I_Read
        want    244, "I$Read refuses form 2"

| Files that are larger than the memory, or have sectors nobody can read, behind their modules.
        load    behind
        want    0, "F$Load of a file with 2 MB behind its module"
        move.l  (4,%a2),%d3
        equal   %d3, 126, "  and that is the module"
        move.l  #0x80000,%d0
        os      F_SRqMem
        want    0, "  and the rest of the memory is free"
        move.l  %a2,(block,%a6)
        load    form2
        want    0, "F$Load of a file with form 2 behind its module"
        load    large
        want    207, "F$Load refuses a module that is too large"

| All of one plane's memory, and a file in the other's. Before that the 512 KB go back.
        movea.l (block,%a6),%a2
        move.l  #0x80000,%d0
        os      F_SRtMem
        moveq   #-1,%d0
        move.l  #0x81,%d1
        os      F_SRqCMem
        want    0, "F$SRqCMem of all there is for plane B"
        moveq   #16,%d0
        move.l  #0x81,%d1
        os      F_SRqCMem
        want    207, "  and then there is no more"
        lea     (form2,%pc),%a0
        move.l  #0x81,%d0
        move.l  #0x80,%d1
        os      F_Load
        want    0, "  F$Load to the memory of plane A"
        move.l  #0x40000,%d0
        os      F_SRqMem
        want    0, "  and 256 KB of any"
        moveq   #16,%d0
        move.l  #0x90,%d1
        os      F_SRqCMem
        want    237, "  but none of a color that isn't there"

        moveq   #0,%d1
        move.w  (failed,%a6),%d1
        bne     7f
        lea     (good,%pc),%a0
        moveq   #1,%d0
        moveq   #80,%d1
        os      I_WritLn
        moveq   #0,%d1
7:      os      F_Exit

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
2:      lea     (buffer + 7000,%a6),%a2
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
sizes:  .word   1, 2, 3, 2047, 5, 2048, 4100, 7000, 6143, 512, 0
ok:     .ascii  "ok  "
bad:    .ascii  "BAD "
good:   .ascii  "No check failed.\r"
text:   .asciz  "TEXT/HELLO.TXT"
numbers: .asciz "/cd/data/NUMBERS.BIN"
missing: .asciz "TEXT/NOTHING"
data:   .asciz  "DATA"
short:  .asciz  "numbers.bin"
up:     .asciz  "../TEXT/HELLO.TXT"
last:   .asciz  "/cd/MANY/FILE.099"
raw:    .asciz  "/cd@"
one:    .asciz  "/cd/MIXED/ONE"
two:    .asciz  "/cd/MIXED/TWO"
realtime: .asciz "/cd/MIXED/REALTIME"
behind: .asciz  "/cd/LOAD/BEHIND"
form2:  .asciz  "/cd/LOAD/FORM2"
large:  .asciz  "/cd/LOAD/LARGE"
name:   .asciz  "files"
        .balign 2
end:
