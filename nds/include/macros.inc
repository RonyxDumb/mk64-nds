@ ARM version of include/macros.inc
.macro glabel label
    .global \label
    .balign 4
    \label:
.endm
