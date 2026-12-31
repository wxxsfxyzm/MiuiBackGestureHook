#include "dart_runtime_resolver.h"

#include <elf.h>
#include <string.h>

namespace miui_home_dart_profile {
namespace {

constexpr size_t kMaxLoadSegments = 16u;
constexpr uintptr_t kMaxImageSpan = 0x4000000u;
constexpr size_t kMaxOverviewCandidates = 16u;

struct LoadSegment {
    uintptr_t start;
    uintptr_t end;
    uint32_t flags;
};

struct ElfView {
    const uint8_t* base;
    LoadSegment loads[kMaxLoadSegments];
    size_t load_count;
    uintptr_t image_span;
};

struct DrawerCandidate {
    uintptr_t offset;
    uintptr_t all_apps_slot;
    uintptr_t home_slot;
    uintptr_t unbox_target;
};

struct OverviewCandidate {
    uintptr_t offset;
    uintptr_t state_slot;
    uintptr_t argument_pool_object;
    uintptr_t shared_pool_object;
    uintptr_t prepare_target;
    uintptr_t publish_target;
    // Static result cache checked before the lazy state initializer in newer
    // snapshots; zero for layouts without that fast path.
    uintptr_t cache_slot;
    uintptr_t epilogue;
};

struct EditingCandidate {
    uintptr_t refresh_offset;
    uintptr_t query_offset;
    uintptr_t return_offset_a;
    uintptr_t return_offset_b;
};

bool AddOverflows(uintptr_t left, uintptr_t right) {
    return right > UINTPTR_MAX - left;
}

bool Contains(const ElfView& view, uintptr_t offset, size_t size,
              uint32_t required_flags, uint32_t forbidden_flags = 0u) {
    if (size == 0u || AddOverflows(offset, size)) return false;
    const uintptr_t end = offset + size;
    for (size_t index = 0u; index < view.load_count; ++index) {
        const LoadSegment& load = view.loads[index];
        if (offset >= load.start && end <= load.end &&
                (load.flags & required_flags) == required_flags &&
                (load.flags & forbidden_flags) == 0u) {
            return true;
        }
    }
    return false;
}

bool ParseElf(const uint8_t* base, ElfView* output) {
    if (base == nullptr || output == nullptr) return false;
    Elf64_Ehdr header{};
    memcpy(&header, base, sizeof(header));
    if (memcmp(header.e_ident, ELFMAG, SELFMAG) != 0 ||
            header.e_ident[EI_CLASS] != ELFCLASS64 ||
            header.e_ident[EI_DATA] != ELFDATA2LSB ||
            header.e_type != ET_DYN || header.e_machine != EM_AARCH64 ||
            header.e_phentsize != sizeof(Elf64_Phdr) ||
            header.e_phnum == 0u || header.e_phnum > 64u ||
            header.e_phoff > 0x1000u ||
            AddOverflows(header.e_phoff,
                         static_cast<uintptr_t>(header.e_phnum) *
                                 sizeof(Elf64_Phdr)) ||
            header.e_phoff +
                    static_cast<uintptr_t>(header.e_phnum) *
                            sizeof(Elf64_Phdr) > 0x1000u) {
        return false;
    }
    ElfView view{};
    view.base = base;
    bool headers_covered = false;
    const uintptr_t headers_end = header.e_phoff +
            static_cast<uintptr_t>(header.e_phnum) * sizeof(Elf64_Phdr);
    for (size_t index = 0u; index < header.e_phnum; ++index) {
        Elf64_Phdr program_header{};
        memcpy(&program_header,
               base + header.e_phoff + index * sizeof(Elf64_Phdr),
               sizeof(program_header));
        if (program_header.p_type != PT_LOAD) continue;
        if (view.load_count >= kMaxLoadSegments ||
                program_header.p_memsz == 0u ||
                AddOverflows(program_header.p_vaddr,
                             program_header.p_memsz)) {
            return false;
        }
        const uintptr_t start = program_header.p_vaddr;
        const uintptr_t end = start + program_header.p_memsz;
        if (end > kMaxImageSpan) return false;
        view.loads[view.load_count++] = {
                start, end, program_header.p_flags};
        if (start == 0u && headers_end <= program_header.p_filesz) {
            headers_covered = true;
        }
        if (end > view.image_span) view.image_span = end;
    }
    if (!headers_covered || view.load_count == 0u || view.image_span == 0u) {
        return false;
    }
    *output = view;
    return true;
}

bool ReadInstruction(const ElfView& view, uintptr_t offset, uint32_t* value) {
    if (value == nullptr ||
            !Contains(view, offset, sizeof(*value), PF_R | PF_X)) {
        return false;
    }
    memcpy(value, view.base + offset, sizeof(*value));
    return true;
}

bool ReadInstructions(const ElfView& view, uintptr_t offset, uint32_t* values,
                      size_t count) {
    return values != nullptr && count != 0u &&
            Contains(view, offset, count * sizeof(*values), PF_R | PF_X) &&
            (memcpy(values, view.base + offset,
                    count * sizeof(*values)) != nullptr);
}

constexpr uint32_t kDartFramePrologue = 0xa9bf79fdu;  // stp x29, x30, [x15, #-16]!

// Visits every word-aligned offset of the executable LOAD segments with at
// least |tail| bytes remaining in that segment. Reads the mapped words
// directly; matchers still bounds-check every multi-word read they perform.
template <typename Visit>
void ForEachExecutableWord(const ElfView& view, size_t tail, Visit visit) {
    for (size_t segment_index = 0u; segment_index < view.load_count;
         ++segment_index) {
        const LoadSegment& load = view.loads[segment_index];
        if ((load.flags & (PF_R | PF_X)) != (PF_R | PF_X)) continue;
        for (uintptr_t offset = (load.start + 3u) & ~uintptr_t{3u};
             offset < load.end && load.end - offset >= tail; offset += 4u) {
            uint32_t instruction = 0u;
            memcpy(&instruction, view.base + offset, sizeof(instruction));
            visit(offset, instruction);
        }
    }
}

// Every Dart callback matcher requires the standard Dart frame prologue as
// its first instruction, so only those entries need the full matcher.
template <typename Visit>
void ForEachDartEntry(const ElfView& view, size_t tail, Visit visit) {
    ForEachExecutableWord(view, tail, [&](uintptr_t offset, uint32_t first) {
        if (first == kDartFramePrologue) visit(offset);
    });
}

bool IsLoadX0FromX0(uint32_t instruction, uintptr_t* byte_offset) {
    if ((instruction & 0xffc003ffu) != 0xf9400000u) return false;
    if (byte_offset != nullptr) {
        *byte_offset = ((instruction >> 10u) & 0xfffu) * 8u;
    }
    return true;
}

bool IsBl(uint32_t instruction) {
    return (instruction & 0xfc000000u) == 0x94000000u;
}

bool DecodeBlTarget(uintptr_t instruction_offset, uint32_t instruction,
                    uintptr_t* target) {
    if (target == nullptr || !IsBl(instruction)) return false;
    int64_t immediate = static_cast<int64_t>(instruction & 0x03ffffffu);
    if ((immediate & (int64_t{1} << 25u)) != 0) {
        immediate -= int64_t{1} << 26u;
    }
    const int64_t signed_target = static_cast<int64_t>(instruction_offset) +
            immediate * 4;
    if (signed_target < 0) return false;
    *target = static_cast<uintptr_t>(signed_target);
    return true;
}

bool DecodeTestBranchTarget(uintptr_t instruction_offset,
                            uint32_t instruction, uintptr_t* target) {
    if (target == nullptr ||
            (instruction & 0xfff8001fu) != 0x36200002u) {
        return false;
    }
    int64_t immediate = static_cast<int64_t>((instruction >> 5u) & 0x3fffu);
    if ((immediate & (int64_t{1} << 13u)) != 0) {
        immediate -= int64_t{1} << 14u;
    }
    const int64_t signed_target = static_cast<int64_t>(instruction_offset) +
            immediate * 4;
    if (signed_target < 0) return false;
    *target = static_cast<uintptr_t>(signed_target);
    return true;
}

bool DecodePoolObject(uint32_t add, uint32_t load, uint32_t register_index,
                      uintptr_t* object_offset) {
    const uint32_t registers = (27u << 5u) | register_index;
    if (object_offset == nullptr ||
            (add & 0xff8003ffu) != (0x91000000u | registers) ||
            (load & 0xffc003ffu) !=
                    (0xf9400000u | (register_index << 5u) |
                     register_index)) {
        return false;
    }
    uintptr_t add_value = (add >> 10u) & 0xfffu;
    if ((add & 0x00400000u) != 0u) add_value <<= 12u;
    *object_offset = add_value +
            static_cast<uintptr_t>((load >> 10u) & 0xfffu) * 8u;
    return *object_offset < 0x1000000u;
}

bool DecodeBranchTarget(uintptr_t instruction_offset, uint32_t instruction,
                        uint32_t opcode, uint32_t mask, uint32_t shift,
                        uint32_t bits, uintptr_t* target) {
    if (target == nullptr || (instruction & mask) != opcode) return false;
    int64_t immediate = static_cast<int64_t>(
            (instruction >> shift) & ((uint32_t{1} << bits) - 1u));
    if ((immediate & (int64_t{1} << (bits - 1u))) != 0) {
        immediate -= int64_t{1} << bits;
    }
    const int64_t signed_target = static_cast<int64_t>(instruction_offset) +
            immediate * 4;
    if (signed_target < 0) return false;
    *target = static_cast<uintptr_t>(signed_target);
    return true;
}

// b.ne <target>
bool DecodeBneTarget(uintptr_t offset, uint32_t instruction, uintptr_t* target) {
    return DecodeBranchTarget(offset, instruction, 0x54000001u, 0xff00001fu,
                              5u, 19u, target);
}

// b <target>
bool DecodeBTarget(uintptr_t offset, uint32_t instruction, uintptr_t* target) {
    return DecodeBranchTarget(offset, instruction, 0x14000000u, 0xfc000000u,
                              0u, 26u, target);
}

// Newer snapshots guard the lazy state initializer and the prepare call with a
// static result cache compared against null (x22). Both paths join at the
// argument reload before the unchanged publish call. Prove this exact shape:
//   ldr x0, [x26, #0x78]; ldr x0, [x0, #cache]; cmp w0, w22; b.ne join
//   ... lazy state check, unbox, prepare ...; mov x1, x0; b reload
//   join: mov x1, x0
//   reload: ...
// |guard| indexes the first `ldr x0, [x26, #0x78]`; returns the state slot,
// cache slot, unbox/prepare targets and the reload index.
bool MatchCachedOverviewInit(const ElfView& view, uintptr_t offset,
                             const uint32_t* code, size_t guard,
                             uintptr_t unbox_target, uintptr_t* state_slot,
                             uintptr_t* cache_slot, uintptr_t* prepare,
                             size_t* reload) {
    const size_t i = guard;
    uintptr_t unbox = 0u;
    uintptr_t join = 0u;
    uintptr_t resume = 0u;
    if (code[i] != 0xf9403f40u || !IsLoadX0FromX0(code[i + 1u], cache_slot) ||
            *cache_slot == 0u || code[i + 2u] != 0x6b16001fu ||
            !DecodeBneTarget(offset + (i + 3u) * 4u, code[i + 3u], &join) ||
            join != offset + (i + 18u) * 4u ||
            code[i + 4u] != 0xf9403f40u ||
            !IsLoadX0FromX0(code[i + 5u], state_slot) ||
            *state_slot == 0u || *state_slot == *cache_slot ||
            code[i + 6u] != 0xf9402370u || code[i + 7u] != 0x6b10001fu ||
            code[i + 8u] != 0x54000061u ||
            (code[i + 9u] & 0xffc003ffu) != 0xf9400362u ||
            !DecodeBlTarget(offset + (i + 10u) * 4u, code[i + 10u], &unbox) ||
            unbox != unbox_target || code[i + 13u] != 0xf90001f0u ||
            code[i + 14u] != 0xf9402b64u ||
            !DecodeBlTarget(offset + (i + 15u) * 4u, code[i + 15u], prepare) ||
            !Contains(view, *prepare, sizeof(uint32_t), PF_R | PF_X) ||
            code[i + 16u] != 0xaa0003e1u ||
            !DecodeBTarget(offset + (i + 17u) * 4u, code[i + 17u], &resume) ||
            resume != offset + (i + 19u) * 4u ||
            code[i + 18u] != 0xaa0003e1u) {
        return false;
    }
    *reload = i + 19u;
    return true;
}

bool MatchDrawer(const ElfView& view, uintptr_t offset,
                 DrawerCandidate* candidate) {
    uint32_t code[35]{};
    if (candidate == nullptr || !ReadInstructions(view, offset, code, 35u) ||
            code[0] != 0xa9bf79fdu || code[1] != 0xaa0f03fdu ||
            code[2] != 0xd10021efu || code[3] != 0xf81f83a2u ||
            code[4] != 0xf9403f40u || code[6] != 0xf9402370u ||
            code[7] != 0x6b10001fu || code[8] != 0x54000081u ||
            code[12] != 0xaa0003e1u || code[13] != 0xf85f83a0u ||
            code[14] != 0x6b01001fu || code[15] != 0x54000200u ||
            code[16] != 0xf9403f40u || code[18] != 0xf9402370u ||
            code[19] != 0x6b10001fu || code[20] != 0x54000081u ||
            code[24] != 0xf85f83a1u || code[25] != 0x6b00003fu ||
            code[26] != 0x910082d0u || code[27] != 0x9100c2d1u ||
            code[28] != 0x9a911202u || code[29] != 0xaa0203e0u ||
            code[30] != 0x14000002u || code[31] != 0x9100c2c0u ||
            code[32] != 0xaa1d03efu || code[33] != 0xa8c179fdu ||
            code[34] != 0xd65f03c0u) {
        return false;
    }
    uintptr_t all_apps = 0u;
    uintptr_t home = 0u;
    uintptr_t first_call = 0u;
    uintptr_t second_call = 0u;
    if (!IsLoadX0FromX0(code[5], &all_apps) ||
            !IsLoadX0FromX0(code[17], &home) ||
            all_apps != home + 0x10u || home == 0u ||
            !DecodeBlTarget(offset + 11u * 4u, code[11], &first_call) ||
            !DecodeBlTarget(offset + 23u * 4u, code[23], &second_call) ||
            first_call != second_call ||
            !Contains(view, first_call, sizeof(uint32_t), PF_R | PF_X)) {
        return false;
    }
    *candidate = {offset, all_apps, home, first_call};
    return true;
}

bool MatchTransition(const ElfView& view, uintptr_t offset,
                     uintptr_t unbox_target) {
    uint32_t code[12]{};
    uintptr_t branch_target = 0u;
    uintptr_t call_target = 0u;
    uintptr_t ignored_slot = 0u;
    return ReadInstructions(view, offset, code, 12u) &&
            code[0] == 0xa9bf79fdu && code[1] == 0xaa0f03fdu &&
            code[2] == 0xd10041efu && code[3] == 0xf81f83a1u &&
            DecodeTestBranchTarget(offset + 4u * 4u, code[4],
                                   &branch_target) &&
            branch_target >= offset + 0x100u &&
            branch_target <= offset + 0x300u && code[5] == 0xf9403f40u &&
            IsLoadX0FromX0(code[6], &ignored_slot) &&
            code[7] == 0xf9402370u && code[8] == 0x6b10001fu &&
            code[9] == 0x54000061u && code[10] == 0xf9403362u &&
            DecodeBlTarget(offset + 11u * 4u, code[11], &call_target) &&
            call_target == unbox_target;
}

constexpr uint32_t kDartRestoreFrame = 0xaa1d03efu;
constexpr uint32_t kDartPopFrame = 0xa8c179fdu;
constexpr uint32_t kDartReturn = 0xd65f03c0u;
constexpr uint32_t kDartReturnX22 = 0xaa1603e0u;

bool IsDartReturnEpilogue(const ElfView& view, uintptr_t offset,
                          uint32_t first) {
    uint32_t code[4]{};
    return ReadInstructions(view, offset, code, 4u) && code[0] == first &&
            code[1] == kDartRestoreFrame && code[2] == kDartPopFrame &&
            code[3] == kDartReturn;
}

bool FindUniqueDrawerCallerEpilogue(
        const ElfView& view, uintptr_t transition, uintptr_t* result) {
    if (result == nullptr) return false;
    constexpr uint32_t kCallerPrefix[] = {
            0xa9bf79fdu, 0xaa0f03fdu, 0xf9400fa0u, 0xb8417001u,
            0x8b1c8021u, 0xb840f020u, 0x8b1c8000u, 0xaa0003e1u,
            0xf9400ba2u};
    size_t direct_call_count = 0u;
    size_t valid_caller_count = 0u;
    uintptr_t match = 0u;
    ForEachExecutableWord(view, sizeof(uint32_t),
                          [&](uintptr_t cursor, uint32_t instruction) {
        uintptr_t target = 0u;
        if (!DecodeBlTarget(cursor, instruction, &target) ||
                target != transition) {
            return;
        }
        ++direct_call_count;
        if (cursor < sizeof(kCallerPrefix)) return;
        const uintptr_t caller = cursor - sizeof(kCallerPrefix);
        uint32_t prefix[sizeof(kCallerPrefix) / sizeof(uint32_t)]{};
        if (!ReadInstructions(
                    view, caller, prefix,
                    sizeof(prefix) / sizeof(prefix[0])) ||
                memcmp(prefix, kCallerPrefix, sizeof(prefix)) != 0 ||
                !IsDartReturnEpilogue(
                        view, cursor + sizeof(uint32_t),
                        kDartReturnX22)) {
            return;
        }
        ++valid_caller_count;
        match = cursor + sizeof(uint32_t);
    });
    if (direct_call_count != 1u || valid_caller_count != 1u) return false;
    *result = match;
    return true;
}

bool MatchCachedOverviewEnter(const ElfView& view, uintptr_t offset,
                              uintptr_t unbox_target,
                              OverviewCandidate* candidate) {
    uint32_t code[35]{};
    uintptr_t state = 0u;
    uintptr_t cache = 0u;
    uintptr_t prepare = 0u;
    uintptr_t argument = 0u;
    uintptr_t shared = 0u;
    uintptr_t publish = 0u;
    size_t reload = 0u;
    if (candidate == nullptr || !ReadInstructions(view, offset, code, 35u) ||
            code[0] != 0xa9bf79fdu || code[1] != 0xaa0f03fdu ||
            code[2] != 0xd10041efu || code[3] != 0xaa0103e2u ||
            code[4] != 0xf81f83a1u ||
            !MatchCachedOverviewInit(view, offset, code, 5u, unbox_target,
                                     &state, &cache, &prepare, &reload) ||
            reload != 24u || code[24] != 0xf85f83a2u ||
            !DecodePoolObject(code[25], code[26], 3u, &argument) ||
            !DecodePoolObject(code[27], code[28], 5u, &shared) ||
            (code[29] & 0xffc003ffu) != 0xf9400364u ||
            !DecodeBlTarget(offset + 30u * 4u, code[30], &publish) ||
            !Contains(view, publish, sizeof(uint32_t), PF_R | PF_X) ||
            code[31] != kDartReturnX22 || code[32] != kDartRestoreFrame ||
            code[33] != kDartPopFrame || code[34] != kDartReturn) {
        return false;
    }
    *candidate = {offset, state, argument, shared, prepare, publish, cache,
                  offset + 31u * 4u};
    return true;
}

bool MatchOverviewEnter(const ElfView& view, uintptr_t offset,
                        uintptr_t unbox_target,
                        OverviewCandidate* candidate) {
    if (MatchCachedOverviewEnter(view, offset, unbox_target, candidate)) {
        return true;
    }
    uint32_t code[29]{};
    uintptr_t state_slot = 0u;
    uintptr_t unbox = 0u;
    uintptr_t argument = 0u;
    uintptr_t shared = 0u;
    uintptr_t prepare = 0u;
    uintptr_t publish = 0u;
    if (candidate == nullptr || !ReadInstructions(view, offset, code, 29u) ||
            code[0] != 0xa9bf79fdu || code[1] != 0xaa0f03fdu ||
            code[2] != 0xd10041efu || code[3] != 0xaa0103e2u ||
            code[4] != 0xf81f83a1u || code[5] != 0xf9403f40u ||
            !IsLoadX0FromX0(code[6], &state_slot) ||
            code[7] != 0xf9402370u || code[8] != 0x6b10001fu ||
            code[9] != 0x54000061u ||
            !DecodeBlTarget(offset + 11u * 4u, code[11], &unbox) ||
            unbox != unbox_target || code[14] != 0xf90001f0u ||
            code[15] != 0xf9402b64u ||
            !DecodeBlTarget(offset + 16u * 4u, code[16], &prepare) ||
            code[17] != 0xaa0003e1u || code[18] != 0xf85f83a2u ||
            !DecodePoolObject(code[19], code[20], 3u, &argument) ||
            !DecodePoolObject(code[21], code[22], 5u, &shared) ||
            argument + 8u != shared || code[23] != 0xf9438364u ||
            !DecodeBlTarget(offset + 24u * 4u, code[24], &publish) ||
            code[25] != 0xaa1603e0u || code[26] != 0xaa1d03efu ||
            code[27] != 0xa8c179fdu || code[28] != 0xd65f03c0u) {
        // Newer AOT snapshots retain the same state/animation call graph but
        // insert two pool loads and use relocated field offsets. Keep the
        // structural ABI checks while allowing those compiler-generated
        // immediates to move.
        uintptr_t modern_state = 0u;
        if (code[0] != 0xa9bf79fdu || code[1] != 0xaa0f03fdu ||
                code[2] != 0xd10041efu || code[3] != 0xaa0103e2u ||
                code[4] != 0xf81f83a1u || code[5] != 0xf9403f40u ||
                !IsLoadX0FromX0(code[6], &modern_state) ||
                code[7] != 0xf9402370u || code[8] != 0x6b10001fu ||
                code[9] != 0x54000061u || !DecodeBlTarget(
                        offset + 11u * 4u, code[11], &unbox) ||
                unbox != unbox_target || code[14] != 0xf90001f0u ||
                code[15] != 0xf9402b64u ||
                !DecodeBlTarget(offset + 16u * 4u, code[16], &prepare) ||
                code[17] != 0xaa0003e1u || code[18] != 0xf85f83a2u ||
                !DecodePoolObject(code[19], code[20], 3u, &argument) ||
                !DecodePoolObject(code[21], code[22], 5u, &shared) ||
                (code[23] & 0xffc003ffu) != 0xf9400364u ||
                !DecodeBlTarget(offset + 24u * 4u, code[24], &publish) ||
                code[25] != 0xaa1603e0u ||
                code[26] != 0xaa1d03efu || code[27] != 0xa8c179fdu ||
                code[28] != 0xd65f03c0u) {
            return false;
        }
        *candidate = {offset, modern_state, argument, shared, prepare,
                      publish, 0u, offset + 25u * 4u};
        return true;
    }
    *candidate = {offset, state_slot, argument, shared, prepare, publish, 0u,
                  offset + 25u * 4u};
    return true;
}

bool MatchCachedOverviewExit(const ElfView& view, uintptr_t offset,
                             uintptr_t unbox_target,
                             OverviewCandidate* candidate) {
    uint32_t code[50]{};
    uintptr_t state = 0u;
    uintptr_t cache = 0u;
    uintptr_t prepare = 0u;
    uintptr_t shared = 0u;
    uintptr_t publish = 0u;
    size_t reload = 0u;
    if (candidate == nullptr || !ReadInstructions(view, offset, code, 50u) ||
            code[0] != 0xa9bf79fdu || code[1] != 0xaa0f03fdu ||
            code[2] != 0xd10041efu || code[3] != 0xb8413080u ||
            code[4] != 0xb841f081u || code[5] != 0x8b1c8021u ||
            // Optional argument selection stores the final value at fp-8.
            code[19] != 0xf81f83a5u ||
            !MatchCachedOverviewInit(view, offset, code, 20u, unbox_target,
                                     &state, &cache, &prepare, &reload) ||
            reload != 39u || code[39] != 0xf85f83a5u ||
            !DecodePoolObject(code[40], code[41], 2u, &shared) ||
            (code[44] & 0xffc003ffu) != 0xf9400364u ||
            !DecodeBlTarget(offset + 45u * 4u, code[45], &publish) ||
            !Contains(view, publish, sizeof(uint32_t), PF_R | PF_X) ||
            code[46] != kDartReturnX22 || code[47] != kDartRestoreFrame ||
            code[48] != kDartPopFrame || code[49] != kDartReturn) {
        return false;
    }
    *candidate = {offset, state, 0u, shared, prepare, publish, cache,
                  offset + 46u * 4u};
    return true;
}

bool MatchOverviewExit(const ElfView& view, uintptr_t offset,
                       uintptr_t unbox_target,
                       OverviewCandidate* candidate) {
    if (MatchCachedOverviewExit(view, offset, unbox_target, candidate)) {
        return true;
    }
    uint32_t code[44]{};
    uintptr_t state_slot = 0u;
    uintptr_t unbox = 0u;
    uintptr_t shared = 0u;
    uintptr_t prepare = 0u;
    uintptr_t publish = 0u;
    if (candidate == nullptr || !ReadInstructions(view, offset, code, 44u) ||
            code[0] != 0xa9bf79fdu || code[1] != 0xaa0f03fdu ||
            code[2] != 0xd10041efu || code[3] != 0xb8413080u ||
            code[4] != 0xb841f081u || code[5] != 0x8b1c8021u ||
            code[20] != 0xf9403f40u ||
            !IsLoadX0FromX0(code[21], &state_slot) ||
            code[22] != 0xf9402370u || code[23] != 0x6b10001fu ||
            code[24] != 0x54000061u ||
            !DecodeBlTarget(offset + 26u * 4u, code[26], &unbox) ||
            unbox != unbox_target || code[29] != 0xf90001f0u ||
            code[30] != 0xf9402b64u ||
            !DecodeBlTarget(offset + 31u * 4u, code[31], &prepare) ||
            code[32] != 0xaa0003e1u || code[33] != 0xf85f83a5u ||
            !DecodePoolObject(code[34], code[35], 2u, &shared) ||
            code[38] != 0xf9438364u ||
            !DecodeBlTarget(offset + 39u * 4u, code[39], &publish) ||
            code[40] != 0xaa1603e0u || code[41] != 0xaa1d03efu ||
            code[42] != 0xa8c179fdu || code[43] != 0xd65f03c0u) {
        // 6144's exit callback has a longer state-index preamble. Its
        // animation tail remains uniquely identifiable by the same unbox,
        // prepare/publish and pool-object relationships.
        uintptr_t modern_unbox = 0u;
        uintptr_t modern_prepare = 0u;
        uintptr_t modern_publish = 0u;
        uintptr_t modern_state = 0u;
        uintptr_t modern_shared = 0u;
        if (code[0] != 0xa9bf79fdu || code[1] != 0xaa0f03fdu ||
                code[2] != 0xd10041efu || code[3] != 0xb8413080u ||
                code[4] != 0xb841f081u || code[5] != 0x8b1c8021u ||
                !IsLoadX0FromX0(code[21], &modern_state) ||
                code[22] != 0xf9402370u || code[23] != 0x6b10001fu ||
                code[24] != 0x54000061u ||
                !DecodeBlTarget(offset + 26u * 4u, code[26], &modern_unbox) ||
                !(modern_unbox == unbox_target ||
                  (unbox_target >= 0x3cu &&
                   modern_unbox == unbox_target - 0x3cu)) ||
                code[29] != 0xf90001f0u ||
                code[30] != 0xf9402b64u ||
                !DecodeBlTarget(offset + 31u * 4u, code[31], &modern_prepare) ||
                code[32] != 0xaa0003e1u ||
                (code[33] & 0xffffffe0u) != 0xf85f83a0u ||
                !DecodePoolObject(code[34], code[35], 2u, &modern_shared) ||
                (code[38] & 0xffc003ffu) != 0xf9400364u ||
                !DecodeBlTarget(offset + 39u * 4u, code[39], &modern_publish) ||
                code[40] != 0xaa1603e0u || code[41] != 0xaa1d03efu ||
                code[42] != 0xa8c179fdu || code[43] != 0xd65f03c0u) {
            return false;
        }
        *candidate = {offset, modern_state, 0u, modern_shared,
                      modern_prepare, modern_publish, 0u, offset + 40u * 4u};
        return true;
    }
    *candidate = {offset, state_slot, 0u, shared, prepare, publish, 0u,
                  offset + 40u * 4u};
    return true;
}

bool SameOverviewFamily(const OverviewCandidate& enter,
                        const OverviewCandidate& exit) {
    return enter.state_slot != 0u &&
            enter.state_slot == exit.state_slot &&
            enter.shared_pool_object != 0u &&
            enter.shared_pool_object == exit.shared_pool_object &&
            enter.prepare_target != 0u &&
            enter.prepare_target == exit.prepare_target &&
            enter.publish_target != 0u &&
            enter.publish_target == exit.publish_target &&
            enter.cache_slot == exit.cache_slot;
}

bool SelectOverviewPair(const OverviewCandidate* enters, size_t enter_count,
                        const OverviewCandidate* exits, size_t exit_count,
                        OverviewCandidate* selected_enter,
                        OverviewCandidate* selected_exit) {
    if (enters == nullptr || exits == nullptr || selected_enter == nullptr ||
            selected_exit == nullptr || enter_count == 0u ||
            exit_count == 0u || enter_count > kMaxOverviewCandidates ||
            exit_count > kMaxOverviewCandidates) {
        return false;
    }
    if (enter_count == 1u && exit_count == 1u &&
            SameOverviewFamily(enters[0], exits[0])) {
        *selected_enter = enters[0];
        *selected_exit = exits[0];
        return true;
    }

    // Recent Dart AOT snapshots emit two otherwise identical enter callbacks
    // from adjacent pool objects. The callback for entering Overview uses the
    // upper object; its lower adjacent sibling is the complementary callback.
    // Require that pairing in addition to the unique exit callback's state,
    // shared object, and prepare/publish targets. This keeps selection dynamic
    // while failing closed for unrelated or multiply paired callback families.
    size_t pair_count = 0u;
    OverviewCandidate resolved_enter{};
    OverviewCandidate resolved_exit{};
    for (size_t exit_index = 0u; exit_index < exit_count; ++exit_index) {
        for (size_t enter_index = 0u; enter_index < enter_count;
             ++enter_index) {
            const OverviewCandidate& enter = enters[enter_index];
            const OverviewCandidate& exit = exits[exit_index];
            if (!SameOverviewFamily(enter, exit) ||
                    enter.argument_pool_object < sizeof(uint64_t)) {
                continue;
            }
            size_t lower_sibling_count = 0u;
            for (size_t sibling_index = 0u; sibling_index < enter_count;
                 ++sibling_index) {
                if (sibling_index == enter_index) continue;
                const OverviewCandidate& sibling = enters[sibling_index];
                if (SameOverviewFamily(sibling, exit) &&
                        sibling.argument_pool_object <=
                                UINTPTR_MAX - sizeof(uint64_t) &&
                        sibling.argument_pool_object + sizeof(uint64_t) ==
                                enter.argument_pool_object) {
                    ++lower_sibling_count;
                }
            }
            if (lower_sibling_count != 1u) continue;
            ++pair_count;
            resolved_enter = enter;
            resolved_exit = exit;
        }
    }
    if (pair_count != 1u) return false;
    *selected_enter = resolved_enter;
    *selected_exit = resolved_exit;
    return true;
}

bool MatchEditingQuery(const ElfView& view, uintptr_t offset) {
    uint32_t code[16]{};
    if (ReadInstructions(view, offset, code, 16u) &&
            code[0] == 0xa9bf79fdu && code[1] == 0xaa0f03fdu &&
            code[2] == 0xd10041efu && code[3] == 0xf81f83a1u &&
            code[4] == 0xf9403f40u && code[5] == 0xf95ae800u &&
            code[6] == 0x6b16001fu && code[7] == 0x540001a1u &&
            code[8] == 0xf9403f40u && code[9] == 0xf94d9400u &&
            code[10] == 0xf9402370u && code[11] == 0x6b10001fu &&
            code[12] == 0x54000061u &&
            (code[13] & 0xffc003ffu) == 0xf9400362u &&
            IsBl(code[14]) && code[15] == 0x91403b70u) {
        return true;
    }
    // 6144 changes only the two field-load immediates and the final add
    // immediate in this tiny query; the compare/branch/call ABI is stable.
    const bool modern = ReadInstructions(view, offset, code, 16u) &&
            code[0] == 0xa9bf79fdu && code[1] == 0xaa0f03fdu &&
            code[2] == 0xd10041efu && code[3] == 0xf81f83a1u &&
            (code[4] & 0xffc00000u) == 0xf9400000u &&
            code[6] == 0x6b16001fu && code[7] == 0x540001a1u &&
            code[8] == 0xf9403f40u &&
            (code[9] & 0xffc00000u) == 0xf9400000u &&
            code[10] == 0xf9402370u && code[11] == 0x6b10001fu &&
            code[12] == 0x54000061u && IsBl(code[14]);
    return modern;
}

struct HomeSurfaceLayout {
    uintptr_t notify_offset;
    uintptr_t refresh_offset;
    uintptr_t inactive_epilogue;
    uintptr_t published_epilogue;
    uint32_t code_size;
    uint32_t interactable_offset;
    uint32_t type_from_offset;
};

bool MatchNotifyBackStatus(const ElfView& view, uintptr_t offset,
                           HomeSurfaceLayout* layout) {
    uint32_t code[63]{};
    uintptr_t target = 0u;
    if (layout == nullptr ||
            !ReadInstructions(view, offset, code, 63u) ||
            code[0] != 0xa9bf79fdu || code[1] != 0xaa0f03fdu ||
            code[2] != 0xd100a1efu || code[3] != 0xf81f83a1u) {
        return false;
    }
    const bool legacy = code[4] == 0xd28000a1u && IsBl(code[5]) &&
            code[53] == 0xaa1603e0u && code[54] == 0xaa1d03efu &&
            code[55] == 0xa8c179fdu && code[56] == 0xd65f03c0u &&
            code[60] == 0xf85f83a1u &&
            DecodeBlTarget(offset + 61u * 4u, code[61], &target) &&
            code[62] == 0xaa0003e1u;
    const bool compact = !legacy && code[4] == 0xd2800061u && IsBl(code[5]) &&
            code[45] == 0xaa1603e0u && code[46] == 0xaa1d03efu &&
            code[47] == 0xa8c179fdu && code[48] == 0xd65f03c0u &&
            code[50] == 0xf85f83a1u &&
            DecodeBlTarget(offset + 51u * 4u, code[51], &target) &&
            code[52] == 0xaa0003e1u;
    if ((!legacy && !compact) ||
            !Contains(view, target, 2u * sizeof(uint32_t), PF_R | PF_X)) {
        return false;
    }
    uint32_t refresh_prefix[2]{};
    if (!ReadInstructions(view, target, refresh_prefix, 2u) ||
            refresh_prefix[0] != 0xa9bf79fdu ||
            refresh_prefix[1] != 0xaa0f03fdu) {
        return false;
    }
    *layout = {};
    layout->notify_offset = offset;
    layout->refresh_offset = target;
    layout->inactive_epilogue = offset + (legacy ? 53u : 45u) * 4u;
    layout->published_epilogue = offset + (legacy ? 109u : 107u) * 4u;
    layout->code_size = (legacy ? 113u : 111u) * 4u;
    layout->interactable_offset = legacy ? 27u : 19u;
    layout->type_from_offset = legacy ? 31u : 23u;
    return true;
}

bool MatchHomeSurfacePublication(const ElfView& view, HomeSurfaceLayout* layout) {
    // This native String equality fast path independently proves the layout
    // read by the observer: tagged OneByteString CID 94, Smi length at +7,
    // bytes at +15. A changed Dart ABI must not leave a guessed heap reader.
    constexpr uint32_t string_layout[] = {
            0xf94005e0u, 0xf94001e1u, 0xeb01001fu, 0x540002e0u,
            0x36000281u, 0xf85ff030u, 0xd34c7e10u, 0xf1017a1fu,
            0x54000281u, 0xf8407002u, 0xf8407030u, 0xeb10005fu,
            0x54000181u, 0x9341fc42u, 0x91001c42u, 0x9343fc42u,
            0x91003c00u, 0x91003c21u};
    if (layout == nullptr) return false;
    const uintptr_t notify = layout->notify_offset;
    const bool legacy = layout->interactable_offset == 27u;
    uint32_t code[113]{};
    uintptr_t first_equals = 0u;
    uintptr_t second_equals = 0u;
    uintptr_t type_from = 0u;
    uintptr_t publish = 0u;
    if (!ReadInstructions(view, notify, code, layout->code_size / 4u)) return false;
    if (legacy) {
        if (code[3] != 0xf81f83a1u || code[7] != 0xf81f03a0u ||
                code[8] != 0xb800f001u ||
                code[49] != 0xf85f03a2u || code[50] != 0xb8413040u ||
                code[51] != 0x8b1c8000u || code[52] != 0x362000a0u ||
                !IsDartReturnEpilogue(view, notify + 53u * 4u, kDartReturnX22) ||
                code[62] != 0xaa0003e1u || code[63] != 0xf85f03a0u ||
                code[64] != 0xb801b001u || code[65] != 0xaa0103e2u ||
                code[66] != 0xf85f83a1u ||
                !DecodeBlTarget(notify + 67u * 4u, code[67], &type_from) ||
                code[68] != 0xaa0003e1u || code[69] != 0xf85f03a2u ||
                code[70] != 0xb801f040u ||
                !DecodeBlTarget(notify + 80u * 4u, code[80], &first_equals) ||
                !DecodeBlTarget(notify + 88u * 4u, code[88], &second_equals) ||
                first_equals != second_equals ||
                !Contains(view, first_equals, sizeof(string_layout), PF_R | PF_X) ||
                memcmp(view.base + first_equals, string_layout, sizeof(string_layout)) != 0 ||
                code[103] != 0xf85f03a0u || code[104] != 0xb841b001u ||
                code[105] != 0x8b1c8021u || code[106] != 0xb841f002u ||
                code[107] != 0x8b1c8042u ||
                !DecodeBlTarget(notify + 108u * 4u, code[108], &publish) ||
                !Contains(view, type_from, 4u, PF_R | PF_X) ||
                !Contains(view, publish, 4u, PF_R | PF_X) ||
                !IsDartReturnEpilogue(view, notify + 109u * 4u, kDartReturnX22)) {
            return false;
        }
    } else {
        if (code[3] != 0xf81f83a1u || code[7] != 0xf81f03a0u ||
                code[8] != 0xb800f001u ||
                code[26] != 0xb8427001u || code[27] != 0x8b1c8021u ||
                code[28] != 0x362002a1u ||
                !IsDartReturnEpilogue(view, notify + 45u * 4u, kDartReturnX22) ||
                code[52] != 0xaa0003e1u || code[53] != 0xf85f03a0u ||
                code[54] != 0xb8013001u || code[55] != 0xaa0103e2u ||
                code[56] != 0xf85f83a1u ||
                !DecodeBlTarget(notify + 57u * 4u, code[57], &type_from) ||
                code[58] != 0xaa0003e1u || code[59] != 0xf85f03a2u ||
                code[60] != 0xb8017040u ||
                !DecodeBlTarget(notify + 70u * 4u, code[70], &first_equals) ||
                !DecodeBlTarget(notify + 78u * 4u, code[78], &second_equals) ||
                first_equals != second_equals ||
                !Contains(view, first_equals, sizeof(string_layout), PF_R | PF_X) ||
                memcmp(view.base + first_equals, string_layout, sizeof(string_layout)) != 0 ||
                code[101] != 0xf85f03a0u || code[102] != 0xb8413001u ||
                code[103] != 0x8b1c8021u || code[104] != 0xb8417002u ||
                code[105] != 0x8b1c8042u ||
                !DecodeBlTarget(notify + 106u * 4u, code[106], &publish) ||
                !Contains(view, type_from, 4u, PF_R | PF_X) ||
                !Contains(view, publish, 4u, PF_R | PF_X) ||
                !IsDartReturnEpilogue(view, notify + 107u * 4u, kDartReturnX22)) {
            return false;
        }
    }
    return true;
}

void Increment(uint32_t* value) {
    if (value != nullptr && *value != UINT32_MAX) ++*value;
}


bool DecodeFrameAccess(uint32_t instruction, uint32_t opcode, intptr_t* offset) {
    if ((instruction & 0xffe00fffu) != opcode) return false;
    intptr_t immediate = (instruction >> 12u) & 0x1ffu;
    if ((immediate & 0x100) != 0) immediate -= 0x200;
    if (immediate >= 0 || immediate < -0x100 || (immediate & 7) != 0) return false;
    *offset = immediate;
    return true;
}

bool DecodeActionBranch(uintptr_t address, uint32_t instruction, uintptr_t* target) {
    if ((instruction & 0xfff8001fu) != 0x37200000u) return false; // tbnz w0, #4
    int64_t immediate = (instruction >> 5u) & 0x3fffu;
    if ((immediate & 0x2000) != 0) immediate -= 0x4000;
    const int64_t result = static_cast<int64_t>(address) + immediate * 4;
    if (result < 0) return false;
    *target = static_cast<uintptr_t>(result);
    return true;
}

bool MatchCtsAction(const ElfView& view, uintptr_t entry, uintptr_t allocator,
                    uintptr_t await) {
    uint32_t c[57]{};
    uintptr_t target = 0u, initializer = 0u, wrapper = 0u;
    if (!ReadInstructions(view, entry, c, 57u)
            || c[0] != 0xa9bf79fdu || c[1] != 0xaa0f03fdu
            || c[2] != 0xd100a1efu || c[3] != 0xf81f83b6u
            || c[4] != 0xf81f03a1u || c[5] != 0xd2800041u
            || !DecodeBlTarget(entry + 24u, c[6], &target) || target != allocator
            || c[7] != 0xaa0003e1u || c[8] != 0xf85f03a0u
            || c[9] != 0xf81e83a1u || c[10] != 0xb800f020u
            || c[11] != 0xf9402f60u
            || !DecodeBlTarget(entry + 48u, c[12], &initializer)
            || c[13] != 0xf85e83a2u || c[14] != 0xb840f040u
            || c[15] != 0x8b1c8000u || c[16] != 0xf85ff001u
            || c[17] != 0xd34c7c21u
            || !DecodePoolObject(c[18], c[19], 16u, &target)
            || c[20] != 0xa90001f0u || c[21] != 0xaa0103e0u
            || c[22] != 0xaa0003feu || c[23] != 0xf87e7abeu
            || c[24] != 0xd63f03c0u || c[25] != 0x36200260u
            || c[44] != 0xf85e83a2u
            || !DecodeBlTarget(entry + 180u, c[45], &wrapper)
            || c[46] != 0xaa0003e1u || c[47] != 0xf81f03a1u
            || !DecodeBlTarget(entry + 192u, c[48], &target) || target != await)
        return false;
    // The admitted CTS branch reaches Xiaomi's existing no-argument boolean
    // FRB operation, with the same async initializer and normal return owner.
    uint32_t w[8]{};
    return ReadInstructions(view, wrapper, w, 8u)
            && w[0] == 0xa9bf79fdu && w[1] == 0xaa0f03fdu
            && w[2] == 0xd10021efu && w[3] == 0xf81f83b6u
            && (w[4] & 0xffc003ffu) == 0xf9400360u
            && DecodeBlTarget(wrapper + 20u, w[5], &target) && target == initializer
            && IsBl(w[6]) && (w[7] & 0xfc000000u) == 0x14000000u;
}

bool MatchContextualAction(const ElfView& view, uintptr_t site,
                           ContextualActionSite* output) {
    if (site < 28u) return false;
    uint32_t c[18]{};
    intptr_t context_slot = 0, result_slot = 0, repeated_slot = 0;
    uintptr_t getter = 0u, await = 0u, branch = 0u, none_pool = 0u;
    if (!ReadInstructions(view, site - 28u, c, 18u)
            || !DecodeFrameAccess(c[0], 0xf84003a2u, &context_slot)
            || c[1] != 0xb840f041u || c[2] != 0x8b1c8021u
            || !DecodeBlTarget(site - 16u, c[3], &getter)
            || c[4] != 0xaa0003e1u
            || !DecodeFrameAccess(c[5], 0xf80003a1u, &result_slot)
            || !DecodeBlTarget(site - 4u, c[6], &await)
            || c[7] != 0xaa0003e1u
            || !DecodeFrameAccess(c[8], 0xf80003a1u, &repeated_slot)
            || repeated_slot != result_slot || result_slot == context_slot
            || c[9] != 0xf85ff020u || c[10] != 0xd34c7c00u
            || !DecodePoolObject(c[11], c[12], 16u, &none_pool)
            || c[13] != 0xa90005f0u || c[14] != 0xaa0003feu
            || c[15] != 0xf87e7abeu || c[16] != 0xd63f03c0u
            || !DecodeActionBranch(site + 40u, c[17], &branch)
            || branch <= site + 40u || branch > site + 0x200u) return false;
    uint32_t b[19]{};
    uintptr_t cts_pool = 0u, cts = 0u, non_cts = 0u, target = 0u;
    if (!ReadInstructions(view, branch, b, 19u)
            || !DecodeFrameAccess(b[0], 0xf84003a1u, &repeated_slot)
            || repeated_slot != result_slot
            || b[1] != 0xf85ff020u || b[2] != 0xd34c7c00u
            || !DecodePoolObject(b[3], b[4], 16u, &cts_pool)
            || cts_pool == none_pool
            || b[5] != 0xa90005f0u || b[6] != 0xaa0003feu
            || b[7] != 0xf87e7abeu || b[8] != 0xd63f03c0u
            || !DecodeActionBranch(branch + 36u, b[9], &non_cts)
            || non_cts != branch + 76u
            || !DecodeFrameAccess(b[10], 0xf84003a2u, &repeated_slot)
            || repeated_slot != context_slot
            || b[11] != 0xb840f041u || b[12] != 0x8b1c8021u
            || !DecodeBlTarget(branch + 52u, b[13], &cts)
            || b[14] != 0xaa0003e1u
            || !DecodeBlTarget(branch + 64u, b[16], &target) || target != await
            || b[17] != 0xaa1603e0u || (b[18] & 0xfc000000u) != 0x14000000u)
        return false;
    uint32_t g[13]{};
    uintptr_t allocator = 0u;
    if (!ReadInstructions(view, getter, g, 13u)
            || g[0] != 0xa9bf79fdu || g[1] != 0xaa0f03fdu
            || (g[2] & 0xffc003ffu) != 0xd10001efu
            || g[3] != 0xf81f83b6u || g[5] != 0xd2800061u
            || !DecodeBlTarget(getter + 24u, g[6], &allocator)
            || g[7] != 0xaa0003e1u || g[10] != 0xb800f020u
            || (g[11] & 0xffc003ffu) != 0xf9400360u
            || !IsBl(g[12]) || !MatchCtsAction(view, cts, allocator, await)) return false;
    // Bind the frame reader to the async caller that captured this exact
    // NavLongPress argument in its context before the lookup and await.
    uint32_t callers = 0u;
    for (uintptr_t entry = site > 0x800u ? site - 0x800u : 0u;
         entry + 116u < site; entry += 4u) {
        uint32_t p[29]{};
        intptr_t captured = 0;
        if (!ReadInstructions(view, entry, p, 29u)
                || p[0] != 0xa9bf79fdu || p[1] != 0xaa0f03fdu
                || (p[2] & 0xffc003ffu) != 0xd10001efu
                || p[3] != 0xf81f83b6u
                || p[5] != 0xb8413080u || p[6] != 0xb841f082u
                || p[7] != 0x8b1c8042u || p[21] != 0xd2800041u
                || !DecodeBlTarget(entry + 88u, p[22], &target) || target != allocator
                || p[23] != 0xaa0003e1u
                || !DecodeFrameAccess(p[25], 0xf80003a1u, &captured)
                || captured != context_slot || p[26] != 0xb800f020u
                || p[27] != 0xf9402f60u) continue;
        const intptr_t frame_size = (p[2] >> 10u) & 0xfffu;
        if (-context_slot <= frame_size && -result_slot <= frame_size) ++callers;
    }
    if (callers != 1u) return false;
    *output = {site, context_slot, result_slot, cts_pool, {c[7], c[8], c[9], c[10]}};
    return true;
}

// Local Folme builds a private list of (key, (end, start)) pairs before
// publishing its spring map. Accept only the compressed-pointer ABI in which
// all four start doubles are freshly boxed here. Never edit a shared Rect.
bool MatchSpringBuilder(const ElfView& view, uintptr_t entry, uintptr_t* site) {
    uint32_t c[482]{};
    if (!ReadInstructions(view, entry, c, 482) ||
            c[0] != kDartFramePrologue || c[1] != 0xaa0f03fdu ||
            (c[2] != 0xd103e1efu && c[2] != 0xd10401efu) ||
            c[4] != 0xf81e83a3u || c[8] != 0xf81f03a2u ||
            c[9] != 0xf81e03a5u || c[11] != 0xf81d03a7u ||
            c[16] != 0xf81c83a3u || c[18] != 0xf85f03a1u || c[19] != 0xb8013061u)
        return false;
    // x3 = start, x5 = end. Width and height are R-L and B-T.
    constexpr uint32_t dimensions_a[] = {
            0xfc4170a6, 0xfc4070a7, 0x1e6738c8, 0xfc1503a8,
            0xfc41f0a6, 0xfc40f0a7, 0x1e6738c9, 0xfc1583a9};
    constexpr uint32_t dimensions_b[] = {
            0xfc4170a6, 0xfc4070a7, 0x1e6738c8, 0xfc1483a8,
            0xfc41f0a6, 0xfc40f0a7, 0x1e6738c9, 0xfc1503a9};
    const bool dims_b = memcmp(c + 39, dimensions_b, sizeof(dimensions_b)) == 0;
    if (c[37] != 0xf85e83a5u ||
            (!dims_b && memcmp(c + 39, dimensions_a, sizeof(dimensions_a)) != 0) ||
            c[89] != 0xd2800502u || !IsBl(c[90]) || c[91] != 0xf81d83a0u)
        return false;
    uintptr_t center = 0, pair = 0;
    for (unsigned channel = 0; channel < 4; ++channel) {
        // Recognize both center getters and both scalar boxes, including
        // their paired end values, shared record allocator and array stores.
        constexpr unsigned keys[] = {92, 137, 182, 336};
        constexpr unsigned slots[] = {0xf, 0x17, 0x1f, 0x37};
        const unsigned i = keys[channel], slot = slots[channel];
        const uint32_t* k = c + i;
        uintptr_t key = 0;
        if (!DecodePoolObject(k[0], k[1], 16u, &key) ||
                k[2] != (0xb8000010u | (slot << 12) | (channel < 2 ? 0u : 32u))) return false;
        const bool xy = channel < 2;
        if (xy) {
            uintptr_t a = 0, b = 0;
            if (k[3] != 0xf85e83a1u || k[6] != 0xf85e03a1u ||
                    !DecodeBlTarget(entry + (i + 4) * 4, k[4], &a) ||
                    !DecodeBlTarget(entry + (i + 8) * 4, k[8], &b) ||
                    a != b || (center && a != center) ||
                    k[5] != (channel ? 0xfc40f000u : 0xfc407000u) ||
                    k[7] != (dims_b ? 0xfc1103a0u : 0xfc1183a0u) || k[9] != k[5] ||
                    k[10] != (dims_b ? 0xfc5103a1u : 0xfc5183a1u) ||
                    k[11] != 0xa9460343u || k[15] != 0xf9003343u ||
                    k[17] != 0xd29c2b80u || k[18] != 0xf2a00060u ||
                    k[19] != 0xf81ff060u || k[20] != 0xfc007061u ||
                    k[21] != 0xa9460342u || k[30] != 0xfc007040u) return false;
            center = a;
        } else if (k[3] != (dims_b ? (channel == 2 ? 0xfc5483a0u : 0xfc5503a0u)
                                      : (channel == 2 ? 0xfc5503a0u : 0xfc5583a0u)) ||
                k[4] != 0xa9460b40u || k[8] != 0xf9003340u ||
                k[10] != 0xd29c2b82u || k[11] != 0xf2a00062u ||
                k[12] != 0xf81ff002u || k[13] != 0xfc007000u ||
                k[14] != (dims_b ? (channel == 2 ? 0xfc5603a1u : 0xfc5683a1u)
                                 : (channel == 2 ? 0xfc5683a1u : 0xfc5703a1u)) ||
                k[16] != 0xa9460b44u || k[25] != 0xfc007081u ||
                k[26] != 0xaa0403e2u || k[27] != 0xaa0003e3u) return false;
        const unsigned call = i + (xy ? 33 : 31);
        uintptr_t target = 0;
        if (c[call-2] != 0xd2800081u || c[call-1] != 0xf2a000c1u ||
                !DecodeBlTarget(entry + call * 4, c[call], &target) ||
                (pair && target != pair) || c[call+1] != 0xf85d83a1u ||
                c[call+2] != (0x91000039u | ((slot + 4) << 10)) ||
                c[call+3] != 0xb9000320u) return false;
        pair = target;
    }
    uint32_t r[13]{}, g[16]{};
    if (!ReadInstructions(view, pair, r, 13) || r[0] != 0xa9461740u ||
            r[1] != 0x91008000u || r[6] != 0xd2864385u || r[7] != 0xf2a00085u ||
            r[10] != 0xb800f002u || r[11] != 0xb8013003u || r[12] != 0xd65f03c0u ||
            !ReadInstructions(view, center, g, 16) || g[3] != 0x1e601000u ||
            g[4] != 0xfc407021u || g[5] != 0xfc417022u || g[7] != 0x1e601862u ||
            g[10] != 0xfc40f021u || g[11] != 0xfc41f022u || g[13] != 0x1e601882u)
        return false;
    // The caller forwards ignoreStart to a fresh context. In the per-key
    // loop true skips the setter, false selects the record's start (+19)
    // unless Xiaomi's translucent-widget collapse selects the end (+15).
    // Older snapshots placed this loop at entry+0x166c; newer builds shift
    // its offset and negative x29 spill slots while preserving the structure.
    auto is_ldur_x_fp = [](uint32_t insn, uint32_t rt) {
        return (insn & 0xffe00fffu) == (0xf84003a0u | rt) &&
                ((insn >> 12u) & 0x100u) != 0u;
    };
    uint32_t loop[22]{};
    constexpr uint32_t selection_head[] = {0xb8417001, 0x8b1c8021, 0x36200061};
    constexpr uint32_t selection_mid[] = {0x372001c5, 0x372000c5};
    constexpr uint32_t selection_a[] = {0xb840f0c1, 0x8b1c8021, 0xaa0103e3, 0x14000005};
    constexpr uint32_t selection_b[] = {0xb84130c1, 0x8b1c8021, 0xaa0103e3, 0xf85d03a1};
    uint32_t loop_hits = 0u;
    if (c[12] != 0xd2800121u || !IsBl(c[13]) || c[14] != 0xaa0003e3u ||
            c[20] != 0xf9400ba1u || c[21] != 0xb8017061u) return false;
    for (uintptr_t off = 0x1400u; off <= 0x1c00u; off += 4u) {
        if (!ReadInstructions(view, entry + off, loop, 22u)) break;
        if (loop[0] == 0xf85c83a0u &&
                memcmp(loop + 2, selection_head, sizeof(selection_head)) == 0 &&
                is_ldur_x_fp(loop[5], 5u) && loop[6] == 0x14000003u &&
                loop[7] == loop[5] &&
                memcmp(loop + 8, selection_mid, sizeof(selection_mid)) == 0 &&
                is_ldur_x_fp(loop[10], 6u) &&
                memcmp(loop + 11, selection_a, sizeof(selection_a)) == 0 &&
                loop[15] == loop[10] &&
                memcmp(loop + 16, selection_b, sizeof(selection_b)) == 0 &&
                is_ldur_x_fp(loop[20], 2u) &&
                IsBl(loop[21])) {
            ++loop_hits;
        }
    }
    if (loop_hits != 1u) return false;
    // The four displaced operations reload the animation enum. x16 is
    // overwritten immediately by the next constant-pool load.
    constexpr uint32_t reload[] = {0xf85c83a0, 0xb8413004, 0x8b1c8084, 0xf81a03a4};
    uintptr_t pool = 0;
    for (unsigned i = 370; i + 6 <= 482; ++i) {
        if (c[i-4] == 0xf85d83a1u && c[i-1] == 0xb804f030u &&
                memcmp(c + i, reload, sizeof(reload)) == 0 &&
                DecodePoolObject(c[i+4], c[i+5], 16u, &pool)) {
            if (*site != 0) return false;
            *site = entry + i * 4;
        }
    }
    return *site != 0;
}

bool MatchIslandPop(const ElfView& view, uintptr_t select, IslandSpringSite* site) {
    // startPop selects ELEMENT vs HOME from RemoteSurfaceController.isElement.
    // Follow its enum spill into the two forwarding calls, then the local
    // (null SF session) branch of startToTargetRect.
    uint32_t s[13]{}, load = 0;
    if (select < 64 || !ReadInstructions(view, select, s, 13) ||
            s[1] != 0x8b1c8021u || s[2] != 0xb8423020u || s[3] != 0x8b1c8000u ||
            s[4] != 0x37200080u || s[7] != 0x14000003u ||
            !DecodePoolObject(s[5], s[6], 0, &site->element_pool) ||
            !DecodePoolObject(s[8], s[9], 0, &site->home_pool) ||
            !site->element_pool || !site->home_pool ||
            site->home_pool == site->element_pool ||
            s[11] != 0xf8716ba1u || s[12] != 0xb8097020u ||
            !ReadInstruction(view, select - 64, &load) || load != 0xf9403f40u ||
            !ReadInstruction(view, select - 60, &load) ||
            !IsLoadX0FromX0(load, &site->manager_slot) || !site->manager_slot) return false;
    uintptr_t forward = 0, dispatch = 0, start = 0, builder = 0;
    uint32_t frame = 0;
    for (uintptr_t p = select + 52; p < select + 0x2000; p += 4) {
        uint32_t w;
        if (!ReadInstruction(view, p, &w) || w == kDartFramePrologue) break;
        if (w == 0xb8497043u) {
            uint32_t e[10]{};
            if (ReadInstructions(view, p - 24, e, 10) && e[0] == s[10] &&
                    e[1] == 0xf8716ba2u && e[7] == 0x8b1c8063u && e[9] == 0xf8316ba3u)
                frame = e[8];
        }
        if (!frame || w != frame) continue;
        uint32_t f[8]{};
        if (ReadInstructions(view, p, f, 8) && f[1] == 0xf8716ba2u &&
                f[3] == 0xf8716ba3u && f[5] == 0xf8716ba5u &&
                DecodeBlTarget(p + 28, f[7], &forward)) break;
    }
    uint32_t a[31]{}, b[56]{}, c[741]{};
    if (!forward || !ReadInstructions(view, forward, a, 31) ||
            a[0] != kDartFramePrologue || a[3] != 0xf81f03a2u ||
            a[26] != 0xf85f03a2u || a[27] != 0xf85e83a3u || a[28] != 0xf85e03a5u ||
            !DecodeBlTarget(forward + 120, a[30], &dispatch) ||
            !ReadInstructions(view, dispatch, b, 56) || b[0] != kDartFramePrologue ||
            b[4] != 0xf81f03a2u || b[53] != 0xf85e83a3u || b[54] != 0xf85e03a5u ||
            !DecodeBlTarget(dispatch + 220, b[55], &start) ||
            !ReadInstructions(view, start, c, 741) || c[0] != kDartFramePrologue ||
            c[17] != 0xb8013062u || c[19] != 0xb8017061u || c[21] != 0xb801b061u ||
            c[51] != 0xf85d83a3u || c[52] != 0xb8407060u || c[54] != 0xf81f03a0u ||
            c[166] != 0xb841f0e1u || c[169] != 0x6b16003fu || c[170] != 0x540042a0u ||
            c[716] != 0xf85d03a0u || c[717] != 0xb8413002u ||
            c[719] != 0xb8417003u || c[721] != 0xb841b005u ||
            c[724] != 0xf85f03beu || c[725] != 0xa90041feu ||
            !DecodeBlTarget(start + 729 * 4, c[729], &builder)) return false;
    // Both cold-cache bypasses land at the same join. Observe every start
    // there, while the cold flag is still live, before the local builder.
    constexpr uint32_t join[] = {0xf85f83a8, 0xf85d83a0, 0xf85d03a4, 0xb8407109};
    if (c[1] != 0xaa0f03fdu || c[64] != 0xf81e83a1u ||
            memcmp(c + 124, join, sizeof(join)) != 0 || c[728] != 0xf85d83a7u)
        return false;
    constexpr uint32_t cold[] = {0xf85e83a0, 0x36200160, 0xf85d83a3, 0xb841f060,
            0x8b1c8000, 0x6b16001f, 0x540000c1, 0xf85d03a0, 0xb8417002,
            0x8b1c8042, 0xf85f83a1};
    constexpr uint32_t rect[] = {0xf85e83a2, 0xb8413041, 0x8b1c8021, 0xfc417020,
            0xfc407021, 0x1e613803, 0xfc41f020, 0xfc40f022, 0x1e623804,
            0xaa0003e1, 0x4ea41c80};
    constexpr uint32_t stores[] = {0xfc007023, 0xfc00f020, 0xfc017022, 0xfc01f021};
    uintptr_t sync = 0, update = 0;
    uint32_t cache[33]{}, setter[6]{};
    if (memcmp(c + 112, cold, sizeof(cold)) != 0 ||
            !DecodeBlTarget(start + 123 * 4, c[123], &sync) ||
            !ReadInstructions(view, sync, cache, 33) || cache[0] != kDartFramePrologue ||
            cache[1] != 0xaa0f03fdu || cache[4] != 0xf81f03a2u ||
            cache[11] != 0xf85f03a0u || cache[12] != 0xb8013020u ||
            cache[13] != 0xf9403f40u || !IsLoadX0FromX0(cache[14], &site->cache_slot) ||
            !site->cache_slot || site->cache_slot == site->manager_slot ||
            cache[15] != 0xf9402370u || cache[16] != 0x6b10001fu ||
            cache[17] != 0x54000081u || !IsBl(cache[20]) ||
            memcmp(cache + 21, rect, sizeof(rect)) != 0 ||
            !DecodeBlTarget(sync + 128, cache[32], &update) ||
            !ReadInstructions(view, update, setter, 6) || setter[0] != kDartFramePrologue ||
            memcmp(setter + 2, stores, sizeof(stores)) != 0) return false;
    site->start_offset = start + 124 * 4;
    site->builder_return = start + 730 * 4;
    return MatchSpringBuilder(view, builder, &site->offset);
}

}  // namespace

bool ResolveIslandSpringSite(const uint8_t* base, IslandSpringSite* site) {
    if (!site) return false;
    *site = {};
    ElfView view{};
    if (!ParseElf(base, &view)) return false;
    unsigned matches = 0;
    IslandSpringSite found{};
    ForEachExecutableWord(view, 52, [&](uintptr_t p, uint32_t first) {
        if (first != 0xb8423001u) return;
        IslandSpringSite candidate{};
        if (MatchIslandPop(view, p, &candidate)) { found = candidate; ++matches; }
    });
    if (matches != 1) return false;
    // Independently cross-check the manager's surface-holder list and
    // task/layer pair against SfAppOnlyGate's single-app selection.
    unsigned gates = 0;
    // The controller owns an observable collection. Follow the selector
    // through the iterator's value getter before treating it as a Dart list.
    ForEachExecutableWord(view, 0x284, [&](uintptr_t p, uint32_t first) {
        if (first != 0xf9403f43u) return;
        uint32_t h[4]{}, list[4]{}, pair[4]{}, call[2]{};
        if (ReadInstructions(view, p, h, 4) &&
                h[1] == (0xf9400063u | ((found.manager_slot / 8) << 10)) &&
                ReadInstructions(view, p + 0x4c, list, 4) &&
                list[0] == 0xb8423001u && list[1] == 0x8b1c8021u &&
                list[2] == 0xb8407023u && list[3] == 0x8b1c8063u &&
                ReadInstructions(view, p + 0x90, call, 2) &&
                IsBl(call[0]) && call[1] == 0xf81983a0u &&
                ReadInstruction(view, p + 0x228, h) && h[0] == 0xf85983a4u &&
                ReadInstructions(view, p + 0x274, pair, 4) &&
                pair[0] == 0xb8407080u && pair[1] == 0x8b1c8000u &&
                pair[2] == 0xf8407002u && pair[3] == 0xf840f003u) {
            uintptr_t selector = 0, iterator = 0, getter = 0;
            uint32_t select[109]{}, iter[5]{}, value[8]{};
            if (DecodeBlTarget(p + 0x90, call[0], &selector) &&
                    ReadInstructions(view, selector, select, 109) &&
                    select[3] == 0xf81e03a1u && select[96] == 0xf85e03beu &&
                    select[97] == 0xa90341feu &&
                    DecodeBlTarget(selector + 432, select[108], &iterator) &&
                    ReadInstructions(view, iterator, iter, 5) && iter[3] == 0xf94023a1u &&
                    DecodeBlTarget(iterator + 16, iter[4], &getter) &&
                    ReadInstructions(view, getter + 60, value, 8) &&
                    value[0] == 0xb840f020u && value[1] == 0x8b1c8000u &&
                    value[2] == 0xf9402370u && value[3] == 0x6b10001fu &&
                    value[7] == 0xd65f03c0u) ++gates;
        }
    });
    if (gates != 1) return false;
    *site = found;
    return true;
}

bool ResolveContextualActionSite(const uint8_t* base, ContextualActionSite* site) {
    if (site == nullptr) return false;
    *site = {};
    ElfView view{};
    if (!ParseElf(base, &view)) return false;
    uint32_t count = 0u;
    ContextualActionSite found{};
    ForEachExecutableWord(view, 16u, [&](uintptr_t offset, uint32_t first) {
        if (first != 0xaa0003e1u) return;
        ContextualActionSite current{};
        if (MatchContextualAction(view, offset, &current)) { found = current; ++count; }
    });
    if (count != 1u) return false;
    *site = found;
    return true;
}

namespace {

bool DecodePoolLoadPair(uint32_t add_word, uint32_t ldr_word, uint32_t reg,
                        uint32_t* pool_offset) {
    uintptr_t decoded = 0u;
    if (!DecodePoolObject(add_word, ldr_word, reg, &decoded) ||
            decoded == 0u || decoded > UINT32_MAX) {
        return false;
    }
    *pool_offset = static_cast<uint32_t>(decoded);
    return true;
}

bool MatchInterruptWrapper(const ElfView& view, uintptr_t offset,
                           uintptr_t expected_manager_slot,
                           uintptr_t* callee_out, uint32_t* slot_out) {
    uint32_t code[16]{};
    if (!ReadInstructions(view, offset, code, 16u)) return false;
    uintptr_t slot = 0u;
    uintptr_t join = 0u;
    uintptr_t init_fn = 0u;
    uintptr_t callee = 0u;
    uint32_t init_pool = 0u;
    if (code[0] != kDartFramePrologue ||
            code[1] != 0xaa0f03fdu ||
            code[2] != 0xf9403f40u ||
            !IsLoadX0FromX0(code[3], &slot) || slot == 0u || slot > UINT32_MAX ||
            code[4] != 0xf9402370u ||
            code[5] != 0x6b10001fu ||
            !DecodeBneTarget(offset + 24u, code[6], &join) || join != offset + 40u ||
            !DecodePoolLoadPair(code[7], code[8], 2u, &init_pool) ||
            !DecodeBlTarget(offset + 36u, code[9], &init_fn) ||
            code[10] != 0xaa0003e1u ||
            !DecodeBlTarget(offset + 44u, code[11], &callee) ||
            !Contains(view, callee, 4u * 4u, PF_R | PF_X) ||
            code[12] != 0xaa1603e0u ||
            code[13] != 0xaa1d03efu ||
            code[14] != 0xa8c179fdu ||
            code[15] != 0xd65f03c0u) {
        return false;
    }
    // Count calls and global static reads in the callee body to distinguish
    // handleDynamicAnimInterruptBySystemUi from short stub wrappers.
    uint32_t bl_count = 0u;
    uint32_t thread_field_loads = 0u;
    bool reads_manager = false;
    bool after_statics = false;
    for (uintptr_t pc = callee; pc < callee + 0x600u; pc += 4u) {
        uint32_t word = 0u;
        if (!ReadInstruction(view, pc, &word)) break;
        if (pc > callee && word == kDartFramePrologue) break;
        if (IsBl(word)) ++bl_count;
        uintptr_t loaded = 0u;
        if (after_statics && IsLoadX0FromX0(word, &loaded) &&
                loaded == expected_manager_slot) {
            reads_manager = true;
        }
        after_statics = word == 0xf9403f40u;
        if (after_statics) ++thread_field_loads;
    }
    if (bl_count < 16u || thread_field_loads < 8u) return false;
    // The receiver singleton and the gesture manager share a slot in some
    // snapshots and are separate statics in others. In the latter the handler
    // itself must read the independently resolved gesture manager.
    if (expected_manager_slot != 0u && slot != expected_manager_slot && !reads_manager) {
        return false;
    }
    *callee_out = callee;
    *slot_out = static_cast<uint32_t>(slot);
    return true;
}

bool MatchCachedGetxDetector(const ElfView& view, uintptr_t offset,
                             uint32_t* detector_slot, uint32_t* getx_slot,
                             uintptr_t* getx_find_fn, uint32_t* key_pool_off,
                             uint32_t* getx_arg_pool_off) {
    uint32_t c[19]{};
    if (!ReadInstructions(view, offset, c, 19u)) return false;
    uintptr_t det = 0u;
    uintptr_t getx = 0u;
    uintptr_t join = 0u;
    uintptr_t resume = 0u;
    uintptr_t init_fn = 0u;
    uintptr_t find_fn = 0u;
    uint32_t key_off = 0u;
    if (c[0] != 0xf9403f40u || !IsLoadX0FromX0(c[1], &det) || det == 0u || det > UINT32_MAX ||
            c[2] != 0x6b16001fu ||
            !DecodeBneTarget(offset + 12u, c[3], &join) || join != offset + 18u * 4u ||
            c[4] != 0xf9403f40u || !IsLoadX0FromX0(c[5], &getx) || getx == 0u || getx > UINT32_MAX ||
            c[6] != 0xf9402370u || c[7] != 0x6b10001fu || c[8] != 0x54000061u ||
            (c[9] & 0xffc003ffu) != 0xf9400362u ||
            !DecodeBlTarget(offset + 40u, c[10], &init_fn) ||
            !DecodePoolLoadPair(c[11], c[12], 16u, &key_off) ||
            c[13] != 0xf90001f0u ||
            (c[14] & 0xffc003ffu) != 0xf9400364u ||
            !DecodeBlTarget(offset + 60u, c[15], &find_fn) ||
            c[16] != 0xaa0003e1u ||
            !DecodeBTarget(offset + 68u, c[17], &resume) || resume != offset + 19u * 4u ||
            c[18] != 0xaa0003e1u) {
        return false;
    }
    *detector_slot = static_cast<uint32_t>(det);
    *getx_slot = static_cast<uint32_t>(getx);
    *getx_find_fn = find_fn;
    *key_pool_off = key_off;
    *getx_arg_pool_off = static_cast<uint32_t>(((c[14] >> 10u) & 0xfffu) * 8u);
    return *getx_arg_pool_off != 0u;
}

bool FindFunctionLogPair(const ElfView& view, uintptr_t before_offset,
                         uint32_t* log_slot, uintptr_t* log_fn) {
    uintptr_t start = before_offset;
    for (uintptr_t step = 4u; step <= 0x100u && before_offset >= step; step += 4u) {
        uint32_t w0 = 0u;
        uint32_t w1 = 0u;
        if (ReadInstruction(view, before_offset - step, &w0) &&
                ReadInstruction(view, before_offset - step + 4u, &w1) &&
                w0 == kDartFramePrologue && w1 == 0xaa0f03fdu) {
            start = before_offset - step;
            break;
        }
    }
    if (start == before_offset) return false;
    for (uintptr_t pc = start; pc + 13u * 4u <= before_offset; pc += 4u) {
        uint32_t c[13]{};
        if (!ReadInstructions(view, pc, c, 13u)) break;
        uintptr_t slot = 0u;
        uintptr_t init_fn = 0u;
        uintptr_t fn = 0u;
        if (c[0] == 0xf9403f40u && IsLoadX0FromX0(c[1], &slot) && slot != 0u &&
                slot <= UINT32_MAX && c[2] == 0xf9402370u && c[3] == 0x6b10001fu &&
                c[4] == 0x54000061u && DecodeBlTarget(pc + 24u, c[6], &init_fn) &&
                c[7] == 0xaa0003e1u &&
                (DecodeBlTarget(pc + 44u, c[11], &fn) ||
                 DecodeBlTarget(pc + 48u, c[12], &fn))) {
            *log_slot = static_cast<uint32_t>(slot);
            *log_fn = fn;
            return true;
        }
    }
    return false;
}

}  // namespace

bool ResolveReturnHomePreviewSite(const uint8_t* base, ReturnHomePreviewSite* site) {
    if (site == nullptr) return false;
    *site = {};
    ElfView view{};
    if (!ParseElf(base, &view)) return false;

    IslandSpringSite island{};
    const uintptr_t expected_mgr_slot =
            ResolveIslandSpringSite(base, &island) ? island.manager_slot : 0u;

    uint32_t wrapper_count = 0u;
    uintptr_t wrapper_offset = 0u;
    uintptr_t callee_offset = 0u;
    uint32_t manager_slot = 0u;
    ForEachDartEntry(view, 16u * 4u, [&](uintptr_t offset) {
        uintptr_t callee = 0u;
        uint32_t slot = 0u;
        if (MatchInterruptWrapper(view, offset, expected_mgr_slot, &callee, &slot)) {
            wrapper_offset = offset;
            callee_offset = callee;
            manager_slot = slot;
            ++wrapper_count;
        }
    });
    if (wrapper_count != 1u) return false;

    // Anchor on sendOpeningRemoteOpen: sets static opening flag true,
    // increments static int counter, fetches cached detector via Get.find,
    // and invokes detectSceneTransition(home, openSignal, app).
    uint32_t open_count = 0u;
    ReturnHomePreviewSite open_site{};
    uint32_t log_slot = 0u;
    uintptr_t log_fn = 0u;
    ForEachExecutableWord(view, 46u * 4u, [&](uintptr_t offset, uint32_t first) {
        if (first != 0x910082c0u) return;  // add x0, x22, #0x20 (true)
        uint32_t pre[9]{};
        if (!ReadInstructions(view, offset, pre, 9u) ||
                pre[1] != 0xf9403f41u ||
                (pre[2] & 0xffc003ffu) != 0xf9000020u ||
                pre[3] != 0xf9403f40u ||
                (pre[4] & 0xffc003ffu) != 0xf9400000u ||
                pre[5] != 0x93417c01u ||
                pre[6] != 0x36000040u ||
                pre[7] != 0xf8407001u ||
                pre[8] != 0x91000422u) {
            return;
        }
        const uintptr_t gf = offset + 16u * 4u;
        ReturnHomePreviewSite candidate{};
        if (!MatchCachedGetxDetector(
                    view, gf, &candidate.detector_slot_offset,
                    &candidate.getx_slot_offset, &candidate.getx_find_fn_offset,
                    &candidate.detector_getx_key_pool_offset,
                    &candidate.getx_arg_desc_pool_offset)) {
            return;
        }
        uint32_t tail[8]{};
        const uintptr_t after = gf + 19u * 4u;
        if (!ReadInstructions(view, after, tail, 8u)) return;
        uintptr_t detect_fn = 0u;
        if (!DecodePoolLoadPair(tail[0], tail[1], 2u, &candidate.home_scene_pool_offset) ||
                !DecodePoolLoadPair(tail[2], tail[3], 3u, &candidate.open_signal_pool_offset) ||
                !DecodePoolLoadPair(tail[4], tail[5], 5u, &candidate.app_scene_pool_offset) ||
                (tail[6] & 0xffc003ffu) != 0xf9400364u ||
                !DecodeBlTarget(after + 28u, tail[7], &detect_fn) ||
                candidate.home_scene_pool_offset == candidate.app_scene_pool_offset) {
            return;
        }
        candidate.arg_desc_pool_offset = static_cast<uint32_t>(((tail[6] >> 10u) & 0xfffu) * 8u);
        if (candidate.arg_desc_pool_offset == 0u) return;
        uint32_t cur_log_slot = 0u;
        uintptr_t cur_log_fn = 0u;
        if (!FindFunctionLogPair(view, offset, &cur_log_slot, &cur_log_fn)) return;
        candidate.detect_fn_offset = detect_fn;
        open_site = candidate;
        log_slot = cur_log_slot;
        log_fn = cur_log_fn;
        ++open_count;
    });
    if (open_count != 1u) return false;

    // Anchor on sendOpeningRemoteClose: same logger, same detector/scenes/argDesc,
    // tail-calls detectSceneTransition(home, closeSignal, app) and returns x22.
    uint32_t close_count = 0u;
    uint32_t close_signal_off = 0u;
    ForEachExecutableWord(view, 30u * 4u, [&](uintptr_t offset, uint32_t first) {
        if (first != 0xf9403f40u) return;
        uint32_t det_slot = 0u;
        uint32_t getx_slot = 0u;
        uintptr_t find_fn = 0u;
        uint32_t key_off = 0u;
        uint32_t getx_arg = 0u;
        if (!MatchCachedGetxDetector(view, offset, &det_slot, &getx_slot,
                                     &find_fn, &key_off, &getx_arg)) {
            return;
        }
        if (det_slot != open_site.detector_slot_offset ||
                getx_slot != open_site.getx_slot_offset ||
                find_fn != open_site.getx_find_fn_offset ||
                key_off != open_site.detector_getx_key_pool_offset ||
                getx_arg != open_site.getx_arg_desc_pool_offset) {
            return;
        }
        const uintptr_t after = offset + 19u * 4u;
        uint32_t tail[11]{};
        if (!ReadInstructions(view, after, tail, 11u)) return;
        uint32_t cur_close_sig = 0u;
        uint32_t cur_app = 0u;
        uintptr_t detect_fn = 0u;
        if (tail[0] != 0xf85f83a2u ||
                !DecodePoolLoadPair(tail[1], tail[2], 3u, &cur_close_sig) ||
                !DecodePoolLoadPair(tail[3], tail[4], 5u, &cur_app) ||
                cur_app != open_site.app_scene_pool_offset ||
                cur_close_sig == open_site.open_signal_pool_offset ||
                (tail[5] & 0xffc003ffu) != 0xf9400364u ||
                static_cast<uint32_t>(((tail[5] >> 10u) & 0xfffu) * 8u) !=
                        open_site.arg_desc_pool_offset ||
                !DecodeBlTarget(after + 24u, tail[6], &detect_fn) ||
                detect_fn != open_site.detect_fn_offset ||
                tail[7] != 0xaa1603e0u || tail[8] != 0xaa1d03efu ||
                tail[9] != 0xa8c179fdu || tail[10] != 0xd65f03c0u) {
            return;
        }
        bool stored_home = false;
        for (uintptr_t step = 12u; step <= 0x70u && offset >= step; step += 4u) {
            uint32_t s[3]{};
            uint32_t pool_off = 0u;
            if (ReadInstructions(view, offset - step, s, 3u) &&
                    s[2] == 0xf81f83a2u &&
                    DecodePoolLoadPair(s[0], s[1], 2u, &pool_off) &&
                    pool_off == open_site.home_scene_pool_offset) {
                stored_home = true;
                break;
            }
        }
        if (!stored_home) return;
        uint32_t cur_log_slot = 0u;
        uintptr_t cur_log_fn = 0u;
        if (!FindFunctionLogPair(view, offset, &cur_log_slot, &cur_log_fn) ||
                cur_log_slot != log_slot || cur_log_fn != log_fn) {
            return;
        }
        close_signal_off = cur_close_sig;
        ++close_count;
    });
    if (close_count != 1u || close_signal_off == 0u) return false;

    open_site.interrupt_wrapper_offset = wrapper_offset;
    open_site.interrupt_callee_offset = callee_offset;
    open_site.manager_slot_offset = manager_slot;
    open_site.close_signal_pool_offset = close_signal_off;

    // Optional instant frame-0 blur snap: locate BlurLayerParams appState and
    // homeState factories plus the unique setTo(mode, homeState, true) site.
    auto decode_pp_d0 = [](uint32_t add_word, uint32_t ldr_word, uint32_t* out) {
        if ((add_word & 0xff8003ffu) != 0x91000371u ||
                (ldr_word & 0xffc003ffu) != 0xfd400220u) {
            return false;
        }
        uintptr_t addv = (add_word >> 10u) & 0xfffu;
        if ((add_word & 0x00400000u) != 0u) addv <<= 12u;
        const uintptr_t off = addv + static_cast<uintptr_t>((ldr_word >> 10u) & 0xfffu) * 8u;
        if (off == 0u || off > UINT32_MAX) return false;
        *out = static_cast<uint32_t>(off);
        return true;
    };
    struct ParamsFactory {
        uintptr_t fn;
        uintptr_t alloc_fn;
        uint32_t damping_pool;
    };
    ParamsFactory app_factories[8]{};
    uint32_t app_factory_count = 0u;
    ForEachDartEntry(view, 20u * 4u, [&](uintptr_t offset) {
        uint32_t c[20]{};
        if (!ReadInstructions(view, offset, c, 20u)) return;
        uintptr_t get_blur = 0u;
        uintptr_t alloc_fn = 0u;
        uint32_t damping_pool = 0u;
        uint32_t response_pool = 0u;
        if (c[0] != kDartFramePrologue || c[1] != 0xaa0f03fdu ||
                c[2] != 0xd10021efu ||
                !DecodeBlTarget(offset + 12u, c[3], &get_blur) ||
                c[4] != 0xfc1f83a0u ||
                !DecodeBlTarget(offset + 20u, c[5], &alloc_fn) ||
                c[6] != 0xfc5f83a0u || c[7] != 0xfc007000u ||
                c[8] != 0x1e6e1000u || c[9] != 0xfc00f000u ||
                c[10] != 0xf801701fu ||
                !decode_pp_d0(c[11], c[12], &damping_pool) ||
                c[13] != 0xfc01f000u ||
                !decode_pp_d0(c[14], c[15], &response_pool) ||
                c[16] != 0xfc027000u || c[17] != 0xaa1d03efu ||
                c[18] != 0xa8c179fdu || c[19] != 0xd65f03c0u) {
            return;
        }
        if (app_factory_count < 8u) {
            app_factories[app_factory_count++] = {offset, alloc_fn, damping_pool};
        }
    });
    if (app_factory_count > 0u) {
        struct HomeFactory {
            uintptr_t fn;
            uintptr_t alloc_fn;
            uint32_t damping_pool;
        };
        HomeFactory home_factories[8]{};
        uint32_t home_factory_count = 0u;
        ForEachDartEntry(view, 15u * 4u, [&](uintptr_t offset) {
            uint32_t c[15]{};
            if (!ReadInstructions(view, offset, c, 15u)) return;
            uintptr_t alloc_fn = 0u;
            uint32_t damping_pool = 0u;
            uint32_t response_pool = 0u;
            if (c[0] != kDartFramePrologue || c[1] != 0xaa0f03fdu ||
                    !DecodeBlTarget(offset + 8u, c[2], &alloc_fn) ||
                    c[3] != 0xf800701fu || c[4] != 0xf800f01fu ||
                    c[5] != 0xf801701fu ||
                    !decode_pp_d0(c[6], c[7], &damping_pool) ||
                    c[8] != 0xfc01f000u ||
                    !decode_pp_d0(c[9], c[10], &response_pool) ||
                    c[11] != 0xfc027000u || c[12] != 0xaa1d03efu ||
                    c[13] != 0xa8c179fdu || c[14] != 0xd65f03c0u) {
                return;
            }
            if (home_factory_count < 8u) {
                home_factories[home_factory_count++] = {offset, alloc_fn, damping_pool};
            }
        });
        uint32_t blur_site_count = 0u;
        uintptr_t blur_app_fn = 0u;
        uintptr_t blur_set_to_fn = 0u;
        uint32_t blur_ctrl_slot = 0u;
        uint32_t blur_ctrl_key = 0u;
        uint32_t blur_mode_recents = 0u;
        for (uint32_t i = 0u; i < home_factory_count; ++i) {
            const HomeFactory& home = home_factories[i];
            // Require a unique matching appState factory sharing alloc & damping.
            uint32_t matching_apps = 0u;
            uintptr_t matched_app = 0u;
            for (uint32_t j = 0u; j < app_factory_count; ++j) {
                if (app_factories[j].alloc_fn == home.alloc_fn &&
                        app_factories[j].damping_pool == home.damping_pool) {
                    matched_app = app_factories[j].fn;
                    ++matching_apps;
                }
            }
            if (matching_apps != 1u) continue;
            ForEachExecutableWord(view, 28u, [&](uintptr_t pc, uint32_t first) {
                uintptr_t bl_t = 0u;
                if (!DecodeBlTarget(pc, first, &bl_t) || bl_t != home.fn) return;
                uint32_t t[7]{};
                uint32_t mode_off = 0u;
                uintptr_t set_fn = 0u;
                if (!ReadInstructions(view, pc, t, 7u) ||
                        t[1] != 0xf85d83a1u || t[2] != 0xaa0003e3u ||
                        !DecodePoolLoadPair(t[3], t[4], 2u, &mode_off) ||
                        t[5] != 0x910082c5u ||
                        !DecodeBlTarget(pc + 24u, t[6], &set_fn) ||
                        pc < 20u * 4u) {
                    return;
                }
                uint32_t g[12]{};
                uintptr_t cur_slot = 0u;
                uintptr_t join = 0u;
                uintptr_t resume = 0u;
                uint32_t cur_key = 0u;
                uintptr_t cur_find = 0u;
                const uintptr_t gf = pc - 13u * 4u;
                if (!ReadInstructions(view, gf, g, 12u) ||
                        g[0] != 0xf9403f40u || !IsLoadX0FromX0(g[1], &cur_slot) ||
                        cur_slot == 0u || cur_slot > UINT32_MAX ||
                        g[2] != 0x6b16001fu ||
                        !DecodeBneTarget(gf + 12u, g[3], &join) || join != gf + 44u ||
                        !DecodePoolLoadPair(g[4], g[5], 16u, &cur_key) ||
                        g[6] != 0xf90001f0u ||
                        (g[7] & 0xffc003ffu) != 0xf9400364u ||
                        static_cast<uint32_t>(((g[7] >> 10u) & 0xfffu) * 8u) !=
                                open_site.getx_arg_desc_pool_offset ||
                        !DecodeBlTarget(gf + 32u, g[8], &cur_find) ||
                        cur_find != open_site.getx_find_fn_offset ||
                        g[9] != 0xaa0003e1u ||
                        !DecodeBTarget(gf + 40u, g[10], &resume) || resume != gf + 48u ||
                        g[11] != 0xaa0003e1u) {
                    return;
                }
                blur_app_fn = matched_app;
                blur_set_to_fn = set_fn;
                blur_ctrl_slot = static_cast<uint32_t>(cur_slot);
                blur_ctrl_key = cur_key;
                blur_mode_recents = mode_off;
                ++blur_site_count;
            });
        }
        if (blur_site_count == 1u) {
            // Prefer the exact LauncherBlurMode.recents enum used with
            // blur_app_fn -> animTo(mode, params, true) in BlurViewsSceneAnimator.
            uint32_t recents_mode = 0u;
            uint32_t recents_hits = 0u;
            bool recents_consistent = true;
            ForEachExecutableWord(view, 32u, [&](uintptr_t pc, uint32_t first) {
                uintptr_t bl_t = 0u;
                if (!DecodeBlTarget(pc, first, &bl_t) || bl_t != blur_app_fn) return;
                uint32_t w[8]{};
                uint32_t cur_mode = 0u;
                uintptr_t anim_fn = 0u;
                if (!ReadInstructions(view, pc, w, 8u) ||
                        !DecodePoolLoadPair(w[3], w[4], 2u, &cur_mode) ||
                        w[5] != 0x910082c5u ||
                        (w[6] & 0xffc003ffu) != 0xf9400364u ||
                        static_cast<uint32_t>(((w[6] >> 10u) & 0xfffu) * 8u) !=
                                open_site.arg_desc_pool_offset ||
                        !DecodeBlTarget(pc + 28u, w[7], &anim_fn)) {
                    return;
                }
                if (recents_hits == 0u) {
                    recents_mode = cur_mode;
                } else if (cur_mode != recents_mode) {
                    recents_consistent = false;
                }
                ++recents_hits;
            });
            if (recents_hits >= 1u && recents_consistent && recents_mode != 0u) {
                blur_mode_recents = recents_mode;
            }
            open_site.blur_app_params_fn_offset = blur_app_fn;
            open_site.blur_set_to_fn_offset = blur_set_to_fn;
            open_site.blur_ctrl_slot_offset = blur_ctrl_slot;
            open_site.blur_ctrl_key_pool_offset = blur_ctrl_key;
            open_site.blur_mode_recents_pool_offset = blur_mode_recents;
        }
    }

    // Optional stale-route guard: locate popStaleAppRoute structurally via the
    // unique `bl popStaleAppRoute; tbnz w0, #4, .+8; bl resetLauncherProperty`
    // call site. Fails open (offset stays 0) if missing or ambiguous.
    uintptr_t reset_entries[16]{};
    uint32_t reset_entry_count = 0u;
    auto add_reset_entry = [&](uintptr_t entry) {
        for (uint32_t i = 0u; i < reset_entry_count; ++i) {
            if (reset_entries[i] == entry) return;
        }
        if (reset_entry_count < 16u) {
            reset_entries[reset_entry_count++] = entry;
        }
    };
    ForEachExecutableWord(view, 32u, [&](uintptr_t pc, uint32_t first) {
        if ((first & 0xff8003ffu) != 0x91000362u) return;  // add x2, x27, #imm
        uint32_t c[8]{};
        uintptr_t bl_t = 0u;
        uint32_t p2 = 0u;
        uint32_t p3 = 0u;
        uint32_t p5 = 0u;
        if (!ReadInstructions(view, pc, c, 8u) ||
                !DecodeBlTarget(pc + 28u, c[7], &bl_t) ||
                bl_t != open_site.detect_fn_offset ||
                (c[6] & 0xffc003ffu) != 0xf9400364u ||
                static_cast<uint32_t>(((c[6] >> 10u) & 0xfffu) * 8u) !=
                        open_site.arg_desc_pool_offset ||
                !DecodePoolLoadPair(c[0], c[1], 2u, &p2) ||
                !DecodePoolLoadPair(c[2], c[3], 3u, &p3) ||
                !DecodePoolLoadPair(c[4], c[5], 5u, &p5) ||
                p2 == 0u || p2 != p5 || p3 == p2 ||
                p2 == open_site.home_scene_pool_offset ||
                p2 == open_site.app_scene_pool_offset) {
            return;
        }
        for (uintptr_t back = 4u; back <= 0x200u && pc >= back; back += 4u) {
            const uintptr_t entry = pc - back;
            uint32_t word = 0u;
            if (!ReadInstructions(view, entry, &word, 1u)) break;
            if (word == kDartFramePrologue) {
                add_reset_entry(entry);
                break;
            }
        }
    });
    if (reset_entry_count > 0u) {
        uint32_t pop_hits = 0u;
        uintptr_t pop_offset = 0u;
        uint32_t pop_frame = 0u;
        ForEachExecutableWord(view, 12u, [&](uintptr_t pc, uint32_t first) {
            uint32_t c[3]{};
            c[0] = first;
            if (!ReadInstructions(view, pc + 4u, c + 1, 2u) ||
                    c[1] != 0x37200040u) {  // tbnz w0, #4, .+8
                return;
            }
            uintptr_t reset_t = 0u;
            if (!DecodeBlTarget(pc + 8u, c[2], &reset_t)) return;
            bool is_reset = false;
            for (uint32_t i = 0u; i < reset_entry_count; ++i) {
                if (reset_entries[i] == reset_t) {
                    is_reset = true;
                    break;
                }
            }
            if (!is_reset) return;
            uintptr_t target = 0u;
            if (!DecodeBlTarget(pc, c[0], &target)) return;
            uint32_t p[4]{};
            if (!ReadInstructions(view, target, p, 4u) ||
                    p[0] != kDartFramePrologue ||
                    p[1] != 0xaa0f03fdu ||
                    (p[2] & 0xffc003ffu) != 0xd10001efu ||
                    p[3] != 0xb8413080u) {  // ldur w0, [x4, #0x13]
                return;
            }
            const uint32_t frame_size = (p[2] >> 10u) & 0xfffu;
            if (frame_size == 0u) return;
            pop_offset = target;
            pop_frame = frame_size;
            ++pop_hits;
        });
        if (pop_hits == 1u) {
            open_site.pop_stale_route_offset = pop_offset;
            open_site.pop_stale_route_frame_size = pop_frame;
        }
    }

    *site = open_site;
    return true;
}

bool ResolveDartFeatureProfile(
        const uint8_t* base, const void* snapshot_instructions,
        const void* snapshot_build_id,
        const miui_home_profiles::LauncherProfile& launcher_profile,
        ResolutionStorage* storage, ResolutionDiagnostics* diagnostics) {
    if (storage == nullptr || diagnostics == nullptr) return false;
    *storage = {};
    *diagnostics = {};
    diagnostics->stage = ResolveStage::kParsingElf;
    ElfView view{};
    if (!ParseElf(base, &view) || snapshot_instructions == nullptr ||
            snapshot_build_id == nullptr) {
        diagnostics->stage = ResolveStage::kRejectedElf;
        return false;
    }
    const uintptr_t base_address = reinterpret_cast<uintptr_t>(base);
    const uintptr_t instructions_address =
            reinterpret_cast<uintptr_t>(snapshot_instructions);
    const uintptr_t build_id_address =
            reinterpret_cast<uintptr_t>(snapshot_build_id);
    if (instructions_address < base_address ||
            build_id_address < base_address) {
        diagnostics->stage = ResolveStage::kRejectedElf;
        return false;
    }
    const uintptr_t instructions_offset = instructions_address - base_address;
    const uintptr_t build_id_offset = build_id_address - base_address;
    uint32_t note[4]{};
    if ((instructions_offset & 3u) != 0u ||
            !Contains(view, instructions_offset, sizeof(uint32_t),
                      PF_R | PF_X) ||
            !Contains(view, build_id_offset, sizeof(storage->snapshot_build_id),
                      PF_R, PF_X) ||
            (memcpy(note, base + build_id_offset, sizeof(note)) == nullptr) ||
            note[0] != 4u || note[1] != 16u || note[2] != NT_GNU_BUILD_ID ||
            note[3] != 0x00554e47u) {
        diagnostics->stage = ResolveStage::kRejectedElf;
        return false;
    }

    diagnostics->stage = ResolveStage::kResolvingDrawer;
    DrawerCandidate drawer{};
    ForEachDartEntry(view, 44u * 4u, [&](uintptr_t offset) {
        DrawerCandidate current_drawer{};
        if (MatchDrawer(view, offset, &current_drawer)) {
            Increment(&diagnostics->drawer_candidate_count);
            drawer = current_drawer;
        }
    });
    if (diagnostics->drawer_candidate_count != 1u) {
        diagnostics->stage = ResolveStage::kRejectedDrawer;
        return false;
    }

    // Transition and Overview callbacks depend only on the drawer's unbox
    // target, so a single entry pass collects both families.
    diagnostics->stage = ResolveStage::kResolvingTransition;
    uintptr_t transition_offset = 0u;
    OverviewCandidate enter{};
    OverviewCandidate exit{};
    OverviewCandidate enter_candidates[kMaxOverviewCandidates]{};
    OverviewCandidate exit_candidates[kMaxOverviewCandidates]{};
    ForEachDartEntry(view, 44u * 4u, [&](uintptr_t offset) {
        if (MatchTransition(view, offset, drawer.unbox_target)) {
            Increment(&diagnostics->transition_candidate_count);
            transition_offset = offset;
        }
        OverviewCandidate candidate{};
        if (MatchOverviewEnter(view, offset, drawer.unbox_target,
                               &candidate)) {
            const uint32_t candidate_index =
                    diagnostics->overview_enter_candidate_count;
            if (candidate_index < kMaxOverviewCandidates) {
                enter_candidates[candidate_index] = candidate;
            }
            Increment(&diagnostics->overview_enter_candidate_count);
        }
        candidate = {};
        if (MatchOverviewExit(view, offset, drawer.unbox_target,
                              &candidate)) {
            const uint32_t candidate_index =
                    diagnostics->overview_exit_candidate_count;
            if (candidate_index < kMaxOverviewCandidates) {
                exit_candidates[candidate_index] = candidate;
            }
            Increment(&diagnostics->overview_exit_candidate_count);
        }
    });
    if (diagnostics->transition_candidate_count != 1u) {
        diagnostics->stage = ResolveStage::kRejectedTransition;
        return false;
    }

    diagnostics->stage = ResolveStage::kResolvingOverview;
    if (!SelectOverviewPair(
                enter_candidates,
                diagnostics->overview_enter_candidate_count,
                exit_candidates,
                diagnostics->overview_exit_candidate_count,
                &enter, &exit)) {
        diagnostics->stage = ResolveStage::kRejectedOverview;
        return false;
    }

    diagnostics->stage = ResolveStage::kResolvingEditing;
    EditingCandidate editing{};
    HomeSurfaceLayout home_surface{};
    uint32_t editing_notify_candidates = 0u;
    ForEachDartEntry(view, 63u * 4u, [&](uintptr_t offset) {
        HomeSurfaceLayout candidate{};
        if (MatchNotifyBackStatus(view, offset, &candidate)) {
            Increment(&editing_notify_candidates);
            home_surface = candidate;
        }
    });
    if (editing_notify_candidates == 1u &&
            MatchHomeSurfacePublication(view, &home_surface) &&
            home_surface.refresh_offset <= UINTPTR_MAX - 0x500u) {
        const uintptr_t editing_refresh = home_surface.refresh_offset;
        const uintptr_t refresh_end = editing_refresh + 0x500u;
        ForEachDartEntry(view, 16u * 4u, [&](uintptr_t query) {
                if (MatchEditingQuery(view, query)) {
                    uintptr_t returns[2]{};
                    uint32_t return_count = 0u;
                    for (uintptr_t caller = editing_refresh;
                         caller < refresh_end; caller += 4u) {
                        uint32_t instruction = 0u;
                        uintptr_t target = 0u;
                        if (!ReadInstruction(view, caller, &instruction)) break;
                        if (DecodeBlTarget(caller, instruction, &target) &&
                                target == query) {
                            if (return_count < 2u) {
                                returns[return_count] = caller + 4u;
                            }
                            Increment(&return_count);
                        }
                    }
                    if (return_count == 2u) {
                        Increment(&diagnostics->editing_candidate_count);
                        editing = {editing_refresh, query,
                                   returns[0], returns[1]};
                    }
                }
        });
    }
    if (diagnostics->editing_candidate_count != 1u) {
        diagnostics->stage = ResolveStage::kRejectedEditing;
        return false;
    }

    uintptr_t drawer_epilogue = 0u;
    const uintptr_t enter_epilogue = enter.epilogue;
    const uintptr_t exit_epilogue = exit.epilogue;
    if (!FindUniqueDrawerCallerEpilogue(
                view, transition_offset, &drawer_epilogue) ||
            !IsDartReturnEpilogue(
                    view, enter_epilogue, kDartReturnX22) ||
            !IsDartReturnEpilogue(
                    view, exit_epilogue, kDartReturnX22)) {
        diagnostics->stage = ResolveStage::kRejectedEditing;
        return false;
    }

    storage->profile = launcher_profile;
    auto& profile = storage->profile;
    profile.dart_snapshot_instructions_offset = instructions_offset;
    profile.dart_snapshot_build_id_offset = build_id_offset;
    memcpy(storage->snapshot_build_id, base + build_id_offset,
           sizeof(storage->snapshot_build_id));
    profile.dart_snapshot_build_id = storage->snapshot_build_id;
    profile.dart_snapshot_build_id_size = sizeof(storage->snapshot_build_id);
    profile.dart_drawer_progress_end_offset = drawer.offset;
    memcpy(storage->drawer_progress_end_prologue, base + drawer.offset,
           sizeof(storage->drawer_progress_end_prologue));
    profile.dart_drawer_progress_end_prologue =
            storage->drawer_progress_end_prologue;
    profile.dart_drawer_progress_end_prologue_size =
            sizeof(storage->drawer_progress_end_prologue);
    profile.dart_drawer_transition_complete_offset = transition_offset;
    memcpy(storage->drawer_transition_complete_prologue,
           base + transition_offset,
           sizeof(storage->drawer_transition_complete_prologue));
    profile.dart_drawer_transition_complete_prologue =
            storage->drawer_transition_complete_prologue;
    profile.dart_drawer_transition_complete_prologue_size =
            sizeof(storage->drawer_transition_complete_prologue);
    profile.dart_all_apps_state_slot_offset = drawer.all_apps_slot;
    profile.dart_home_state_slot_offset = drawer.home_slot;
    profile.dart_overview_enter_offset = enter.offset;
    memcpy(storage->overview_enter_prologue, base + enter.offset,
           sizeof(storage->overview_enter_prologue));
    profile.dart_overview_enter_prologue = storage->overview_enter_prologue;
    profile.dart_overview_enter_prologue_size =
            sizeof(storage->overview_enter_prologue);
    profile.dart_overview_exit_offset = exit.offset;
    memcpy(storage->overview_exit_prologue, base + exit.offset,
           sizeof(storage->overview_exit_prologue));
    profile.dart_overview_exit_prologue = storage->overview_exit_prologue;
    profile.dart_overview_exit_prologue_size =
            sizeof(storage->overview_exit_prologue);
    profile.dart_editing_query_offset = editing.query_offset;
    memcpy(storage->editing_query_prologue, base + editing.query_offset,
           sizeof(storage->editing_query_prologue));
    profile.dart_editing_query_prologue = storage->editing_query_prologue;
    profile.dart_editing_query_prologue_size =
            sizeof(storage->editing_query_prologue);
    profile.dart_editing_query_return_offset_a = editing.return_offset_a;
    profile.dart_editing_query_return_offset_b = editing.return_offset_b;
    profile.dart_drawer_transition_epilogue_offset = drawer_epilogue;
    profile.dart_overview_enter_epilogue_offset = enter_epilogue;
    profile.dart_overview_exit_epilogue_offset = exit_epilogue;
    profile.dart_home_surface_notify_offset = home_surface.notify_offset;
    profile.dart_home_surface_notify_code_size = home_surface.code_size;
    memcpy(storage->home_surface_notify_code, base + home_surface.notify_offset,
           profile.dart_home_surface_notify_code_size);
    profile.dart_home_surface_notify_code = storage->home_surface_notify_code;
    profile.dart_home_surface_inactive_epilogue_offset = home_surface.inactive_epilogue;
    profile.dart_home_surface_published_epilogue_offset = home_surface.published_epilogue;
    profile.dart_home_surface_interactable_offset = home_surface.interactable_offset;
    profile.dart_home_surface_type_from_offset = home_surface.type_from_offset;

    diagnostics->drawer_progress_end_offset = drawer.offset;
    diagnostics->drawer_transition_complete_offset = transition_offset;
    diagnostics->overview_enter_offset = enter.offset;
    diagnostics->overview_exit_offset = exit.offset;
    diagnostics->editing_refresh_offset = editing.refresh_offset;
    diagnostics->editing_query_offset = editing.query_offset;
    diagnostics->editing_query_return_offset_a = editing.return_offset_a;
    diagnostics->editing_query_return_offset_b = editing.return_offset_b;
    diagnostics->drawer_transition_epilogue_offset = drawer_epilogue;
    diagnostics->overview_enter_epilogue_offset = enter_epilogue;
    diagnostics->overview_exit_epilogue_offset = exit_epilogue;
    diagnostics->home_surface_notify_offset = home_surface.notify_offset;
    diagnostics->home_surface_inactive_epilogue_offset = home_surface.inactive_epilogue;
    diagnostics->home_surface_published_epilogue_offset = home_surface.published_epilogue;
    diagnostics->all_apps_state_slot_offset = drawer.all_apps_slot;
    diagnostics->home_state_slot_offset = drawer.home_slot;
    diagnostics->stage = ResolveStage::kComplete;
    return true;
}

}  // namespace miui_home_dart_profile
