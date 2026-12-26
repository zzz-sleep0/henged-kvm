/* EL1 vector table + guest entry/exit for the sparse-henge KVM prototype.
 * EL1h sync at 0x200 traps into sh_el1h_sync which switches to the host
 * stack saved by sh_enter_guest, stores a pt_regs frame, calls sh_sync_c,
 * then either resumes the guest (0) or returns to the host (1).
 */
.text
.balign 2048
.global sh_vectors
sh_vectors:
    .rept 4
    .align 7
    b sh_unexp
    .endr
    .align 7
    b sh_el1h_sync
    .align 7
    b sh_unexp
    .align 7
    b sh_unexp
    .align 7
    b sh_unexp
    .rept 8
    .align 7
    b sh_unexp
    .endr

sh_unexp:
    b sh_exit_to_host

.section .bss
.align 3
.global kvm_host_sp
.global kvm_host_tpidr0
.global kvm_host_tpidrro
kvm_host_sp:      .quad 0
kvm_host_tpidr0:  .quad 0
kvm_host_tpidrro: .quad 0
kvm_tmp_sp:       .quad 0
kvm_tmp_x9:       .quad 0

.text
/* long sh_enter_guest(struct pt_regs *frame, void *ledger)
 * frame: x0..x30 at 0..240, sp at 248, pc at 256, pstate at 264.
 * Returns 1 when the guest exits to the host. */
.global sh_enter_guest
sh_enter_guest:
    stp x18, x19, [sp, #-16]!
    stp x20, x21, [sp, #-16]!
    stp x22, x23, [sp, #-16]!
    stp x24, x25, [sp, #-16]!
    stp x26, x27, [sp, #-16]!
    stp x28, x29, [sp, #-16]!
    stp x30, xzr, [sp, #-16]!
    adrp x9, kvm_host_sp
    add x9, x9, :lo12:kvm_host_sp
    mov x10, sp
    str x10, [x9]
    mrs x10, tpidr_el0
    str x10, [x9, #8]
    mrs x10, tpidrro_el0
    str x10, [x9, #16]

    /* x0 = frame, x1 = ledger */
    mov x18, x1
    ldr x9, [x0, #256]    /* pc */
    ldr x10, [x0, #264]   /* pstate */
    msr elr_el1, x9
    msr spsr_el1, x10
    ldr x9, [x0, #248]    /* sp */
    mov sp, x9
    ldr x1, [x0, #8]
    ldr x2, [x0, #16]
    ldr x3, [x0, #24]
    ldr x4, [x0, #32]
    ldr x5, [x0, #40]
    ldr x6, [x0, #48]
    ldr x7, [x0, #56]
    ldr x8, [x0, #64]
    ldr x9, [x0, #72]
    ldr x10, [x0, #80]
    ldr x11, [x0, #88]
    ldr x12, [x0, #96]
    ldr x13, [x0, #104]
    ldr x14, [x0, #112]
    ldr x15, [x0, #120]
    ldr x16, [x0, #128]
    ldr x17, [x0, #136]
    ldr x19, [x0, #152]
    ldr x20, [x0, #160]
    ldr x21, [x0, #168]
    ldr x22, [x0, #176]
    ldr x23, [x0, #184]
    ldr x24, [x0, #192]
    ldr x25, [x0, #200]
    ldr x26, [x0, #208]
    ldr x27, [x0, #216]
    ldr x28, [x0, #224]
    ldr x29, [x0, #232]
    ldr x30, [x0, #240]
    ldr x0, [x0, #0]
    isb
    eret

/* Guest synchronous exception. Guest stack is live. Save guest x9/x10 in
 * TPIDR, move guest sp to x9, switch to host stack, build pt_regs frame. */
sh_el1h_sync:
    msr tpidr_el0, x9
    msr tpidrro_el0, x10
    mov x9, sp                 /* guest sp */
    adrp x10, kvm_host_sp
    add x10, x10, :lo12:kvm_host_sp
    ldr x10, [x10]
    mov sp, x10
    sub sp, sp, #288           /* pt_regs frame */
    stp x0, x1, [sp, #0]
    stp x2, x3, [sp, #16]
    stp x4, x5, [sp, #32]
    stp x6, x7, [sp, #48]
    str x8, [sp, #64]
    str x9, [sp, #248]         /* guest sp */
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
    mrs x9, tpidr_el0
    str x9, [sp, #72]          /* guest x9 */
    mrs x9, tpidrro_el0
    str x9, [sp, #80]          /* guest x10 */
    mrs x9, elr_el1
    mrs x10, spsr_el1
    str x9, [sp, #256]         /* pc */
    str x10, [sp, #264]        /* pstate */

    mov x0, sp
    mrs x1, esr_el1
    mrs x2, far_el1
    bl sh_sync_c
    cbnz x0, sh_exit_to_host

    /* resume guest from frame at sp */
    ldr x9, [sp, #256]
    msr elr_el1, x9
    ldr x9, [sp, #264]
    msr spsr_el1, x9
    ldr x9, [sp, #248]
    adrp x10, kvm_tmp_sp
    add x10, x10, :lo12:kvm_tmp_sp
    str x9, [x10]
    ldr x9, [sp, #72]
    adrp x10, kvm_tmp_x9
    add x10, x10, :lo12:kvm_tmp_x9
    str x9, [x10]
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
    adrp x9, kvm_tmp_sp
    add x9, x9, :lo12:kvm_tmp_sp
    ldr x9, [x9]
    mov sp, x9
    adrp x9, kvm_tmp_x9
    add x9, x9, :lo12:kvm_tmp_x9
    ldr x9, [x9]
    isb
    eret

/* Exit to host: restore host stack, host TPIDR regs, callee-saved regs,
 * return 1 in x0 from sh_enter_guest. */
sh_exit_to_host:
    adrp x9, kvm_host_sp
    add x9, x9, :lo12:kvm_host_sp
    ldr x10, [x9]
    mov sp, x10
    ldr x10, [x9, #8]
    msr tpidr_el0, x10
    ldr x10, [x9, #16]
    msr tpidrro_el0, x10
    ldp x30, xzr, [sp], #16
    ldp x28, x29, [sp], #16
    ldp x26, x27, [sp], #16
    ldp x24, x25, [sp], #16
    ldp x22, x23, [sp], #16
    ldp x20, x21, [sp], #16
    ldp x18, x19, [sp], #16
    mov x0, #1
    ret

.global sh_call_asm
.type sh_call_asm, %function
sh_call_asm:
    stp x18, x30, [sp, #-16]!
    mov x18, x1
    blr x0
    ldp x18, x30, [sp], #16
    ret
.size sh_call_asm, .-sh_call_asm

.global sh_call_asm3
.type sh_call_asm3, %function
sh_call_asm3:
    stp x18, x30, [sp, #-16]!
    mov x18, x1
    mov x5, x2
    blr x0
    ldp x18, x30, [sp], #16
    ret
.size sh_call_asm3, .-sh_call_asm3
