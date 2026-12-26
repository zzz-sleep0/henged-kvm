/* Bypass KCFI for the prototype's raw calls into the trapped page / target. */
.text
.global ghost_call_asm
.type ghost_call_asm, %function
ghost_call_asm:
    stp x29, x30, [sp, #-16]!
    mov x29, sp
    blr x0
    ldp x29, x30, [sp], #16
    ret
.size ghost_call_asm, .-ghost_call_asm

.global ghost_target_asm
.type ghost_target_asm, %function
ghost_target_asm:
    movz x0, #12345
    ret
.size ghost_target_asm, .-ghost_target_asm
