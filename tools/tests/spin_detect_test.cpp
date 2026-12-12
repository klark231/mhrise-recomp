// Host test for the busy-wait detector. Build and run:
//   clang++ -std=c++17 -I../../runtime/src spin_detect_test.cpp -o /tmp/spin_detect_test && /tmp/spin_detect_test
// The words are AArch64 code assembled from the loops in the comments.
#include <cstdint>
#include <cstdio>
#include <vector>

#include "loader/spin_detect.h"

struct Case {
    const char* what;
    std::vector<uint32_t> code;
    bool found;
};

int main() {
    const std::vector<Case> cases = {
        {"ldr; cbz back", {0xb9400008, 0x34ffffe8, 0xd65f03c0}, true},
        {"ldar; cmp; b.ne back", {0x88dffe69, 0x7100053f, 0x54ffffc1, 0xd65f03c0}, true},
        {"ldr; and; cbnz out; b back", {0xb9409a88, 0x12000108, 0x35000048, 0x17fffffd, 0xd65f03c0}, true},
        {"ldr; yield; tbz back", {0xf9400668, 0xd503203f, 0x3607ffc8, 0xd65f03c0}, true},
        {"ldr [x0,x1]; cmp regs; b.eq back", {0xb8616808, 0x6b02011f, 0x54ffffc0, 0xd65f03c0}, true},
        {"counter in the body", {0xb9400008, 0x91000421, 0x34ffffc8, 0xd65f03c0}, false},
        {"store in the body", {0xb9400008, 0xb9000028, 0x34ffffc8, 0xd65f03c0}, false},
        {"pointer walk", {0xf9400000, 0xb5ffffe0, 0xd65f03c0}, false},
        {"call in the body", {0xb9400008, 0x97ffffe8, 0x34ffffc8, 0xd65f03c0}, false},
        {"no load", {0x7100003f, 0x54ffffe0, 0xd65f03c0}, false},
        {"exclusive load", {0x885ffc08, 0x34ffffe8, 0xd65f03c0}, false},
        {"pre-index load", {0xf8408c08, 0xb4ffffe8, 0xd65f03c0}, false},
        {"read then loaded over", {0xf100143f, 0xf9400001, 0x54ffffc3, 0xd65f03c0}, false},
    };
    int bad = 0;
    for (const Case& c : cases) {
        const auto loops = spin::find_loops(c.code.data(), c.code.size());
        const bool found = loops.size() == 1;
        if (found != c.found || loops.size() > 1) {
            printf("FAIL %s: %zu loops\n", c.what, loops.size());
            bad++;
        }
    }
    // Twelve words is too long, eleven isn't.
    for (size_t pad : {9u, 10u, 11u}) {
        std::vector<uint32_t> code = {0xb9400008};
        for (size_t i = 0; i < pad; i++) code.push_back(0xd503201f);
        const int64_t back = -static_cast<int64_t>(pad + 1);
        code.push_back(0x34000008 | ((static_cast<uint32_t>(back) & 0x7FFFF) << 5));
        const bool found = !spin::find_loops(code.data(), code.size()).empty();
        const bool want = pad + 1 < spin::kMaxBody;
        if (found != want) {
            printf("FAIL length %zu\n", pad + 2);
            bad++;
        }
    }
    printf(bad ? "%d failed\n" : "all passed\n", bad);
    return bad != 0;
}
