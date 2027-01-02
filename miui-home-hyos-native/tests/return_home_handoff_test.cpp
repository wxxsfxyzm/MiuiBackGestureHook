#include "../return_home_handoff.h"

#include <cassert>
#include <cstdio>

using namespace return_home;

int main() {
    const Record first{true, 7, 1, 100, 10, 20, 300, 600, 42, 0, 1000};
    Record record{};
    IslandPose pose{};
    assert(accept(record, pose, first, 42));
    pose.lock = 1;
    // An unrelated island reader must not cost an ordinary icon its start.
    assert(takeForSfAnim(record, pose, 7, 42, 150).valid);
    assert(!record.valid && pose.lock == 1);
    assert(!takeForSfAnim(record, pose, 7, 42, 151).valid);
    assert(!accept(record, pose, first, 42));

    record = first;
    record.layer = pose.layer = 9;
    pose.task = 7;
    pose.phase = IslandPose::Staged;
    assert(!takeForSfAnim(record, pose, 7, 42, 152).valid);
    assert(record.valid && pose.phase == IslandPose::Staged && pose.lock == 1);
    pose.unlock();
    assert(takeForSfAnim(record, pose, 7, 42, 153).valid);
    assert(!record.valid && pose.phase == IslandPose::Retired);

    record = first;
    record.layer = 9;
    pose.phase = IslandPose::Applied;
    assert(!takeForSfAnim(record, pose, 7, 42, 154).valid);
    assert(!record.valid);

    record = first;
    pose.lock = 1;
    pose.phase = IslandPose::Staged;
    Record next = first;
    next.sequence++;
    assert(accept(record, pose, next, 42));
    assert(pose.phase == IslandPose::Retired && pose.lock == 1);
    assert(!accept(record, pose, first, 42));
    assert(record.sequence == 2);
    pose.phase = IslandPose::Staged;
    invalidate(record, pose);
    assert(!record.valid && pose.phase == IslandPose::Retired);
    assert(!accept(record, pose, next, 43));
    assert(accept(record, pose, {true, 7, 1, 200, 1, 2, 3, 4, 43, 0, 2000}, 43));
    assert(!takeForSfAnim(record, pose, 7, 43, 1701).valid);
    assert(!record.valid);

    // bindLayer checks identity, dimensions, freshness, lock contention and single bind.
    record = {};
    pose = {};
    const Record bindable{true, 88, 12, 500, 100.0f, 200.0f, 1100.0f, 2200.0f, 44, 0, 9999};
    assert(accept(record, pose, bindable, 44));
    assert(!bindLayer(record, pose, 89, 12, 44, 44, 520, 1200, 2670, 10000, 20000, 110000, 220000, 300, 77));
    assert(!bindLayer(record, pose, 88, 11, 44, 44, 520, 1200, 2670, 10000, 20000, 110000, 220000, 300, 77));
    assert(!bindLayer(record, pose, 88, 12, 43, 44, 520, 1200, 2670, 10000, 20000, 110000, 220000, 300, 77));
    assert(!bindLayer(record, pose, 88, 12, 44, 44, 520, 1200, 2670, 10100, 20000, 110000, 220000, 300, 77));
    assert(!bindLayer(record, pose, 88, 12, 44, 44, 500 + kMaxAgeMs + 1, 1200, 2670, 10000, 20000, 110000, 220000, 300, 77));
    pose.lock = 1;
    assert(!bindLayer(record, pose, 88, 12, 44, 44, 520, 1200, 2670, 10000, 20000, 110000, 220000, 300, 77));
    assert(record.layer == 0 && pose.phase == IslandPose::Retired);
    pose.unlock();
    assert(bindLayer(record, pose, 88, 12, 44, 44, 520, 1200, 2670, 10000, 20000, 110000, 220000, 300, 77));
    assert(record.layer == 300 && pose.layer == 300 && pose.task == 88 && pose.owner == 77);
    assert(pose.phase == IslandPose::Bound && pose.deadline == 9999);
    assert(!bindLayer(record, pose, 88, 12, 44, 44, 525, 1200, 2670, 10000, 20000, 110000, 220000, 301, 77));
    assert(record.layer == 300 && pose.layer == 300);

    Preview p{};
    using C = PreviewCommand;
    assert(startPreview(p, 42, 5) == C::Open);
    assert(startPreview(p, 42, 5) == C::None);   // heartbeat
    assert(cancelPreview(p, 42, 4) == C::None && p.state == Preview::Active);
    assert(cancelPreview(p, 42, 5) == C::Close);
    assert(cancelPreview(p, 42, 5) == C::None);
    assert(startPreview(p, 42, 5) == C::None);   // late heartbeat after cancel
    // Timeout after an accepted handoff still restores the launcher.
    assert(startPreview(p, 42, 6) == C::Open && commitPreview(p, 42, 6));
    assert(startPreview(p, 42, 6) == C::None);   // late heartbeat after commit
    assert(cancelPreview(p, 42, 6) == C::Close);
    // A completed handoff sends no cancel; the next gesture starts at once.
    assert(startPreview(p, 42, 7) == C::Open && commitPreview(p, 42, 7));
    assert(startPreview(p, 42, 8) == C::Open);
    assert(!commitPreview(p, 42, 7) && p.state == Preview::Active);
    // SystemUI restart: close the orphan once, then accept the new generation.
    assert(abandonPreview(p) == C::Close && abandonPreview(p) == C::None);
    assert(startPreview(p, 43, 1) == C::Open && commitPreview(p, 43, 1));
    assert(abandonPreview(p) == C::None);
    assert(startPreview(p, 42, 99) == C::None && startPreview(p, 43, 0) == C::None);
    std::puts("return_home_handoff_test passed");
}
