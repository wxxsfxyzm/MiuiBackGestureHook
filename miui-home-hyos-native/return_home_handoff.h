#pragma once

#include <stddef.h>
#include <stdint.h>

namespace return_home {

constexpr int64_t kMaxAgeMs = 1500;

struct Record {
    bool valid;
    int32_t task_id;
    int64_t sequence;
    int64_t received_ms;
    float left, top, right, bottom;
    int64_t generation;
    int32_t layer;
    uint64_t deadline;
};

// Shared with island_spring_hook.S. The mutex serializes broadcast/SfAnim
// writers. The pose lock protects the payload against the Dart mutator.
// Revocation never waits for that lock. Only a successful staged -> applied
// CAS may publish geometry, and a new binding needs the lock (no ABA).
struct IslandPose {
    enum : uint32_t { Retired, Bound, Staged, Applied };
    uint32_t lock;
    uint32_t phase;
    uint64_t owner;
    int32_t task;
    int32_t layer;
    double cx, cy, width, height;
    uintptr_t frame;
    uint64_t deadline;

    bool tryLock() { return __atomic_exchange_n(&lock, 1u, __ATOMIC_ACQUIRE) == 0; }
    void unlock() { __atomic_store_n(&lock, 0u, __ATOMIC_RELEASE); }
    void revoke() { __atomic_store_n(&phase, Retired, __ATOMIC_RELEASE); }
};

static_assert(offsetof(IslandPose, phase) == 4 && offsetof(IslandPose, owner) == 8 &&
              offsetof(IslandPose, task) == 16 && offsetof(IslandPose, layer) == 20 &&
              offsetof(IslandPose, cx) == 24 && offsetof(IslandPose, height) == 48 &&
              offsetof(IslandPose, frame) == 56 && offsetof(IslandPose, deadline) == 64);

inline void invalidate(Record& record, IslandPose& pose) {
    pose.revoke();
    record.valid = false;
}

inline bool accept(Record& record, IslandPose& pose, const Record& next, int64_t generation) {
    if (generation <= 0 || next.generation != generation ||
            (record.generation == generation && next.sequence <= record.sequence)) return false;
    pose.revoke();
    record = next;
    return true;
}

// Binds a CLOSE wrapper layer ID to the exact previously accepted handoff.
// Shared by the synchronous NDK Binder path and the broadcast fallback.
inline bool bindLayer(Record& record, IslandPose& pose,
                      int32_t task_id, int64_t sequence, int64_t generation,
                      int64_t current_generation, int64_t now_ms,
                      int32_t width, int32_t height,
                      int32_t left_x100, int32_t top_x100,
                      int32_t right_x100, int32_t bottom_x100,
                      int32_t layer, uint64_t owner_epoch) {
    if (layer <= 0 || width <= 0 || height <= 0 || generation <= 0 ||
            generation != current_generation ||
            right_x100 <= left_x100 || bottom_x100 <= top_x100) {
        return false;
    }
    if (!record.valid || record.layer != 0 || record.task_id != task_id ||
            record.sequence != sequence || record.generation != generation ||
            now_ms - record.received_ms > kMaxAgeMs ||
            record.left != left_x100 / 100.0f || record.top != top_x100 / 100.0f ||
            record.right != right_x100 / 100.0f || record.bottom != bottom_x100 / 100.0f ||
            record.right - record.left > width || record.bottom - record.top > height ||
            !pose.tryLock()) {
        return false;
    }
    record.layer = layer;
    pose.layer = layer;
    pose.owner = owner_epoch;
    pose.task = task_id;
    pose.cx = (record.left + record.right) / (2.0 * width);
    pose.cy = (record.top + record.bottom) / (2.0 * height);
    pose.width = (record.right - record.left) / static_cast<double>(width);
    pose.height = (record.bottom - record.top) / static_cast<double>(height);
    pose.deadline = record.deadline;
    __atomic_store_n(&pose.phase, uint32_t{IslandPose::Bound}, __ATOMIC_RELEASE);
    pose.unlock();
    return true;
}

inline Record takeForSfAnim(Record& record, IslandPose& pose, int32_t task,
                            int64_t generation, int64_t now) {
    if (!record.valid || record.task_id != task) return {};
    if (record.generation != generation || now - record.received_ms > kMaxAgeMs) {
        invalidate(record, pose);
        return {};
    }
    if (record.layer != 0) {
        if (!pose.tryLock()) return {};
        const auto phase = __atomic_load_n(&pose.phase, __ATOMIC_ACQUIRE);
        const bool available = (phase == IslandPose::Bound || phase == IslandPose::Staged) &&
                pose.task == task && pose.layer == record.layer;
        pose.revoke();
        pose.unlock();
        if (!available) {
            record.valid = false;
            return {};
        }
    }
    const Record result = record;
    record.valid = false;
    return result;
}

// One launcher-owned preview, identified by SystemUI generation and gesture
// sequence. Guarded by the handoff mutex. Committed still owes a Close when the
// handoff is abandoned; a repeated or late start of a known sequence is ignored.
struct Preview {
    enum : uint32_t { Idle, Active, Committed };
    uint32_t state;
    int64_t generation;
    int64_t sequence;

    bool matches(int64_t gen, int64_t seq) const {
        return generation == gen && sequence == seq;
    }
    bool precedes(int64_t gen, int64_t seq) const {
        return gen > generation || (gen == generation && seq > sequence);
    }
};

enum class PreviewCommand : uint32_t { None = 0, Open = 1, Close = 2 };

inline PreviewCommand startPreview(Preview& preview, int64_t generation, int64_t sequence) {
    if (generation <= 0 || sequence <= 0 || !preview.precedes(generation, sequence)) {
        return PreviewCommand::None;
    }
    preview = {Preview::Active, generation, sequence};
    return PreviewCommand::Open;
}

inline PreviewCommand cancelPreview(Preview& preview, int64_t generation, int64_t sequence) {
    if (generation <= 0 || sequence <= 0) return PreviewCommand::None;
    const bool newer = preview.precedes(generation, sequence);
    if (!newer && !preview.matches(generation, sequence)) return PreviewCommand::None;
    // A newer cancel whose start was lost only retires a still-visible predecessor.
    const bool close = preview.state == Preview::Active ||
            (!newer && preview.state == Preview::Committed);
    preview = {Preview::Idle, generation, sequence};
    return close ? PreviewCommand::Close : PreviewCommand::None;
}

inline bool commitPreview(Preview& preview, int64_t generation, int64_t sequence) {
    if (!preview.matches(generation, sequence) || preview.state != Preview::Active) return false;
    preview.state = Preview::Committed;
    return true;
}

// The owning SystemUI generation is gone and can no longer cancel.
inline PreviewCommand abandonPreview(Preview& preview) {
    const bool close = preview.state == Preview::Active;
    preview.state = Preview::Idle;
    return close ? PreviewCommand::Close : PreviewCommand::None;
}

}  // namespace return_home
