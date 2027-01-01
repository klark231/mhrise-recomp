#pragma once
// pc_textures (mhr.ini): the larger textures of the player's own Steam copy, as one more patch pak of rom:. The pak only
// exists here: its table is built from both copies' files and each texture is read from the Steam folder and put in the
// Switch's layout when the game asks for it.

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace nnsdk::steam_textures {

// Whether a patch pak of rom: that isn't on disk is this one: the number after the last one, once there are textures for it.
// Textures in the mods' paks stay the mods'
bool serves(const char* path, const std::string& romfs, const std::vector<std::string>& mod_roots);
int64_t size();
// Bytes read, or -1 when the Steam copy can't be read
int64_t read(int64_t offset, void* buffer, size_t size);

}  // namespace nnsdk::steam_textures
