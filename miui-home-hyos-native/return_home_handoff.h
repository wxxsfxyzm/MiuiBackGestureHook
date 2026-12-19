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

}  // namespace return_home
