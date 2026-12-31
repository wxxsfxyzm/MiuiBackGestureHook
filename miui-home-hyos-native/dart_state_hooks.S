    .text

    // These hooks replace exact four-instruction Dart return epilogues after
    // Xiaomi has published its state. They never call a Dart trampoline or a
    // C/C++ function. The observer preserves all live registers and NZCV,
    // performs only atomic memory operations plus a raw eventfd write, then
    // emulates the displaced epilogue and returns to the original caller.
    .equ DART_EPILOGUE_SCRATCH_SIZE, 0x60

    .macro save_epilogue_scratch
    sub sp, sp, #DART_EPILOGUE_SCRATCH_SIZE
    stp x0, x1, [sp, #0x00]
    stp x2, x8, [sp, #0x10]
    stp x12, x13, [sp, #0x20]
    stp x14, x15, [sp, #0x30]
    stp x16, x17, [sp, #0x40]
    mrs x17, nzcv
    str x17, [sp, #0x50]
    .endm

    .macro restore_epilogue_scratch
    ldr x17, [sp, #0x50]
    msr nzcv, x17
    ldp x0, x1, [sp, #0x00]
    ldp x2, x8, [sp, #0x10]
    ldp x12, x13, [sp, #0x20]
    ldp x14, x15, [sp, #0x30]
    ldp x16, x17, [sp, #0x40]
    add sp, sp, #DART_EPILOGUE_SCRATCH_SIZE
    .endm

    .macro mark_dart_state_pending mask
    adrp x16, g_dart_state_publish_pending
    add x16, x16, :lo12:g_dart_state_publish_pending
.Lpending_retry\@:
    ldxr w17, [x16]
    orr w17, w17, #\mask
    stlxr w12, w17, [x16]
    cbnz w12, .Lpending_retry\@
    .endm

    .macro wake_dart_state_publisher
    mov x17, #1
    str x17, [sp, #0x58]
    adrp x16, g_dart_state_publish_event_fd
    add x16, x16, :lo12:g_dart_state_publish_event_fd
    ldar w0, [x16]
    tbnz w0, #31, .Lwake_done\@
    add x1, sp, #0x58
    mov x2, #8
    mov x8, #64
    svc #0
.Lwake_done\@:
    .endm

    .macro store_dart_observation symbol, value, unchanged
    adrp x16, g_dart_state_owner_epoch
    add x16, x16, :lo12:g_dart_state_owner_epoch
    ldar x13, [x16]
    lsl x17, x13, #2
    orr x17, x17, #\value
    adrp x16, \symbol
    add x16, x16, :lo12:\symbol
.Lobservation_retry\@:
    ldaxr x12, [x16]
    cmp x12, x17
    b.eq .Lobservation_unchanged\@
    lsr x14, x12, #2
    cmp x14, x13
    b.hi .Lobservation_unchanged\@
    stlxr w14, x17, [x16]
    cbnz w14, .Lobservation_retry\@
    b .Lobservation_stored\@
.Lobservation_unchanged\@:
    clrex
    b \unchanged
.Lobservation_stored\@:
    .endm

    .macro increment_dart_counter symbol
    adrp x16, \symbol
    add x16, x16, :lo12:\symbol
.Lcounter_retry\@:
    ldxr w17, [x16]
    add w17, w17, #1
    stxr w12, w17, [x16]
    cbnz w12, .Lcounter_retry\@
    .endm

    .macro enter_dart_observer counter, retiring, leave
    adrp x16, \retiring
    add x16, x16, :lo12:\retiring
    adrp x13, \counter
    add x13, x13, :lo12:\counter
.Lactive_enter_retry\@:
    ldaxr w17, [x13]
    add w17, w17, #1
    stlxr w12, w17, [x13]
    cbnz w12, .Lactive_enter_retry\@
    ldar w17, [x16]
    cbnz w17, \leave
    .endm

    .macro leave_dart_observer counter
    adrp x16, \counter
    add x16, x16, :lo12:\counter
.Lactive_leave_retry\@:
    ldaxr w17, [x16]
    cbz w17, .Lactive_leave_zero\@
    sub w17, w17, #1
    stlxr w12, w17, [x16]
    cbnz w12, .Lactive_leave_retry\@
    b .Lactive_leave_done\@
.Lactive_leave_zero\@:
    clrex
.Lactive_leave_done\@:
    .endm

    .macro finish_return_x22
    restore_epilogue_scratch
    mov x0, x22
    mov x15, x29
    ldp x29, x30, [x15], #16
    ret
    .endm

    .p2align 2
    .global MiuiHomeHyosDartDrawerTransitionEpilogueHook
    .hidden MiuiHomeHyosDartDrawerTransitionEpilogueHook
    .type MiuiHomeHyosDartDrawerTransitionEpilogueHook, %function
MiuiHomeHyosDartDrawerTransitionEpilogueHook:
    bti c
    save_epilogue_scratch
    enter_dart_observer g_dart_drawer_active_count, g_dart_drawer_retiring, .Ldrawer_leave
    // The original Dart frame still owns the visibility argument at x29+16.
    ldr x12, [x29, #0x10]
    add x13, x22, #0x20
    cmp x12, x13
    b.eq .Ldrawer_visible
    add x13, x22, #0x30
    cmp x12, x13
    b.ne .Ldrawer_leave
    store_dart_observation g_drawer_state_observation, 1, .Ldrawer_leave
    mark_dart_state_pending 1
    b .Ldrawer_wake
.Ldrawer_visible:
    store_dart_observation g_drawer_state_observation, 2, .Ldrawer_leave
    mark_dart_state_pending 1
.Ldrawer_wake:
    wake_dart_state_publisher
.Ldrawer_leave:
    leave_dart_observer g_dart_drawer_active_count
    restore_epilogue_scratch
    mov x0, x22
    mov x15, x29
    ldp x29, x30, [x15], #16
    ret
    .size MiuiHomeHyosDartDrawerTransitionEpilogueHook, .-MiuiHomeHyosDartDrawerTransitionEpilogueHook

    .p2align 2
    .global MiuiHomeHyosDartOverviewEnterEpilogueHook
    .hidden MiuiHomeHyosDartOverviewEnterEpilogueHook
    .type MiuiHomeHyosDartOverviewEnterEpilogueHook, %function
MiuiHomeHyosDartOverviewEnterEpilogueHook:
    bti c
    save_epilogue_scratch
    enter_dart_observer g_dart_overview_enter_active_count, g_dart_overview_enter_retiring, .Loverview_enter_leave
    increment_dart_counter g_overview_dart_enter_count
    store_dart_observation g_overview_state_observation, 2, .Loverview_enter_leave
    mark_dart_state_pending 2
    wake_dart_state_publisher
.Loverview_enter_leave:
    leave_dart_observer g_dart_overview_enter_active_count
    finish_return_x22
    .size MiuiHomeHyosDartOverviewEnterEpilogueHook, .-MiuiHomeHyosDartOverviewEnterEpilogueHook

    .p2align 2
    .global MiuiHomeHyosDartOverviewExitEpilogueHook
    .hidden MiuiHomeHyosDartOverviewExitEpilogueHook
    .type MiuiHomeHyosDartOverviewExitEpilogueHook, %function
MiuiHomeHyosDartOverviewExitEpilogueHook:
    bti c
    save_epilogue_scratch
    enter_dart_observer g_dart_overview_exit_active_count, g_dart_overview_exit_retiring, .Loverview_exit_leave
    increment_dart_counter g_overview_dart_exit_count
    store_dart_observation g_overview_state_observation, 1, .Loverview_exit_leave
    mark_dart_state_pending 2
    wake_dart_state_publisher
.Loverview_exit_leave:
    leave_dart_observer g_dart_overview_exit_active_count
    finish_return_x22
    .size MiuiHomeHyosDartOverviewExitEpilogueHook, .-MiuiHomeHyosDartOverviewExitEpilogueHook

    .p2align 2
    .global MiuiHomeHyosDartHomeSurfaceInactiveEpilogueHook
    .hidden MiuiHomeHyosDartHomeSurfaceInactiveEpilogueHook
    .type MiuiHomeHyosDartHomeSurfaceInactiveEpilogueHook, %function
MiuiHomeHyosDartHomeSurfaceInactiveEpilogueHook:
    bti c
    save_epilogue_scratch
    enter_dart_observer g_dart_editing_active_count, g_dart_editing_retiring, .Lhome_surface_leave
    b .Lhome_surface_inactive
    .size MiuiHomeHyosDartHomeSurfaceInactiveEpilogueHook, .-MiuiHomeHyosDartHomeSurfaceInactiveEpilogueHook

    .p2align 2
    .global MiuiHomeHyosDartHomeSurfacePublishedEpilogueHook
    .hidden MiuiHomeHyosDartHomeSurfacePublishedEpilogueHook
    .type MiuiHomeHyosDartHomeSurfacePublishedEpilogueHook, %function
MiuiHomeHyosDartHomeSurfacePublishedEpilogueHook:
    bti c
    save_epilogue_scratch
    enter_dart_observer g_dart_editing_active_count, g_dart_editing_retiring, .Lhome_surface_leave
    // The resolver proves this notifyBackGestureStatus frame and its context
    // stores/loads through the original setGestureRegionState call. Observe the
    // final decision, including caller-generated false and source adjustment.
    ldur x12, [x29, #-16]
    ldur x13, [x29, #-8]
    ldur w14, [x12, #15]
    cmp w14, w13
    b.ne .Lhome_surface_inactive
    adrp x13, g_home_surface_interactable_offset
    add x13, x13, :lo12:g_home_surface_interactable_offset
    ldr w14, [x13]
    cbz w14, .Lhome_surface_inactive
    add x14, x12, x14
    ldr w8, [x14]
    add w14, w22, #0x20
    cmp w8, w14
    b.eq .Lhome_surface_read_source
    add w14, w22, #0x30
    cmp w8, w14
    b.ne .Lhome_surface_inactive
.Lhome_surface_read_source:
    adrp x13, g_home_surface_type_from_offset
    add x13, x13, :lo12:g_home_surface_type_from_offset
    ldr w14, [x13]
    cbz w14, .Lhome_surface_inactive
    add x14, x12, x14
    ldr w12, [x14]
    add x12, x12, x28, lsl #32
    tbz w12, #0, .Lhome_surface_inactive
    cmp w12, w22
    b.eq .Lhome_surface_inactive
    // String.___0 in this same image proves CID, length and character layout.
    ldur x13, [x12, #-1]
    ubfx x13, x13, #12, #20
    cmp x13, #94
    b.ne .Lhome_surface_inactive
    ldur x13, [x12, #7]
    cmp x13, #(13 * 2)
    b.eq .Lhome_surface_home_source
    cmp x13, #(17 * 2)
    b.ne .Lhome_surface_inactive
    add w14, w22, #0x20
    cmp w8, w14
    b.ne .Lhome_surface_inactive
    add x12, x12, #15
    adrp x13, .Lhome_surface_source
    add x13, x13, :lo12:.Lhome_surface_source
    ldr x14, [x12]
    ldr x17, [x13]
    cmp x14, x17
    b.ne .Lhome_surface_inactive
    ldr x14, [x12, #8]
    ldr x17, [x13, #8]
    cmp x14, x17
    b.ne .Lhome_surface_inactive
    ldrb w14, [x12, #16]
    ldrb w17, [x13, #16]
    cmp w14, w17
    b.ne .Lhome_surface_inactive
    store_dart_observation g_editing_state_observation, 2, .Lhome_surface_leave
    b .Lhome_surface_publish
.Lhome_surface_home_source:
    // A task-card launch can skip sendExitOverviewSignal(). The completed
    // native false/typefrom_home decision still proves Overview no longer
    // owns back. Do not infer its exit from an unreadable or other source.
    add w14, w22, #0x30
    cmp w8, w14
    b.ne .Lhome_surface_inactive
    add x12, x12, #15
    adrp x13, .Lhome_surface_source
    add x13, x13, :lo12:.Lhome_surface_source
    ldr x14, [x12]
    ldr x17, [x13]
    cmp x14, x17
    b.ne .Lhome_surface_inactive
    ldr w14, [x12, #8]
    ldr w17, [x13, #8]
    cmp w14, w17
    b.ne .Lhome_surface_inactive
    ldrb w14, [x12, #12]
    ldrb w17, [x13, #12]
    cmp w14, w17
    b.ne .Lhome_surface_inactive
    store_dart_observation g_overview_state_observation, 1, .Lhome_surface_inactive
    mark_dart_state_pending 2
    // Wake even when the Home-surface receipt was already false; a later
    // Overview enter must not suppress this independent exit observation.
    wake_dart_state_publisher
.Lhome_surface_inactive:
    store_dart_observation g_editing_state_observation, 1, .Lhome_surface_leave
.Lhome_surface_publish:
    increment_dart_counter g_editing_dart_observe_count
    mark_dart_state_pending 4
    wake_dart_state_publisher
.Lhome_surface_leave:
    leave_dart_observer g_dart_editing_active_count
    finish_return_x22
    .size MiuiHomeHyosDartHomeSurfacePublishedEpilogueHook, .-MiuiHomeHyosDartHomeSurfacePublishedEpilogueHook

    // Optional Route A return-home preview hook on the zero-arg
    // onDynamicAnimInterruptBySystemUi closure wrapper. Replaces its first
    // four instructions (16 bytes). On synthetic preview commands it drives
    // SceneTransitionDetectorService.detectSceneTransition(home, sig, app)
    // directly on the Dart UI isolate without calling into C++.
    .p2align 2
    .global MiuiHomeHyosReturnHomePreviewHook
    .hidden MiuiHomeHyosReturnHomePreviewHook
    .type MiuiHomeHyosReturnHomePreviewHook, %function
MiuiHomeHyosReturnHomePreviewHook:
    bti c
    sub sp, sp, #0x20
    stp x16, x17, [sp, #0x00]
    stp x12, x13, [sp, #0x10]

    adrp x16, g_return_home_preview_retiring
    add x16, x16, :lo12:g_return_home_preview_retiring
    ldar w17, [x16]
    cbnz w17, .Lrhp_passthrough_no_count

    adrp x16, g_return_home_preview_active_count
    add x16, x16, :lo12:g_return_home_preview_active_count
.Lrhp_enter_retry:
    ldaxr w17, [x16]
    add w17, w17, #1
    stlxr w12, w17, [x16]
    cbnz w12, .Lrhp_enter_retry

    adrp x16, g_return_home_preview_retiring
    add x16, x16, :lo12:g_return_home_preview_retiring
    ldar w17, [x16]
    cbnz w17, .Lrhp_passthrough_leave

    // Atomically take pending preview command (0=none, 1=open, 2=close).
    adrp x16, g_return_home_preview_pending_cmd
    add x16, x16, :lo12:g_return_home_preview_pending_cmd
.Lrhp_take_cmd:
    ldaxr w12, [x16]
    cbz w12, .Lrhp_no_cmd
    stlxr w13, wzr, [x16]
    cbnz w13, .Lrhp_take_cmd

    // Consume one matching synthetic wakeup token if present.
    adrp x16, g_return_home_preview_synthetic_wakeups
    add x16, x16, :lo12:g_return_home_preview_synthetic_wakeups
.Lrhp_dec_wake_cmd:
    ldaxr w17, [x16]
    cbz w17, .Lrhp_dec_wake_cmd_clrex
    sub w17, w17, #1
    stlxr w13, w17, [x16]
    cbnz w13, .Lrhp_dec_wake_cmd
    b .Lrhp_exec_cmd
.Lrhp_dec_wake_cmd_clrex:
    clrex
.Lrhp_exec_cmd:
    // Restore the OS stack before calling into Dart and store cmd as a
    // tagged Dart Smi on the Dart stack (x15). Storing cmd at [sp] is not safe
    // across Dart/HyperGC transitions where CSP may be switched or clobbered.
    add sp, sp, #0x20
    stp x29, x30, [x15, #-0x10]!
    mov x29, x15
    sub x15, x15, #0x10
    lsl x17, x12, #1
    stp x17, x22, [x15, #0x0]
    // Everything read below is immutable once installed. Leave before the
    // first call so a Dart exception unwinding this frame cannot leak a count.
    leave_dart_observer g_return_home_preview_active_count

    // On enter preview (cmd == 1), optionally snap LauncherBlurGetxController
    // to appState (blurRadius=120, dimming=1.0) on frame 0 before firing
    // openingRemoteAnimationOpen so there is no unblurred flash.
    ldr x12, [x15, #0x0]
    cmp x12, #2
    b.ne .Lrhp_find_detector
    adrp x16, g_rhp_blur_set_to_fn
    add x16, x16, :lo12:g_rhp_blur_set_to_fn
    ldr x16, [x16]
    cbz x16, .Lrhp_find_detector
    adrp x16, g_rhp_blur_app_params_fn
    add x16, x16, :lo12:g_rhp_blur_app_params_fn
    ldr x16, [x16]
    cbz x16, .Lrhp_find_detector
    blr x16
    cmp w0, w22
    b.eq .Lrhp_find_detector
    // Keep params GC-rooted on the Dart stack (x15) across Get.find.
    sub x15, x15, #0x10
    stp x0, x22, [x15, #0x0]

    ldr x0, [x26, #0x78]
    adrp x16, g_rhp_blur_ctrl_slot
    add x16, x16, :lo12:g_rhp_blur_ctrl_slot
    ldr w16, [x16]
    ldr x0, [x0, x16]
    cmp w0, w22
    b.ne .Lrhp_have_blur_ctrl

    ldr x0, [x26, #0x78]
    adrp x16, g_rhp_getx_slot
    add x16, x16, :lo12:g_rhp_getx_slot
    ldr w16, [x16]
    ldr x0, [x0, x16]
    ldr x16, [x27, #0x40]
    cmp w0, w16
    b.eq .Lrhp_skip_blur_pop

    sub x15, x15, #0x10
    adrp x16, g_rhp_blur_ctrl_key_off
    add x16, x16, :lo12:g_rhp_blur_ctrl_key_off
    ldr w16, [x16]
    ldr x16, [x27, x16]
    stp x16, x22, [x15, #0x0]
    adrp x16, g_rhp_getx_arg_off
    add x16, x16, :lo12:g_rhp_getx_arg_off
    ldr w16, [x16]
    ldr x4, [x27, x16]
    adrp x16, g_rhp_getx_find_fn
    add x16, x16, :lo12:g_rhp_getx_find_fn
    ldr x16, [x16]
    blr x16
    add x15, x15, #0x10
    cmp w0, w22
    b.eq .Lrhp_skip_blur_pop

.Lrhp_have_blur_ctrl:
    mov x1, x0
    ldr x3, [x15, #0x0]
    add x15, x15, #0x10
    adrp x16, g_rhp_blur_mode_recents_off
    add x16, x16, :lo12:g_rhp_blur_mode_recents_off
    ldr w16, [x16]
    ldr x2, [x27, x16]
    add x5, x22, #0x20
    adrp x16, g_rhp_blur_set_to_fn
    add x16, x16, :lo12:g_rhp_blur_set_to_fn
    ldr x16, [x16]
    blr x16
    b .Lrhp_find_detector

.Lrhp_skip_blur_pop:
    add x15, x15, #0x10

.Lrhp_find_detector:
    // Load cached SceneTransitionDetectorService static slot.
    ldr x0, [x26, #0x78]
    adrp x16, g_rhp_detector_slot
    add x16, x16, :lo12:g_rhp_detector_slot
    ldr w16, [x16]
    ldr x0, [x0, x16]
    cmp w0, w22
    b.ne .Lrhp_have_detector

    // Fallback: call Get.find(detectorKey) if GetX is initialized.
    ldr x0, [x26, #0x78]
    adrp x16, g_rhp_getx_slot
    add x16, x16, :lo12:g_rhp_getx_slot
    ldr w16, [x16]
    ldr x0, [x0, x16]
    ldr x16, [x27, #0x40]
    cmp w0, w16
    b.eq .Lrhp_bail

    sub x15, x15, #0x10
    adrp x16, g_rhp_getx_key_off
    add x16, x16, :lo12:g_rhp_getx_key_off
    ldr w16, [x16]
    ldr x16, [x27, x16]
    stp x16, x22, [x15, #0x0]
    adrp x16, g_rhp_getx_arg_off
    add x16, x16, :lo12:g_rhp_getx_arg_off
    ldr w16, [x16]
    ldr x4, [x27, x16]
    adrp x16, g_rhp_getx_find_fn
    add x16, x16, :lo12:g_rhp_getx_find_fn
    ldr x16, [x16]
    blr x16
    add x15, x15, #0x10
    cmp w0, w22
    b.eq .Lrhp_bail

.Lrhp_have_detector:
    mov x1, x0
    ldur x12, [x29, #-0x10]
    adrp x16, g_rhp_home_scene_off
    add x16, x16, :lo12:g_rhp_home_scene_off
    ldr w16, [x16]
    ldr x2, [x27, x16]
    cmp x12, #2
    b.eq .Lrhp_load_open_sig
    adrp x16, g_rhp_close_signal_off
    add x16, x16, :lo12:g_rhp_close_signal_off
    b .Lrhp_load_sig
.Lrhp_load_open_sig:
    adrp x16, g_rhp_open_signal_off
    add x16, x16, :lo12:g_rhp_open_signal_off
.Lrhp_load_sig:
    ldr w16, [x16]
    ldr x3, [x27, x16]
    adrp x16, g_rhp_app_scene_off
    add x16, x16, :lo12:g_rhp_app_scene_off
    ldr w16, [x16]
    ldr x5, [x27, x16]
    adrp x16, g_rhp_arg_desc_off
    add x16, x16, :lo12:g_rhp_arg_desc_off
    ldr w16, [x16]
    ldr x4, [x27, x16]
    adrp x16, g_rhp_detect_fn
    add x16, x16, :lo12:g_rhp_detect_fn
    ldr x16, [x16]
    blr x16
    mov x0, x22
    mov x15, x29
    ldp x29, x30, [x15], #0x10
    ret

.Lrhp_bail:
    mov x0, x22
    mov x15, x29
    ldp x29, x30, [x15], #0x10
    ret

.Lrhp_no_cmd:
    clrex
    // Suppress coalesced synthetic wakeups so they never fire Xiaomi's
    // interrupt handler unexpectedly.
    adrp x16, g_return_home_preview_synthetic_wakeups
    add x16, x16, :lo12:g_return_home_preview_synthetic_wakeups
.Lrhp_dec_wake_only:
    ldaxr w17, [x16]
    cbz w17, .Lrhp_passthrough_clrex
    sub w17, w17, #1
    stlxr w13, w17, [x16]
    cbnz w13, .Lrhp_dec_wake_only
    leave_dart_observer g_return_home_preview_active_count
    ldp x16, x17, [sp, #0x00]
    ldp x12, x13, [sp, #0x10]
    add sp, sp, #0x20
    mov x0, x22
    ret

.Lrhp_passthrough_clrex:
    clrex
.Lrhp_passthrough_leave:
    leave_dart_observer g_return_home_preview_active_count
.Lrhp_passthrough_no_count:
    ldp x16, x17, [sp, #0x00]
    ldp x12, x13, [sp, #0x10]
    add sp, sp, #0x20
    // Execute displaced 4-instruction prologue and jump to wrapper + 16.
    stp x29, x30, [x15, #-0x10]!
    mov x29, x15
    ldr x0, [x26, #0x78]
    adrp x16, g_rhp_mgr_slot
    add x16, x16, :lo12:g_rhp_mgr_slot
    ldr w16, [x16]
    ldr x0, [x0, x16]
    adrp x16, g_rhp_resume_addr
    add x16, x16, :lo12:g_rhp_resume_addr
    ldr x16, [x16]
    br x16
    .size MiuiHomeHyosReturnHomePreviewHook, .-MiuiHomeHyosReturnHomePreviewHook

    // Optional stale-route guard on AppPageRoute.popStaleAppRoute. When a
    // RETURN_TO_HOME preview or committed handoff is in flight, WM can return
    // focus to MiuiHome before closingRemoteAnimationOpen arrives. Returning
    // false keeps /app intact so resetLauncherProperty does not prematurely
    // unblur Home, unzoom wallpaper, or force-finish the transition coordinator.
    .p2align 2
    .global MiuiHomeHyosPopStaleAppRouteHook
    .hidden MiuiHomeHyosPopStaleAppRouteHook
    .type MiuiHomeHyosPopStaleAppRouteHook, %function
MiuiHomeHyosPopStaleAppRouteHook:
    bti c
    sub sp, sp, #0x20
    stp x16, x17, [sp, #0x00]
    mrs x17, nzcv
    str x17, [sp, #0x10]

    adrp x16, g_return_home_preview_retiring
    add x16, x16, :lo12:g_return_home_preview_retiring
    ldar w17, [x16]
    cbnz w17, .Lpsar_passthrough

    // Every condition expires: an abandoned preview or unclaimed pose must
    // not suppress Xiaomi's route cleanup indefinitely.
    isb
    mrs x16, cntvct_el0
    adrp x17, g_return_home_preview_guard_until_cntvct
    add x17, x17, :lo12:g_return_home_preview_guard_until_cntvct
    ldar x17, [x17]
    cmp x16, x17
    b.lo .Lpsar_skip

    adrp x17, g_island_pose
    add x17, x17, :lo12:g_island_pose
    add x17, x17, #4
    ldar w17, [x17]
    sub w17, w17, #1
    cmp w17, #1 // Bound or Staged
    b.hi .Lpsar_passthrough
    adrp x17, g_island_pose
    add x17, x17, :lo12:g_island_pose
    ldr x17, [x17, #64] // deadline
    cmp x16, x17
    b.lo .Lpsar_skip

.Lpsar_passthrough:
    ldr x17, [sp, #0x10]
    msr nzcv, x17
    ldp x16, x17, [sp, #0x00]
    add sp, sp, #0x20
    stp x29, x30, [x15, #-0x10]!
    mov x29, x15
    adrp x16, g_rhp_pop_stale_frame_size
    add x16, x16, :lo12:g_rhp_pop_stale_frame_size
    ldr w16, [x16]
    sub x15, x15, x16
    ldur w0, [x4, #0x13]
    adrp x16, g_rhp_pop_stale_resume_addr
    add x16, x16, :lo12:g_rhp_pop_stale_resume_addr
    ldr x16, [x16]
    br x16

.Lpsar_skip:
    ldr x17, [sp, #0x10]
    msr nzcv, x17
    ldp x16, x17, [sp, #0x00]
    add sp, sp, #0x20
    add x0, x22, #0x30
    ret
    .size MiuiHomeHyosPopStaleAppRouteHook, .-MiuiHomeHyosPopStaleAppRouteHook

    .section .rodata
    .p2align 3
.Lhome_surface_source:
    .ascii "typefrom_home_sub"

    .section .note.gnu.property, "a"
    .p2align 3
    .long 4
    .long 16
    .long 5
    .asciz "GNU"
    .p2align 3
    .long 0xc0000000
    .long 4
    .long 1
    .long 0

    .section .note.GNU-stack,"",%progbits
