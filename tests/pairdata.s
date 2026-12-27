| Behind pair.s: a module that is only data. There are others of the same name, one of the same
| revision and one of a higher one.
        .ifndef REVISION
        .equ    REVISION, 1
        .equ    CONTENTS, 0x12345678
        .endif
        .text
module: .word   0x4afc,1
        .long   0,0,name - module
        .word   0x0555,0x0400,0x8000 + REVISION,1
        .space  0x16
        .word   0
        .long   data - module,0
data:   .long   CONTENTS
name:   .asciz  "pair_data"
