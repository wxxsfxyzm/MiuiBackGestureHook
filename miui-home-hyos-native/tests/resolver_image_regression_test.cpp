// Runs every production structural resolver against captured launcher images
// and prints each published result as stable key=value lines. The output is a
// behavior fingerprint: refactors of the scan strategy must reproduce it
// exactly. Images are local research inputs and are never committed.
//
//   resolver_image_regression_test --dart libapp.so --launcher libapp_launcher.so
#include "../dart_runtime_resolver.h"
#include "../runtime_profile_resolver.h"

#include <elf.h>

#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace {

struct MappedImage {
    std::vector<uint8_t> bytes;
    uintptr_t build_id = 0u;
    uintptr_t instructions = 0u;
    uintptr_t entry = 0u;
};

// Lay out PT_LOAD segments at their virtual addresses, as the dynamic loader
// does, without applying relocations or executing anything.
bool Map(const char* path, MappedImage* image) {
    std::ifstream input(path, std::ios::binary);
    const std::vector<uint8_t> file((std::istreambuf_iterator<char>(input)), {});
    if (file.size() < sizeof(Elf64_Ehdr)) return false;
    Elf64_Ehdr header{};
    memcpy(&header, file.data(), sizeof(header));
    uint64_t span = 0u;
    std::vector<Elf64_Phdr> phdrs(header.e_phnum);
    for (size_t i = 0; i < phdrs.size(); ++i) {
        memcpy(&phdrs[i], file.data() + header.e_phoff + i * sizeof(Elf64_Phdr), sizeof(Elf64_Phdr));
        if (phdrs[i].p_type == PT_LOAD && phdrs[i].p_vaddr + phdrs[i].p_memsz > span)
            span = phdrs[i].p_vaddr + phdrs[i].p_memsz;
    }
    image->bytes.assign(span, 0u);
    for (const auto& phdr : phdrs) {
        if (phdr.p_type == PT_LOAD)
            memcpy(image->bytes.data() + phdr.p_vaddr, file.data() + phdr.p_offset, phdr.p_filesz);
        if (phdr.p_type == PT_NOTE && image->build_id == 0u) image->build_id = phdr.p_vaddr;
    }
    for (size_t i = 0; i < header.e_shnum; ++i) {
        Elf64_Shdr section{};
        memcpy(&section, file.data() + header.e_shoff + i * sizeof(section), sizeof(section));
        if (section.sh_type != SHT_DYNSYM) continue;
        Elf64_Shdr strings{};
        memcpy(&strings, file.data() + header.e_shoff + section.sh_link * sizeof(strings), sizeof(strings));
        for (uint64_t offset = 0; offset + sizeof(Elf64_Sym) <= section.sh_size; offset += sizeof(Elf64_Sym)) {
            Elf64_Sym symbol{};
            memcpy(&symbol, file.data() + section.sh_offset + offset, sizeof(symbol));
            const char* name = reinterpret_cast<const char*>(file.data() + strings.sh_offset + symbol.st_name);
            if (strcmp(name, "_kDartIsolateSnapshotInstructions") == 0) image->instructions = symbol.st_value;
            if (strcmp(name, "app_entry_point") == 0) image->entry = symbol.st_value;
        }
    }
    return span != 0u;
}

uint64_t Hash(const uint8_t* bytes, size_t size) {
    uint64_t value = 1469598103934665603ull;
    for (size_t i = 0; bytes != nullptr && i < size; ++i) value = (value ^ bytes[i]) * 1099511628211ull;
    return value;
}

void Hex(const char* key, uintptr_t value) { printf("%s=0x%llx\n", key, static_cast<unsigned long long>(value)); }
void Bytes(const char* key, const uint8_t* bytes, size_t size) {
    printf("%s=%zu:%016llx\n", key, size, static_cast<unsigned long long>(Hash(bytes, size)));
}

double Millis(std::chrono::steady_clock::time_point start) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}

