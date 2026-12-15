/* world switch blob: copied to a page that is mapped at the SAME VA -> SAME PA
 * in both the host and the guest page tables (see gtest.c: vmap()).
 *
 * Layout requirement from the guest kernel patch:
 *   __hosted_entry passes hc_va/hc_pa to early_map_kernel(), which maps
 *   [hc_va, hc_va + 4*PAGE) -> hc_pa and then calls  blr hc_va.
 * So the hostcall entry MUST be page-aligned and at offset 0 of the blob.
 * switch_guest_call is therefore first; switch_host_enter follows.
 *
 * Do not place this blob at a VA that the host table maps elsewhere (for
 * example the module's own .text VA): the state below is written before the
 * switch and read after it, so the two tables must agree on every byte.
 *
 * Discipline borrowed from xnulinux's xnu-ko/world.S:
 *   - x18 is the Linux task's shadow call stack pointer (CONFIG_SHADOW_CALL_STACK
 *     on the host); it must be the host's while host code runs and must not leak
 *     into the guest.  The guest image is built without SCS today, so it starts
 *     at 0.
 *   - TPIDR_EL1 is Linux's per-CPU base.  The guest Linux will point it at its
 *     own per-CPU area, so swap it around every host call as well.
 *   - TPIDR_EL0/TPIDRRO_EL0 are user TLS; saved for the same reason.
 *   - PAC keys are not swapped: this experiment requires the guest image to
 *     have CONFIG_ARM64_PTR_AUTH=n. If that changes, add the 5 key pairs + SCTLR
 *     En bits here (see xnulinux fki_pac_keys).
 *   - SP_EL0 contains current/init_task while EL1 code runs. Swap it before
 *     entering host C, just like TPIDR_EL1; the guest later installs its own.
 *   - The loader owns the physical exception masks while the guest runs.
 *     Host IRQs can preempt guest kernel code and reach the loader through
 *     the guest's forwarding IRQ entry; the loader services the host IRQ
 *     and resumes the guest.
 *
 * Ordering: page-table stores must be visible to the walker (DSB) before the
 * new TTBR is installed.  The shared stub survives that write; invalidate old
 * translations afterwards so the old TTBR cannot refill them in between.
 * VBAR_EL1 must be restored before returning to the host.
 */
	.equ HOST_TTBR,   0
	.equ HOST_VBAR,   8
	.equ HOST_SP,    16
	.equ HOST_DAIF,  24
	.equ GUEST_TTBR, 32
	.equ GUEST_SP,   40
	.equ GUEST_ENTRY, 48
	.equ GUEST_LR,   56
	.equ CALL_ID,    64
	.equ ARG0,       72
	.equ RETVAL,     80
	.equ HANDLER,    88
	.equ EXIT_FLAG,  96
	.equ GUEST_ARG0, 104
	.equ GUEST_ARG1, 112
	.equ GUEST_ARG2, 120
	.equ GUEST_ARG3, 128
	.equ GUEST_ARG4, 136
	.equ GUEST_ARG5, 144
	.equ GUEST_VBAR, 152
	.equ GUEST_ESR, 160
	.equ GUEST_FAR, 168
	.equ HOST_X18,   176
	.equ GUEST_X18,  184
	.equ HOST_TLS0,  192
	.equ GUEST_TLS0, 200
	.equ HOST_TLSR0, 208
	.equ GUEST_TLSR0, 216
	.equ HOST_TPIDR1, 224
	.equ GUEST_TPIDR1, 232
	.equ GUEST_ELR,   240
	.equ EXIT_REASON, 248
	.equ HOST_SP_EL0, 256
	.equ GUEST_SP_EL0, 264
	.equ GUEST_VBAR_SAVE, 272
	/* Extra argument slots for the appended call ids.  Legacy id 2 keeps
	 * its payload in GUEST_ESR/FAR/ELR above, untouched. */
	.equ ARG1,        280
	.equ ARG2,        288
	/* Starts at a private empty root, preserved across A1 in x21. */
	.equ GUEST_TTBR0, 296
	/* Non-zero while a host-side probe runs through switch_guest_call.
	 * A probe is not a guest call: it must not capture the host SP into
	 * GUEST_SP, or the loader's chosen guest stack is lost before entry. */
	.equ IN_PROBE,     304

	.equ HOST_TTBR0, 312
	.equ HOST_CPACR_EL1, 320
	.equ GUEST_CPACR_EL1, 328
	.equ HOST_ELR_EL1, 336
	.equ GUEST_ELR_EL1, 344
	.equ HOST_SPSR_EL1, 352
	.equ GUEST_SPSR_EL1, 360
	.equ HOST_ESR_EL1, 368
	.equ GUEST_ESR_EL1, 376
	.equ HOST_FAR_EL1, 384
	.equ GUEST_FAR_EL1, 392
	.equ HOST_MDSCR_EL1, 400
	.equ GUEST_MDSCR_EL1, 408

	.equ HOST_TCR_EL1, 416
	.equ GUEST_TCR_EL1, 424
	.equ HOST_SCTLR_EL1, 432
	.equ GUEST_SCTLR_EL1, 440
	.equ HOST_MAIR_EL1, 448
	.equ GUEST_MAIR_EL1, 456
	.equ GUEST_IRQ_ENABLE, 464
	.equ HOSTED_CALL_HOST_IRQ, 27

	/* x19-x30: six pairs; keep the host stack 16-byte aligned. */
	.equ HOST_FRAME_SIZE, 96

	.section .text
	.global switch_blob_start
	.global switch_blob_end
	.global switch_sdata
	.global switch_host_enter
	.global switch_guest_call

	/* x9 points at the shared save area. x10 and x11 are scratch.
	 * TCR, SCTLR and MAIR start compatible. Avoid redundant writes. Preserve exception state even
	 * over host IRQs taken during a sleeping IDLE or YIELD call. */
	.macro save_el1 world
	mrs	x10, ttbr0_el1
	str	x10, [x9, #\world\()_TTBR0]
	mrs	x10, cpacr_el1
	str	x10, [x9, #\world\()_CPACR_EL1]
	mrs	x10, elr_el1
	str	x10, [x9, #\world\()_ELR_EL1]
	mrs	x10, spsr_el1
	str	x10, [x9, #\world\()_SPSR_EL1]
	mrs	x10, esr_el1
	str	x10, [x9, #\world\()_ESR_EL1]
	mrs	x10, far_el1
	str	x10, [x9, #\world\()_FAR_EL1]
	mrs	x10, mdscr_el1
	str	x10, [x9, #\world\()_MDSCR_EL1]
	mrs	x10, tcr_el1
	str	x10, [x9, #\world\()_TCR_EL1]
	mrs	x10, sctlr_el1
	str	x10, [x9, #\world\()_SCTLR_EL1]
	mrs	x10, mair_el1
	str	x10, [x9, #\world\()_MAIR_EL1]
	.endm

	.macro load_el1 world
	ldr	x10, [x9, #\world\()_TTBR0]
	msr	ttbr0_el1, x10
	ldr	x10, [x9, #\world\()_CPACR_EL1]
	msr	cpacr_el1, x10
	ldr	x10, [x9, #\world\()_ELR_EL1]
	msr	elr_el1, x10
	ldr	x10, [x9, #\world\()_SPSR_EL1]
	msr	spsr_el1, x10
	ldr	x10, [x9, #\world\()_ESR_EL1]
	msr	esr_el1, x10
	ldr	x10, [x9, #\world\()_FAR_EL1]
	msr	far_el1, x10
	ldr	x10, [x9, #\world\()_MDSCR_EL1]
	msr	mdscr_el1, x10
	ldr	x10, [x9, #\world\()_TCR_EL1]
	mrs	x11, tcr_el1
	cmp	x11, x10
	b.eq	9f
	msr	tcr_el1, x10
9:
	ldr	x10, [x9, #\world\()_SCTLR_EL1]
	mrs	x11, sctlr_el1
	cmp	x11, x10
	b.eq	9f
	msr	sctlr_el1, x10
9:
	ldr	x10, [x9, #\world\()_MAIR_EL1]
	mrs	x11, mair_el1
	cmp	x11, x10
	b.eq	9f
	msr	mair_el1, x10
9:
	.endm

switch_blob_start:
/* callable from the guest kernel at hc_va: x0 = call id, x1 = argument */
switch_guest_call:
	msr	daifset, #0xf
	adr	x9, switch_sdata
	str	x30, [x9, #GUEST_LR]
	str	x0, [x9, #CALL_ID]
	str	x1, [x9, #ARG0]
	str	x2, [x9, #ARG1]
	str	x3, [x9, #ARG2]
	/* legacy id 2 (fault) also reads these as esr/far/elr */
	str	x2, [x9, #GUEST_ESR]
	str	x3, [x9, #GUEST_FAR]
	str	x4, [x9, #GUEST_ELR]
	/* Only a real guest call owns the stack.  The A1/A2 probes below also
	 * enter here from host context; capturing the host SP for them would
	 * overwrite the guest stack the loader picked (sd->guest_sp) and hand
	 * the guest a pointer into the host stack.  An exception in the window
	 * before the guest installs its own SP then spills pt_regs onto host
	 * memory. */
	ldr	x10, [x9, #IN_PROBE]
	cbnz	x10, 1f
	mov	x10, sp
	str	x10, [x9, #GUEST_SP]
1:
	/* the guest's platform/TLS state must not leak into host code */
	str	x18, [x9, #GUEST_X18]
	mrs	x10, tpidr_el0
	str	x10, [x9, #GUEST_TLS0]
	mrs	x10, tpidrro_el0
	str	x10, [x9, #GUEST_TLSR0]
	mrs	x10, tpidr_el1
	str	x10, [x9, #GUEST_TPIDR1]
	mrs	x10, sp_el0
	str	x10, [x9, #GUEST_SP_EL0]
	save_el1 GUEST
	/* save the guest's current table; it may be swapper_pg_dir by now */
	mrs	x10, ttbr1_el1
	str	x10, [x9, #GUEST_TTBR]
	/* host handler runs with the host's vectors; keep the entry VBAR
	 * (set by the loader) separate from the guest's current one */
	mrs	x10, vbar_el1
	str	x10, [x9, #GUEST_VBAR_SAVE]
	ldr	x10, [x9, #HOST_VBAR]
	msr	vbar_el1, x10
	isb
	dsb	sy
	load_el1 HOST
	ldr	x10, [x9, #HOST_TTBR]
	msr	ttbr1_el1, x10
	isb
	tlbi	vmalle1
	dsb	sy
	isb
	/* restore the host's platform/TLS state before calling C */
	ldr	x18, [x9, #HOST_X18]
	ldr	x10, [x9, #HOST_TLS0]
	msr	tpidr_el0, x10
	ldr	x10, [x9, #HOST_TLSR0]
	msr	tpidrro_el0, x10
	ldr	x10, [x9, #HOST_TPIDR1]
	msr	tpidr_el1, x10
	ldr	x10, [x9, #HOST_SP_EL0]
	msr	sp_el0, x10
	ldr	x10, [x9, #HOST_SP]
	mov	sp, x10
	/* Enter the host handler with the host's original IRQ state. */
	ldr	x10, [x9, #HOST_DAIF]
	msr	daif, x10
	ldr	x10, [x9, #HANDLER]
	mov	x0, x9
	blr	x10
	msr	daifset, #0xf
	adr	x9, switch_sdata
	ldr	x10, [x9, #EXIT_FLAG]
	cbnz	x10, 2f
	/* back to the guest: its TTBR, vectors, platform/TLS state and SP */
	/* A sleeping worker may now borrow a different mm or ASID. */
	save_el1 HOST
	mrs	x10, ttbr1_el1
	str	x10, [x9, #HOST_TTBR]
	dsb	sy
	load_el1 GUEST
	ldr	x10, [x9, #GUEST_TTBR]
	msr	ttbr1_el1, x10
	isb
	tlbi	vmalle1
	dsb	sy
	isb
	ldr	x10, [x9, #GUEST_VBAR_SAVE]
	msr	vbar_el1, x10
	ldr	x10, [x9, #GUEST_TPIDR1]
	msr	tpidr_el1, x10
	ldr	x10, [x9, #GUEST_SP_EL0]
	msr	sp_el0, x10
	ldr	x10, [x9, #GUEST_TLS0]
	msr	tpidr_el0, x10
	ldr	x10, [x9, #GUEST_TLSR0]
	msr	tpidrro_el0, x10
	ldr	x18, [x9, #GUEST_X18]
	ldr	x10, [x9, #GUEST_SP]
	mov	sp, x10
	ldr	x0, [x9, #RETVAL]
	ldr	x30, [x9, #GUEST_LR]
	ldr	x10, [x9, #GUEST_IRQ_ENABLE]
	cbz	x10, .Lhosted_guest_call_keep_masked
	ldr	x10, [x9, #IN_PROBE]
	cbnz	x10, .Lhosted_guest_call_keep_masked
	ldr	x10, [x9, #CALL_ID]
	cmp	x10, #HOSTED_CALL_HOST_IRQ
	b.eq	.Lhosted_guest_call_keep_masked
	msr	daifclr, #2
.Lhosted_guest_call_keep_masked:
	dsb	sy
	isb
	ret
2:
	/* back in the host world: host vectors, host platform/TLS, DAIF */
	ldr	x10, [x9, #HOST_VBAR]
	msr	vbar_el1, x10
	ldr	x18, [x9, #HOST_X18]
	ldr	x10, [x9, #HOST_TLS0]
	msr	tpidr_el0, x10
	ldr	x10, [x9, #HOST_TLSR0]
	msr	tpidrro_el0, x10
	ldr	x10, [x9, #HOST_TPIDR1]
	msr	tpidr_el1, x10
	ldr	x10, [x9, #HOST_SP_EL0]
	msr	sp_el0, x10
	ldr	x10, [x9, #HOST_DAIF]
	/* Restore the full caller frame before unmasking host interrupts. */
	ldp	x19, x20, [sp, #16]
	ldp	x21, x22, [sp, #32]
	ldp	x23, x24, [sp, #48]
	ldp	x25, x26, [sp, #64]
	ldp	x27, x28, [sp, #80]
	ldp	x29, x30, [sp], #HOST_FRAME_SIZE
	msr	daif, x10
	isb
	ret

/* entered once by the loader: x0 = guest TTBR, x1 = guest entry */
switch_host_enter:
	/* guest entry is not an AAPCS64 callee: it may replace all x19-x28. */
	stp	x29, x30, [sp, #-HOST_FRAME_SIZE]!
	stp	x19, x20, [sp, #16]
	stp	x21, x22, [sp, #32]
	stp	x23, x24, [sp, #48]
	stp	x25, x26, [sp, #64]
	stp	x27, x28, [sp, #80]
	adr	x9, switch_sdata
	mrs	x10, daif
	msr	daifset, #0xf
	str	x10, [x9, #HOST_DAIF]
	save_el1 HOST
	mrs	x10, ttbr1_el1
	str	x10, [x9, #HOST_TTBR]
	mrs	x10, vbar_el1
	str	x10, [x9, #HOST_VBAR]
	mov	x10, sp
	str	x10, [x9, #HOST_SP]
	/* host platform/TLS state for the handler; the guest may own these */
	str	x18, [x9, #HOST_X18]
	mrs	x10, tpidr_el0
	str	x10, [x9, #HOST_TLS0]
	mrs	x10, tpidrro_el0
	str	x10, [x9, #HOST_TLSR0]
	mrs	x10, tpidr_el1
	str	x10, [x9, #HOST_TPIDR1]
	mrs	x10, sp_el0
	str	x10, [x9, #HOST_SP_EL0]
	ldr	x21, [x9, #GUEST_TTBR0]
	/* probe A1: host world, about to switch.  Preserve the arguments in
	 * callee-saved registers across the call, because the handler may
	 * clobber x0-x4. */
	mov	x19, x0
	mov	x20, x1
	mov	x0, #0
	mov	x1, #0xA1
	mov	x2, xzr
	mov	x3, xzr
	mov	x4, xzr
	mov	x10, #1
	str	x10, [x9, #IN_PROBE]
	adr	x10, switch_guest_call
	blr	x10
	adr	x9, switch_sdata
	str	xzr, [x9, #IN_PROBE]
	mov	x0, x19
	mov	x1, x20
	str	x0, [x9, #GUEST_TTBR]
	str	x1, [x9, #GUEST_ENTRY]
	ldr	x10, [x9, #GUEST_SP]
	dsb	sy
	msr	ttbr0_el1, x21
	msr	ttbr1_el1, x0
	isb
	tlbi	vmalle1
	dsb	sy
	isb
	mov	sp, x10
	/* The guest sets up its own current, per-CPU base and TLS later. */
	mov	x18, xzr
	msr	sp_el0, xzr
	msr	tpidr_el0, xzr
	msr	tpidrro_el0, xzr
	msr	tpidr_el1, xzr
	/* No guest FP/SIMD ownership, single-step or debug monitors. */
	msr	cpacr_el1, xzr
	msr	mdscr_el1, xzr
	ldr	x10, [x9, #GUEST_VBAR]
	msr	vbar_el1, x10
	/* probe A2: the guest table and the shared stub are live.  It clobbers
	 * x0-x4, so reload the guest arguments afterwards. */
	mov	x0, #0
	mov	x1, #0xA2
	mov	x2, xzr
	mov	x3, xzr
	mov	x4, xzr
	mov	x10, #1
	str	x10, [x9, #IN_PROBE]
	adr	x10, switch_guest_call
	blr	x10
	adr	x9, switch_sdata
	str	xzr, [x9, #IN_PROBE]
	/* probe A2 clobbers x0-x4 and x9, and the guest is already running on
	 * its own tables here, so reload everything from the shared page. */
	ldr	x5, [x9, #GUEST_ARG5]
	ldr	x4, [x9, #GUEST_ARG4]
	ldr	x3, [x9, #GUEST_ARG3]
	ldr	x2, [x9, #GUEST_ARG2]
	ldr	x1, [x9, #GUEST_ARG1]
	ldr	x0, [x9, #GUEST_ARG0]
	ldr	x10, [x9, #GUEST_VBAR]
	msr	vbar_el1, x10
	ldr	x10, [x9, #GUEST_IRQ_ENABLE]
	cbz	x10, .Lhosted_guest_irq_masked
	msr	daifclr, #2
.Lhosted_guest_irq_masked:
	ldr	x10, [x9, #GUEST_ENTRY]
	dsb	sy
	isb
	br	x10

	.align 3
switch_sdata:
	.space 472
switch_blob_end:
