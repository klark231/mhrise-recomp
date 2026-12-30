#pragma once
#include "loader/nso.h"
#include <cstring>

namespace rise {
// Where the Lua runtime finds the game's own functions and globals, by version. Offsets from main.
struct GameAddresses {
  uint8_t build_id[20];
  size_t update, instance, find;  // PlayerManager.update, SnowSingletonBehaviorRoot.get_Instance, findMasterPlayer
  uint32_t instance_code;         // get_Instance's first instruction (an adrp, so each version's own)
  size_t invoke, new_string, allocate, add_ref, release;
  size_t find_node;               // behavior tree: (tree, node id) -> node
  size_t type_table, application, scene_manager;  // GOT entries
  size_t vm, wrappers, native_types;
};

constexpr GameAddresses game_versions[] = {
    // 16.0.1
    {{0x55, 0xd5, 0x0c, 0xa1, 0x80, 0x5e, 0x9c, 0x5b, 0xba, 0x50, 0x8d, 0x60, 0x1a, 0xdd, 0x85, 0x2f, 0x25, 0x5a, 0x32, 0xba},
     0x5b79bbc, 0x2629f0, 0x2b9b9c, 0xf00920a8, 0x6b61f2c, 0x6b638b8, 0x6b64068, 0x6b43e80, 0x6b44408, 0x7d2513c,
     0x12674830, 0x12674850, 0x12674898, 0x12950358, 0x12a7a798, 0x12a8c030},
    // 16.0.2
    {{0xc9, 0xa3, 0xdd, 0x77, 0x02, 0x07, 0x5e, 0xcd, 0x90, 0x10, 0x1f, 0x45, 0x55, 0x38, 0x95, 0x82, 0x28, 0x04, 0xd3, 0x8f},
     0x69e23b8, 0x262d1c, 0x2b9f78, 0xd0092108, 0x6b6de5c, 0x6b6f7e8, 0x6b6ff98, 0x6b4fdb0, 0x6b50338, 0x7d311cc,
     0x1267fca0, 0x1267fcc0, 0x1267fd08, 0x1295b400, 0x12a857b0, 0x12a97048},
};

// nullptr: a version nobody has looked these up for
inline const GameAddresses *find_addresses(const Module &main) {
  for (const auto &version : game_versions)
    if (!memcmp(main.build_id, version.build_id, sizeof version.build_id)) return &version;
  return nullptr;
}
} // namespace rise