void Dart(const char* path) {
    MappedImage image;
    if (!Map(path, &image)) { printf("dart.map=failed\n"); return; }
    const uint8_t* base = image.bytes.data();
    static miui_home_dart_profile::ResolutionStorage storage;
    miui_home_dart_profile::ResolutionDiagnostics d{};
    auto start = std::chrono::steady_clock::now();
    const bool ok = miui_home_dart_profile::ResolveDartFeatureProfile(
            base, base + image.instructions, base + image.build_id, {}, &storage, &d);
    fprintf(stderr, "dart feature profile: %.1f ms\n", Millis(start));
    const auto& p = storage.profile;
    printf("dart.ok=%d\ndart.stage=%u\n", ok, static_cast<unsigned>(d.stage));
    printf("dart.counts=%u/%u/%u/%u/%u\n", d.drawer_candidate_count, d.transition_candidate_count,
           d.overview_enter_candidate_count, d.overview_exit_candidate_count, d.editing_candidate_count);
    Hex("dart.drawer_progress_end", p.dart_drawer_progress_end_offset);
    Bytes("dart.drawer_progress_end_prologue", p.dart_drawer_progress_end_prologue, p.dart_drawer_progress_end_prologue_size);
    Hex("dart.drawer_transition_complete", p.dart_drawer_transition_complete_offset);
    Bytes("dart.drawer_transition_complete_prologue", p.dart_drawer_transition_complete_prologue, p.dart_drawer_transition_complete_prologue_size);
    Hex("dart.drawer_transition_epilogue", p.dart_drawer_transition_epilogue_offset);
    Hex("dart.all_apps_state_slot", p.dart_all_apps_state_slot_offset);
    Hex("dart.home_state_slot", p.dart_home_state_slot_offset);
    Hex("dart.overview_enter", p.dart_overview_enter_offset);
    Bytes("dart.overview_enter_prologue", p.dart_overview_enter_prologue, p.dart_overview_enter_prologue_size);
    Hex("dart.overview_enter_epilogue", p.dart_overview_enter_epilogue_offset);
    Hex("dart.overview_exit", p.dart_overview_exit_offset);
    Bytes("dart.overview_exit_prologue", p.dart_overview_exit_prologue, p.dart_overview_exit_prologue_size);
    Hex("dart.overview_exit_epilogue", p.dart_overview_exit_epilogue_offset);
    Hex("dart.editing_refresh", d.editing_refresh_offset);
    Hex("dart.editing_query", p.dart_editing_query_offset);
    Bytes("dart.editing_query_prologue", p.dart_editing_query_prologue, p.dart_editing_query_prologue_size);
    Hex("dart.editing_query_return_a", p.dart_editing_query_return_offset_a);
    Hex("dart.editing_query_return_b", p.dart_editing_query_return_offset_b);
    Hex("dart.home_surface_notify", p.dart_home_surface_notify_offset);
    Bytes("dart.home_surface_notify_code", p.dart_home_surface_notify_code, p.dart_home_surface_notify_code_size);
    Hex("dart.home_surface_inactive_epilogue", p.dart_home_surface_inactive_epilogue_offset);
    Hex("dart.home_surface_published_epilogue", p.dart_home_surface_published_epilogue_offset);
    Hex("dart.snapshot_instructions", p.dart_snapshot_instructions_offset);
    Bytes("dart.snapshot_build_id", p.dart_snapshot_build_id, p.dart_snapshot_build_id_size);

    miui_home_dart_profile::ContextualActionSite site{};
    start = std::chrono::steady_clock::now();
    const bool action = miui_home_dart_profile::ResolveContextualActionSite(base, &site);
    fprintf(stderr, "dart contextual action: %.1f ms\n", Millis(start));
    printf("dart.action.ok=%d\n", action);
    Hex("dart.action.site", site.offset);
    printf("dart.action.frames=%lld/%lld\n", static_cast<long long>(site.context_frame_offset),
           static_cast<long long>(site.result_frame_offset));
    Hex("dart.action.cts_pool", site.cts_pool_offset);
    printf("dart.action.displaced=%08x/%08x/%08x/%08x\n", site.displaced[0], site.displaced[1],
           site.displaced[2], site.displaced[3]);

    miui_home_dart_profile::ReturnHomePreviewSite preview{};
    start = std::chrono::steady_clock::now();
    const bool preview_ok = miui_home_dart_profile::ResolveReturnHomePreviewSite(base, &preview);
    fprintf(stderr, "dart return-home preview: %.1f ms\n", Millis(start));
    printf("dart.preview.ok=%d\n", preview_ok);
    Hex("dart.preview.wrapper", preview.interrupt_wrapper_offset);
    Hex("dart.preview.callee", preview.interrupt_callee_offset);
    Hex("dart.preview.mgr_slot", preview.manager_slot_offset);
    Hex("dart.preview.detect_fn", preview.detect_fn_offset);
    Hex("dart.preview.detector_slot", preview.detector_slot_offset);
    Hex("dart.preview.getx_slot", preview.getx_slot_offset);
    Hex("dart.preview.getx_find_fn", preview.getx_find_fn_offset);
    Hex("dart.preview.getx_key", preview.detector_getx_key_pool_offset);
    Hex("dart.preview.getx_arg", preview.getx_arg_desc_pool_offset);
    Hex("dart.preview.arg_desc", preview.arg_desc_pool_offset);
    Hex("dart.preview.home_scene", preview.home_scene_pool_offset);
    Hex("dart.preview.app_scene", preview.app_scene_pool_offset);
    Hex("dart.preview.open_signal", preview.open_signal_pool_offset);
    Hex("dart.preview.close_signal", preview.close_signal_pool_offset);
    Hex("dart.preview.blur_app_params_fn", preview.blur_app_params_fn_offset);
    Hex("dart.preview.blur_set_to_fn", preview.blur_set_to_fn_offset);
    Hex("dart.preview.blur_ctrl_slot", preview.blur_ctrl_slot_offset);
    Hex("dart.preview.blur_ctrl_key", preview.blur_ctrl_key_pool_offset);
    Hex("dart.preview.blur_mode_recents", preview.blur_mode_recents_pool_offset);
    Hex("dart.preview.pop_stale", preview.pop_stale_route_offset);
    Hex("dart.preview.pop_stale_frame", preview.pop_stale_route_frame_size);
}

void Launcher(const char* path) {
    MappedImage image;
    if (!Map(path, &image)) { printf("launcher.map=failed\n"); return; }
    const uint8_t* base = image.bytes.data();
    static miui_home_runtime_profile::ResolutionStorage storage;
    miui_home_runtime_profile::ResolutionDiagnostics d{};
    auto start = std::chrono::steady_clock::now();
    const bool ok = miui_home_runtime_profile::ResolveSideBoundaryProfile(
            base, const_cast<uint8_t*>(base) + image.entry, &storage, &d);
    fprintf(stderr, "launcher side profile: %.1f ms\n", Millis(start));
    const auto& p = storage.profile;
    printf("launcher.ok=%d\nlauncher.stage=%u\n", ok, static_cast<unsigned>(d.stage));
    printf("launcher.counts=%u/%u/%u/%u/%u/%u/%u\n", d.side_candidate_count, d.runtime_confirmation_count,
           d.rstring_candidate_count, d.contextual_support_candidate_count, d.contextual_invoke_candidate_count,
           d.contextual_long_press_candidate_count, d.xiaoai_candidate_count);
    printf("launcher.optional=%u/%u\n", d.contextual_resolved, d.xiaoai_resolved);
    printf("launcher.id=%s\n", p.id == nullptr ? "" : p.id);
    Hex("launcher.image_span", p.image_span);
    Hex("launcher.entry", p.entry_offset);
    if (p.identity_fingerprints != nullptr) {
        for (size_t i = 0; i < p.identity_fingerprint_count; ++i) {
            Hex("launcher.identity", p.identity_fingerprints[i].offset);
            Bytes("launcher.identity_bytes", p.identity_fingerprints[i].bytes, p.identity_fingerprints[i].size);
        }
    }
    Hex("launcher.side_handler", p.side_handler_offset);
    Bytes("launcher.side_handler_prologue", p.side_handler_prologue, p.side_handler_prologue_size);
    Hex("launcher.side_edge_field", p.side_edge_field_offset);
    Hex("launcher.contextual_long_press_handler", p.contextual_long_press_handler_offset);
    Bytes("launcher.contextual_long_press_prologue", p.contextual_long_press_handler_prologue,
          p.contextual_long_press_handler_prologue_size);
    Hex("launcher.contextual_search_invoke", p.contextual_search_invoke_offset);
    Bytes("launcher.contextual_search_invoke_prologue", p.contextual_search_invoke_prologue,
          p.contextual_search_invoke_prologue_size);
    printf("launcher.contextual_long_press_completion_external=%u\n", p.contextual_long_press_completion_external);
    Hex("launcher.xiaoai_bundle_bool_return", p.xiaoai_bundle_bool_return_offset);
    Hex("launcher.rstring_vtable", p.rstring_vtable_offset);
    Hex("launcher.runtime_pointer", p.runtime_pointer_offset);
    Hex("launcher.runtime_state", p.runtime_state_offset);
    printf("launcher.runtime_ready_value=%u\n", p.runtime_ready_value);

    uintptr_t long_press = 0u;
    start = std::chrono::steady_clock::now();
    const bool input = miui_home_runtime_profile::ResolveContextualLongPressInput(base, &long_press);
    fprintf(stderr, "launcher long-press input: %.1f ms\n", Millis(start));
    printf("launcher.long_press_input.ok=%d\n", input);
    Hex("launcher.long_press_input", long_press);

    miui_home_runtime_profile::SfAnimStartLayout layout{};
    start = std::chrono::steady_clock::now();
    const bool sf = miui_home_runtime_profile::ResolveSfAnimStartAnimation(base, &layout);
    fprintf(stderr, "launcher SfAnim start: %.1f ms\n", Millis(start));
    printf("launcher.sf_anim.ok=%d\n", sf);
    Hex("launcher.sf_anim.entry", layout.entry_offset);
    printf("launcher.sf_anim.layout=%u/%u,%u,%u/%u,%u,%u/%u,%u/%u,%u\n", layout.anim_type,
           layout.w_start, layout.w_end, layout.w_velocity, layout.h_start, layout.h_end, layout.h_velocity,
           layout.cx_start, layout.cx_end, layout.cy_start, layout.cy_end);

    miui_home_runtime_profile::SceneSignalEmitLayout signal{};
    start = std::chrono::steady_clock::now();
    const bool sig_ok = miui_home_runtime_profile::ResolveSceneSignalEmit(base, &signal);
    fprintf(stderr, "launcher scene signal emit: %.1f ms\n", Millis(start));
    printf("launcher.scene_signal.ok=%d\n", sig_ok);
    Hex("launcher.scene_signal.emit", signal.emit_offset);
    Hex("launcher.scene_signal.interrupt", signal.interrupt_offset);
    printf("launcher.scene_signal.size=%u tag=0x%llx\n", signal.signal_size,
           static_cast<unsigned long long>(signal.interrupt_tag));
}

}  // namespace

int main(int argc, char** argv) {
    for (int i = 1; i + 1 < argc; i += 2) {
        if (strcmp(argv[i], "--dart") == 0) Dart(argv[i + 1]);
        else if (strcmp(argv[i], "--launcher") == 0) Launcher(argv[i + 1]);
        else { fprintf(stderr, "unknown argument %s\n", argv[i]); return 2; }
    }
    return 0;
}
