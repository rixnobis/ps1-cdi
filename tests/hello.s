| Prints a line on the terminal and ends: the smallest OS-9/68000 program.
| tools/mkmodule.py fills in the parity, the size and the CRC.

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
        .long   16                      | data
        .long   256                     | stack
        .long   0                       | no initialized data
        .long   0

start:  moveq   #1,%d0                  | standard output
        moveq   #textend - text,%d1
        lea     (text,%pc),%a0
        trap    #0
        .word   0x8c                    | I$WritLn
        moveq   #0,%d1
        trap    #0
        .word   0x06                    | F$Exit

text:   .ascii  "Hello from a CD-i program\r"
textend:
name:   .asciz  "hello"
