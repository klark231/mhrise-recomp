// Slow path of the busy-wait gate (spin.cpp): every 1024th pass through a patched loop's back edge. It's reached from
// the middle of the game's code, so everything can be live: x0..x15, x18, x29, the 128-bit q registers and the flags
// are saved here. x16 (the loop's site) and x17 are the stub's own, which it saves and restores itself, and so is x30.

    .text
    .global nier_spin_slow
    .type nier_spin_slow, %function
nier_spin_slow:
    stp x29, x30, [sp, #-16]!
    mov x29, sp
    sub sp, sp, #688
    str x0, [sp, #672]
    stp x1, x2, [sp, #0]
    stp x3, x4, [sp, #16]
    stp x5, x6, [sp, #32]
    stp x7, x8, [sp, #48]
    stp x9, x10, [sp, #64]
    stp x11, x12, [sp, #80]
    stp x13, x14, [sp, #96]
    stp x15, x17, [sp, #112]
    str x18, [sp, #128]
    mrs x1, nzcv
    mrs x2, fpsr
    mrs x3, fpcr
    stp x1, x2, [sp, #136]
    str x3, [sp, #152]
    stp q0, q1, [sp, #160]
    stp q2, q3, [sp, #192]
    stp q4, q5, [sp, #224]
    stp q6, q7, [sp, #256]
    stp q8, q9, [sp, #288]
    stp q10, q11, [sp, #320]
    stp q12, q13, [sp, #352]
    stp q14, q15, [sp, #384]
    stp q16, q17, [sp, #416]
    stp q18, q19, [sp, #448]
    stp q20, q21, [sp, #480]
    stp q22, q23, [sp, #512]
    stp q24, q25, [sp, #544]
    stp q26, q27, [sp, #576]
    stp q28, q29, [sp, #608]
    stp q30, q31, [sp, #640]
    mov x0, x16
    bl nier_spin_gate
    ldp q30, q31, [sp, #640]
    ldp q28, q29, [sp, #608]
    ldp q26, q27, [sp, #576]
    ldp q24, q25, [sp, #544]
    ldp q22, q23, [sp, #512]
    ldp q20, q21, [sp, #480]
    ldp q18, q19, [sp, #448]
    ldp q16, q17, [sp, #416]
    ldp q14, q15, [sp, #384]
    ldp q12, q13, [sp, #352]
    ldp q10, q11, [sp, #320]
    ldp q8, q9, [sp, #288]
    ldp q6, q7, [sp, #256]
    ldp q4, q5, [sp, #224]
    ldp q2, q3, [sp, #192]
    ldp q0, q1, [sp, #160]
    ldp x1, x2, [sp, #136]
    ldr x3, [sp, #152]
    msr nzcv, x1
    msr fpsr, x2
    msr fpcr, x3
    ldr x18, [sp, #128]
    ldp x15, x17, [sp, #112]
    ldp x13, x14, [sp, #96]
    ldp x11, x12, [sp, #80]
    ldp x9, x10, [sp, #64]
    ldp x7, x8, [sp, #48]
    ldp x5, x6, [sp, #32]
    ldp x3, x4, [sp, #16]
    ldp x1, x2, [sp, #0]
    ldr x0, [sp, #672]
    add sp, sp, #688
    ldp x29, x30, [sp], #16
    ret
    .size nier_spin_slow, .-nier_spin_slow
