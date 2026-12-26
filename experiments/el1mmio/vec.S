/* Minimal EL1 vector table + sync handler for the sparse-henge EL1 lab.
 * EL1h sync is at offset 0x200. Only that entry does real work; the rest
 * return via ERET (the experiment masks interrupts while the table is live).
 */
.text
.balign 2048
.global sh_vectors
sh_vectors:
    .rept 4
    .align 7
    b sh_unexp        /* EL1t sync/irq/fiq/error */
    .endr
    .align 7
    b sh_el1h_sync    /* EL1h sync  (0x200) */
    .align 7
    b sh_unexp        /* EL1h irq */
    .align 7
    b sh_unexp        /* EL1h fiq */
    .align 7
    b sh_unexp        /* EL1h error */
    .rept 8
    .align 7
    b sh_unexp        /* EL0 entries: not used in this lab */
    .endr

sh_unexp:
    eret

/* Save enough of pt_regs for the C handler: regs[0..30], pc, pstate. */
sh_el1h_sync:
    sub sp, sp, #288
    stp x0, x1, [sp, #0]
    stp x2, x3, [sp, #16]
    stp x4, x5, [sp, #32]
    stp x6, x7, [sp, #48]
    stp x8, x9, [sp, #64]
    stp x10, x11, [sp, #80]
    stp x12, x13, [sp, #96]
    stp x14, x15, [sp, #112]
    stp x16, x17, [sp, #128]
    stp x18, x19, [sp, #144]
    stp x20, x21, [sp, #160]
    stp x22, x23, [sp, #176]
    stp x24, x25, [sp, #192]
    stp x26, x27, [sp, #208]
    stp x28, x29, [sp, #224]
    str x30, [sp, #240]
    mrs x9, elr_el1
    mrs x10, spsr_el1
    str x9, [sp, #256]
    str x10, [sp, #264]

    mov x0, sp
    mrs x1, esr_el1
    mrs x2, far_el1
    bl sh_sync_c

    ldr x9, [sp, #256]
    ldr x10, [sp, #264]
    msr elr_el1, x9
    msr spsr_el1, x10
    isb

    ldp x0, x1, [sp, #0]
    ldp x2, x3, [sp, #16]
    ldp x4, x5, [sp, #32]
    ldp x6, x7, [sp, #48]
    ldp x8, x9, [sp, #64]
    ldp x10, x11, [sp, #80]
    ldp x12, x13, [sp, #96]
    ldp x14, x15, [sp, #112]
    ldp x16, x17, [sp, #128]
    ldp x18, x19, [sp, #144]
    ldp x20, x21, [sp, #160]
    ldp x22, x23, [sp, #176]
    ldp x24, x25, [sp, #192]
    ldp x26, x27, [sp, #208]
    ldp x28, x29, [sp, #224]
    ldr x30, [sp, #240]
    add sp, sp, #288
    eret

.global sh_call_asm
.type sh_call_asm, %function
sh_call_asm:
    /* x1 = ledger; guest code uses x18 as ledger base (platform register). */
    stp x18, x30, [sp, #-16]!
    mov x18, x1
    blr x0
    ldp x18, x30, [sp], #16
    ret
.size sh_call_asm, .-sh_call_asm

.global sh_call_asm3
.type sh_call_asm3, %function
sh_call_asm3:
    /* x0 = fn, x1 = ledger, x2 = guest context pointer (guest x5 = ctx) */
    stp x18, x30, [sp, #-16]!
    mov x18, x1
    mov x5, x2
    blr x0
    ldp x18, x30, [sp], #16
    ret
.size sh_call_asm3, .-sh_call_asm3
