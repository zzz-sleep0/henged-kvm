// Guest entry trampoline. x19 is reserved as the pointer to the guest-visible
// private-state ledger (the prototype's "virtual hardware state"); callers
// save the host's x19 before entering guest code.
//   long call_guest(void *fn, void *ledger)
//   long call_guest2(void *fn, struct guest_ctx *ctx)   // ctx->ledger at +0
.text
.global call_guest
.type call_guest, %function
call_guest:
    stp x19, x30, [sp, #-16]!
    mov x19, x1
    blr x0
    ldp x19, x30, [sp], #16
    ret
.size call_guest, .-call_guest

.global call_guest2
.type call_guest2, %function
call_guest2:
    stp x19, x30, [sp, #-16]!
    ldr x19, [x1]
    blr x0
    ldp x19, x30, [sp], #16
    ret
.size call_guest2, .-call_guest2
