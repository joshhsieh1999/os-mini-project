/*
 * void hal_context_switch(zen_context_t *old_ctx, zen_context_t *new_ctx);
 *
 * Saves callee-saved registers + SP into old_ctx (x0),
 * loads them from new_ctx (x1), then returns into new_ctx's caller.
 *
 * zen_context_t layout (8 bytes per field):
 *   x19=0   x20=8   x21=16  x22=24  x23=32  x24=40
 *   x25=48  x26=56  x27=64  x28=72  x29=80  x30=88
 *   sp=96   d8=104  d9=112  d10=120 d11=128
 *   d12=136 d13=144 d14=152 d15=160
 */

    .text
    .globl hal_context_switch
    .type  hal_context_switch, %function
    .balign 4

hal_context_switch:
    /* Save callee-saved GPRs into old_ctx (x0) */
    stp     x19, x20, [x0, #0]
    stp     x21, x22, [x0, #16]
    stp     x23, x24, [x0, #32]
    stp     x25, x26, [x0, #48]
    stp     x27, x28, [x0, #64]
    stp     x29, x30, [x0, #80]
    mov     x9, sp
    str     x9,       [x0, #96]

    /* Save callee-saved SIMD/FP regs */
    stp     d8,  d9,  [x0, #104]
    stp     d10, d11, [x0, #120]
    stp     d12, d13, [x0, #136]
    stp     d14, d15, [x0, #152]

    /* Load callee-saved GPRs from new_ctx (x1) */
    ldp     x19, x20, [x1, #0]
    ldp     x21, x22, [x1, #16]
    ldp     x23, x24, [x1, #32]
    ldp     x25, x26, [x1, #48]
    ldp     x27, x28, [x1, #64]
    ldp     x29, x30, [x1, #80]
    ldr     x9,       [x1, #96]
    mov     sp, x9

    /* Load callee-saved SIMD/FP regs */
    ldp     d8,  d9,  [x1, #104]
    ldp     d10, d11, [x1, #120]
    ldp     d12, d13, [x1, #136]
    ldp     d14, d15, [x1, #152]

    ret
    .size hal_context_switch, . - hal_context_switch

/*
 * void hal_preempt_resume(uint64_t *regs, uint64_t pc, uint64_t sp);
 *
 * Restores ALL general-purpose registers from a preemption snapshot
 * and jumps to the saved PC. Used to resume a process that was
 * interrupted by SIGALRM.
 *
 * x0 = pointer to regs[31] (x0-x30 values)
 * x1 = saved program counter
 * x2 = saved stack pointer
 *
 * x16/x17 are used as scratch (AAPCS64 IP-scratch, not preserved).
 */
    .globl hal_preempt_resume
    .type  hal_preempt_resume, %function
    .balign 4

hal_preempt_resume:
    mov     x16, x1              /* scratch: target PC */
    mov     x17, x2              /* scratch: target SP */

    /* Load x2-x15 from regs */
    ldp     x2,  x3,  [x0, #16]
    ldp     x4,  x5,  [x0, #32]
    ldp     x6,  x7,  [x0, #48]
    ldp     x8,  x9,  [x0, #64]
    ldp     x10, x11, [x0, #80]
    ldp     x12, x13, [x0, #96]
    ldp     x14, x15, [x0, #112]

    /* Skip x16, x17 (scratch) */

    /* Load x18-x30 */
    ldr     x18,      [x0, #144]
    ldp     x19, x20, [x0, #152]
    ldp     x21, x22, [x0, #168]
    ldp     x23, x24, [x0, #184]
    ldp     x25, x26, [x0, #200]
    ldp     x27, x28, [x0, #216]
    ldp     x29, x30, [x0, #232]

    /* Load x1 (was clobbered by mov to x16) */
    ldr     x1,       [x0, #8]

    /* Load x0 last (it holds our base pointer) */
    ldr     x0,       [x0, #0]

    /* Restore SP and branch to saved PC */
    mov     sp, x17
    br      x16

    .size hal_preempt_resume, . - hal_preempt_resume
