#pragma once

#include "launcher_profiles.h"

#include <stddef.h>
#include <stdint.h>

namespace miui_home_dart_profile {

enum class ResolveStage : uint32_t {
    kNotStarted = 0,
    kParsingElf = 1,
    kResolvingDrawer = 2,
    kResolvingTransition = 3,
    kResolvingOverview = 4,
    kResolvingEditing = 6,
    kComplete = 5,
    kRejectedElf = 101,
    kRejectedDrawer = 102,
    kRejectedTransition = 103,
    kRejectedOverview = 104,
    kRejectedEditing = 105,
};

struct ResolutionStorage {
    miui_home_profiles::LauncherProfile profile;
    uint8_t snapshot_build_id[32];
    uint8_t drawer_progress_end_prologue[64];
    uint8_t drawer_transition_complete_prologue[40];
    uint8_t overview_enter_prologue[32];
    uint8_t overview_exit_prologue[32];
    uint8_t editing_query_prologue[64];
    uint8_t home_surface_notify_code[0x300];
};

struct ResolutionDiagnostics {
    ResolveStage stage;
    uint32_t drawer_candidate_count;
    uint32_t transition_candidate_count;
    uint32_t overview_enter_candidate_count;
    uint32_t overview_exit_candidate_count;
    uint32_t editing_candidate_count;
    uintptr_t drawer_progress_end_offset;
    uintptr_t drawer_transition_complete_offset;
    uintptr_t overview_enter_offset;
    uintptr_t overview_exit_offset;
    uintptr_t drawer_transition_epilogue_offset;
    uintptr_t overview_enter_epilogue_offset;
    uintptr_t overview_exit_epilogue_offset;
    uintptr_t editing_refresh_offset;
    uintptr_t editing_query_offset;
    uintptr_t editing_query_return_offset_a;
    uintptr_t editing_query_return_offset_b;
    uintptr_t home_surface_notify_offset;
    uintptr_t home_surface_inactive_epilogue_offset;
    uintptr_t home_surface_published_epilogue_offset;
    uintptr_t all_apps_state_slot_offset;
    uintptr_t home_state_slot_offset;
};

struct IslandSpringSite {
    uintptr_t offset;
    uintptr_t element_pool;
    uintptr_t manager_slot;
    uintptr_t start_offset;
    uintptr_t builder_return;
    uintptr_t cache_slot;
    uintptr_t home_pool;
};

bool ResolveIslandSpringSite(const uint8_t* base, IslandSpringSite* site);

struct ContextualActionSite {
    uintptr_t offset;
    intptr_t context_frame_offset;
    intptr_t result_frame_offset;
    uintptr_t cts_pool_offset;
    uint32_t displaced[4];
};

// Optional NavLongPress action override after the original asynchronous action
// lookup. Prove its caller, lookup/await, CTS comparison and native CTS branch;
// derive frame/pool locations from that graph instead of a launcher version.
bool ResolveContextualActionSite(const uint8_t* base, ContextualActionSite* site);

struct ReturnHomePreviewSite {
    uintptr_t interrupt_wrapper_offset;
    uintptr_t interrupt_callee_offset;
    uint32_t manager_slot_offset;
    uintptr_t detect_fn_offset;
    uint32_t detector_slot_offset;
    uint32_t getx_slot_offset;
    uintptr_t getx_find_fn_offset;
    uint32_t detector_getx_key_pool_offset;
    uint32_t getx_arg_desc_pool_offset;
    uint32_t arg_desc_pool_offset;
    uint32_t home_scene_pool_offset;
    uint32_t app_scene_pool_offset;
    uint32_t open_signal_pool_offset;
    uint32_t close_signal_pool_offset;
    // Optional instant frame-0 blur snap (LauncherBlurGetxController.setTo with
    // BlurLayerParams.appState). Zeroed when unavailable; preview still works.
    uintptr_t blur_app_params_fn_offset;
    uintptr_t blur_set_to_fn_offset;
    uint32_t blur_ctrl_slot_offset;
    uint32_t blur_ctrl_key_pool_offset;
    uint32_t blur_mode_recents_pool_offset;
    // Optional stale-route guard: prevents onWindowFocusChanged(true) from
    // firing popStaleAppRoute -> resetLauncherProperty while a RETURN_TO_HOME
    // preview or committed handoff is awaiting closingRemoteAnimationOpen.
    uintptr_t pop_stale_route_offset;
    uint32_t pop_stale_route_frame_size;
};

// Optional Route A return-home preview site for stock MiuiHome Dart runtime.
// Resolves the unique zero-arg onDynamicAnimInterruptBySystemUi closure
// wrapper and the shared SceneTransitionDetectorService.detectSceneTransition
// entry point (plus its home->app open/close signal pool offsets) strictly
// from structural AOT instruction relationships.
bool ResolveReturnHomePreviewSite(const uint8_t* base, ReturnHomePreviewSite* site);

// Resolves the Dart AOT callback family directly from the currently mapped
// libapp.so. No manifest address or companion-process configuration is used.
// Every callback must be unique and must share the expected AOT call/pool
// relationships; otherwise no profile is published.
bool ResolveDartFeatureProfile(
        const uint8_t* base, const void* snapshot_instructions,
        const void* snapshot_build_id,
        const miui_home_profiles::LauncherProfile& launcher_profile,
        ResolutionStorage* storage, ResolutionDiagnostics* diagnostics);

}  // namespace miui_home_dart_profile
