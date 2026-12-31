    .text
    .p2align 2
    .global MiuiHomeHyosIslandSpringHook
    .hidden MiuiHomeHyosIslandSpringHook
    .type MiuiHomeHyosIslandSpringHook, %function

    // Compressed pointers in the verified arm64 Dart snapshot family.
    .macro object dst, src, offset
    ldur w\dst, [x\src, #\offset]
    tbz w\dst, #0, .Lunlock
    cmp w\dst, w22
    b.eq .Lunlock
    add x\dst, x\dst, x28, lsl #32
    .endm
    .macro check_class reg, cid
    ldur w17, [x\reg, #-1]
    lsr w17, w17, #12
    cmp w17, #\cid
    b.ne .Lunlock
    .endm
    .macro start_box reg, slot
    object 12, 1, \slot
    check_class 12, 67 // record
    object \reg, 12, 19
    check_class \reg, 62 // double
    .endm

    // Only the broadcast writer can publish Bound, under the pose lock.
    // A superseding handoff can retire either phase without taking it.
    .macro advance from, to
    isb
    mrs x12, cntvct_el0
    ldr x17, [x5, #64]
    cmp x12, x17
    b.hs .Lunlock
    add x12, x5, #4
    ldaxr w17, [x12]
    cmp w17, #\from
    b.ne .Labort
    mov w17, #\to
    stlxr w7, w17, [x12]
    cbnz w7, .Lunlock
    .endm

    .global MiuiHomeHyosIslandStartHook
    .hidden MiuiHomeHyosIslandStartHook
    .type MiuiHomeHyosIslandStartHook, %function

// Every startToTargetRect passes this join, including warm starts that
// bypass cache sync. Disarm an interrupted invocation even on contention.
// Replay the displaced loads. The native cache update is left untouched.
MiuiHomeHyosIslandStartHook:
    bti c
    adrp x16, g_island_pose
    add x16, x16, :lo12:g_island_pose
    add x16, x16, #56
    stlr xzr, [x16]
    ldur x8, [x29, #-8]
    ldur x0, [x29, #-0x28]
    ldur x4, [x29, #-0x30]
    ldur w9, [x8, #7]
    adrp x16, g_island_site
    add x16, x16, :lo12:g_island_site
    ldr x16, [x16, #24]
    b .Lenter
    .size MiuiHomeHyosIslandStartHook, .-MiuiHomeHyosIslandStartHook

// The caller is building a private spring bundle. Validate it and the
// current cache before updating either on this mutator.
MiuiHomeHyosIslandSpringHook:
    bti c
    ldur x0, [x29, #-0x38]
    ldur w4, [x0, #0x13]
    add x4, x4, x28, lsl #32
    stur x4, [x29, #-0x60]
    adrp x16, g_island_site
    ldr x16, [x16, :lo12:g_island_site]
.Lenter:
    sub sp, sp, #0xb0
    str x16, [sp, #160]
    stp x5, x6, [sp]
    stp x7, x8, [sp, #16]
    stp x9, x10, [sp, #32]
    stp x11, x12, [sp, #48]
    stp x13, x17, [sp, #64]
    mrs x17, nzcv
    mrs x16, fpsr
    stp x17, x16, [sp, #80]
    stp q0, q1, [sp, #96]
    stp q2, q3, [sp, #128]
    adrp x5, g_island_pose
    add x5, x5, :lo12:g_island_pose
    // Never wait on the mutator thread. The writer uses the same lock.
    ldaxr w6, [x5]
    cbnz w6, .Lbusy
    mov w6, #1
    stxr w7, w6, [x5]
    cbnz w7, .Ldone
    ldr w6, [x5, #4]
    cbz w6, .Lunlock
    ldr w6, [x5, #20]
    adrp x7, g_dart_state_owner_epoch
    add x7, x7, :lo12:g_dart_state_owner_epoch
    ldar x7, [x7]
    ldr x8, [x5, #8]
    cmp x7, x8
    b.ne .Lunlock
    adrp x7, g_island_site
    add x7, x7, :lo12:g_island_site
    ldp x8, x9, [x7, #8]
    ldr x8, [x27, x8]
    ldr x10, [x7, #24]
    ldr x11, [sp, #160]
    cmp x10, x11
    b.ne .Lbuilder
    ldr w10, [x5, #4]
    cmp w10, #1 // Bound
    b.ne .Lunlock
    ldur w10, [x4, #0x13]
    mov w13, #1
    cmp w10, w8 // CLOSE_TO_ELEMENT
    b.eq 1f
    ldr x12, [x7, #48]
    cbz x12, .Lunlock
    ldr x12, [x27, x12]
    mov w13, #0
    cmp w10, w12 // CLOSE_TO_HOME (widget / local fallback)
    b.ne .Lunlock
1:
    ldur x10, [x29, #-0x18]
    add x11, x22, #0x30 // no running multiSpring
    cmp w10, w11
    b.ne .Lunlock
    ldur w10, [x0, #0x1f]
    cmp w10, w22
    b.ne .Lunlock
    b .Lmatch

.Lbuilder:
    ldr w10, [x5, #4]
    cmp w10, #2 // Staged
    b.ne .Lunlock
    ldr x10, [x7, #32]
    ldr x11, [x29, #8]
    cmp x10, x11
    b.ne .Lunlock
    ldr x12, [x29]
    add x13, x5, #56
    ldar x10, [x13]
    cbz x10, .Lunlock
    cmp x12, x10
    b.ne .Lunlock
    stlr xzr, [x13] // one attempt, including rejection
    mov w13, #1
    cmp w4, w8 // CLOSE_TO_ELEMENT
    b.eq 2f
    ldr x12, [x7, #48]
    cbz x12, .Lunlock
    ldr x12, [x27, x12]
    mov w13, #0
    cmp w4, w12 // CLOSE_TO_HOME (widget / local fallback)
    b.ne .Lunlock
2:
    ldur x8, [x29, #-0x30]
    ldur w8, [x8, #0x1f]
    cmp w8, w22
    b.ne .Lunlock
.Lmatch:
    ldr x8, [x26, #0x78]
    ldr x8, [x8, x9]
    tbz w8, #0, .Lunlock
    cmp w8, w22
    b.eq .Lunlock
    ldr x10, [x27, #0x40]
    cmp w8, w10
    b.eq .Lunlock
    object 8, 8, 35 // RemoteSurfaceController
    ldur w9, [x8, #0x23]
    // Pair animType with RemoteSurfaceController.isElement:
    // CLOSE_TO_ELEMENT <-> true (null+0x20), CLOSE_TO_HOME <-> false (null+0x30).
    cmp w13, #0
    cset w10, eq
    add w10, w22, w10, lsl #4
    add w10, w10, #0x20
    cmp w9, w10
    b.ne .Lunlock
    object 8, 8, 7 // surfaceHolderParams
    object 8, 8, 15 // observable.value
    ldr x9, [x27, #0x40]
    cmp w8, w9
    b.eq .Lunlock
    // Require the observed single-app growable list. The element is
    // maintained separately. Do not pick an app in a split transition.
    check_class 8, 92
    ldur w9, [x8, #0xb]
    cmp w9, #2
    b.ne .Lunlock
    object 8, 8, 15
    check_class 8, 90
    object 8, 8, 15
    object 8, 8, 7 // holder.target
    ldur x9, [x8, #7]
    ldr w10, [x5, #16]
    cmp x9, x10
    b.ne .Lunlock
    ldur x9, [x8, #0xf]
    cmp x9, x6
    b.ne .Lunlock
    ldr x10, [x7, #24]
    ldr x11, [sp, #160]
    cmp x10, x11
    b.ne .Lspring
    advance 1, 2
    add x12, x5, #56
    stlr x29, [x12]
    b .Lunlock

.Lspring:
    // Reacquire the current isolate's cache, never retain a Dart pointer
    // across a safepoint. Its setter stores width, height, top, left.
    ldr x13, [x26, #0x78]
    ldr x12, [x7, #40]
    ldr x13, [x13, x12]
    tbz w13, #0, .Lunlock
    cmp w13, w22
    b.eq .Lunlock
    ldr x12, [x27, #0x40]
    cmp w13, w12
    b.eq .Lunlock
    check_class 1, 90
    ldur w9, [x1, #0xb]
    cmp w9, #40
    b.ne .Lunlock
    start_box 8, 19
    start_box 9, 27
    start_box 10, 35
    start_box 11, 59
    ldur d0, [x10, #7]
    ldur d1, [x11, #7]
    ldur d2, [x8, #7]
    ldur d3, [x9, #7]
    fadd d2, d2, d2
    fadd d3, d3, d3
    fcmp d2, d0
    b.ne .Lunlock
    fcmp d3, d1
    b.ne .Lunlock
    fcmp d0, #0.0
    b.le .Lunlock
    fcmp d1, #0.0
    b.le .Lunlock
    ldur d2, [x13, #7]
    ldur d3, [x13, #0xf]
    fcmp d2, d0
    b.ne .Lunlock
    fcmp d3, d1
    b.ne .Lunlock
    ldur d2, [x13, #0x17]
    ldur d3, [x13, #0x1f]
    fcmp d2, #0.0
    b.ne .Lunlock
    fcmp d3, #0.0
    b.ne .Lunlock

    // No branches, calls or safepoints between the first and last store.
    advance 2, 3
    ldp d2, d3, [x5, #24]
    fmul d2, d2, d0
    fmul d3, d3, d1
    stur d2, [x8, #7]
    stur d3, [x9, #7]
    ldp d2, d3, [x5, #40]
    fmul d0, d0, d2
    fmul d1, d1, d3
    stur d0, [x10, #7]
    stur d1, [x11, #7]
    stur d0, [x13, #7]
    stur d1, [x13, #0xf]
    fmov d2, #0.5
    ldur d3, [x8, #7]
    fmsub d0, d0, d2, d3
    ldur d3, [x9, #7]
    fmsub d1, d1, d2, d3
    stur d1, [x13, #0x17]
    stur d0, [x13, #0x1f]
    add x17, x22, #0x30
    stur w17, [x0, #0x17]
    b .Lunlock
.Labort:
    clrex
.Lunlock:
    stlr wzr, [x5]
    b .Ldone
.Lbusy:
    clrex
.Ldone:
    ldp q2, q3, [sp, #128]
    ldp q0, q1, [sp, #96]
    ldp x17, x16, [sp, #80]
    msr fpsr, x16
    msr nzcv, x17
    ldp x13, x17, [sp, #64]
    ldp x11, x12, [sp, #48]
    ldp x9, x10, [sp, #32]
    ldp x7, x8, [sp, #16]
    ldp x5, x6, [sp]
    ldr x16, [sp, #160]
    add sp, sp, #0xb0
    br x16
    .size MiuiHomeHyosIslandSpringHook, .-MiuiHomeHyosIslandSpringHook
    .section .note.GNU-stack,"",%progbits
