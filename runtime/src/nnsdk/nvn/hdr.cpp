#include "nnsdk/nvn/hdr.h"

#include <unordered_map>

namespace nvn::hdr {

bool keep_highlights(std::vector<uint32_t>& spirv) {
    constexpr uint32_t kOpNop = 1u << 16, kOpExtInst = 12, kOpStore = 62, kFMax = 40, kFClamp = 43;
    std::unordered_map<uint32_t, size_t> clamps;  // result id -> where its instruction is
    bool changed = false;
    for (size_t i = 5; i < spirv.size();) {
        const uint32_t words = spirv[i] >> 16, op = spirv[i] & 0xFFFF;
        if (!words || i + words > spirv.size()) return false;
        if (op == kOpExtInst && words == 8 && spirv[i + 4] == kFClamp) clamps[spirv[i + 2]] = i;
        if (op == kOpStore && clamps.contains(spirv[i + 2])) {
            const size_t clamp = clamps[spirv[i + 2]];
            spirv[clamp] = 7u << 16 | kOpExtInst;
            spirv[clamp + 4] = kFMax;
            spirv[clamp + 7] = kOpNop;
            clamps.erase(spirv[i + 2]);
            changed = true;
        }
        i += words;
    }
    return changed;
}

}  // namespace nvn::hdr
