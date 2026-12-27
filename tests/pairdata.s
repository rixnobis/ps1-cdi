| Behind pair.s: a module that is only data.
        .text
module: .word   0x4afc,1
        .long   0,0,name - module
        .word   0x0555,0x0400,0x8001,1
        .space  0x16
        .word   0
        .long   data - module,0
data:   .long   0x12345678
name:   .asciz  "pair_data"
