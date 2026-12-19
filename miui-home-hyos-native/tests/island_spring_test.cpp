#include "../dart_runtime_resolver.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <vector>

using namespace miui_home_dart_profile;

int main(int argc, char** argv) {
    assert(argc == 2);
    std::ifstream input(argv[1], std::ios::binary);
    std::vector<uint8_t> image((std::istreambuf_iterator<char>(input)), {});
    assert(!image.empty());
    IslandSpringSite site{};
    assert(ResolveIslandSpringSite(image.data(), &site));
    // Independent observations for the captured 1036 arm64 launcher.
    assert(site.offset == 0x18c855c && site.element_pool == 0x2a628 &&
           site.manager_slot == 0x2e00 && site.cache_slot == 0x4568 &&
           site.start_offset == 0x18c71d8 && site.builder_return == 0x18c7b50);
    for (size_t word : {
            0x1ed5214u, // element selector
            0x1ed69acu, // startPop -> startToTargetRect
            0x18c70e8u, // saved running flag
            0x18c71acu, // cold start only
            0x18c71e4u, // displaced join load
            0x18d8cc4u, // cache static slot
            0x18d8cd0u, // initialized cache path
            0x18d8d0cu, // cache setter call
            0xa4c824u,  // cache top store
            0x18c7290u, // local vs SF
            0x18c7b4cu, // local builder call
            0x197ad64u, // holder layer ID
            0x18c7facu, // fresh centerX box
            0x18c8024u, // centerY component
            0x18c80d0u, // start width
            0x18c8338u, // start height
            0x1efb1c4u, // start record field
            0x18c9498u, // per-key start setter input
            0x18c7e40u, // captured ignoreStart
            0x18c854cu, // bundle reload
            0x18c8564u, // displaced instruction
    }) {
        uint32_t original;
        memcpy(&original, image.data() + word, 4);
        memset(image.data() + word, 0, 4);
        IslandSpringSite rejected = site;
        assert(!ResolveIslandSpringSite(image.data(), &rejected));
        assert(!rejected.offset && !rejected.manager_slot && !rejected.element_pool);
        memcpy(image.data() + word, &original, 4);
    }
    assert(ResolveIslandSpringSite(image.data(), &site));
    std::puts("island_spring_test passed");
}
