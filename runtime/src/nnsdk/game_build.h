#pragma once

#include <cstdint>
#include <cstring>

namespace nnsdk {

struct GameBuild {
    uint8_t id[20];  // Same portion of the NSO build ID checked by Game.java.
    uint64_t program_id;
    const char* version;
};

inline constexpr GameBuild kRiseInternational{
    {0x55, 0xd5, 0x0c, 0xa1, 0x80, 0x5e, 0x9c, 0x5b, 0xba, 0x50,
     0x8d, 0x60, 0x1a, 0xdd, 0x85, 0x2f, 0x25, 0x5a, 0x32, 0xba},
    0x0100B04011742000, "16.0.1"
};

inline constexpr GameBuild kRiseJapanExperimental{
    {0xd2, 0xfd, 0x97, 0x77, 0x93, 0x81, 0xfb, 0x9a, 0x83, 0x6c,
     0x67, 0x41, 0x92, 0xd0, 0x13, 0x3a, 0xdb, 0xf4, 0xac, 0xac},
    0x0100559011740000, "16.0.2"
};

inline bool matches_build(const GameBuild& build, const uint8_t* id) {
    return std::memcmp(build.id, id, sizeof build.id) == 0;
}

inline const GameBuild* game_build_for_id(const uint8_t* id) {
    if (matches_build(kRiseInternational, id)) return &kRiseInternational;
    if (matches_build(kRiseJapanExperimental, id)) return &kRiseJapanExperimental;
    return nullptr;
}

}  // namespace nnsdk
