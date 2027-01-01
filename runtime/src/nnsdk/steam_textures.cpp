#include "nnsdk/steam_textures.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <zlib.h>
#include <zstd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <unordered_set>

#include "nnsdk/ini.h"
#include "nnsdk/runtime.h"

namespace nnsdk::steam_textures {
namespace {

namespace files = std::filesystem;
using Bytes = std::vector<uint8_t>;

constexpr uint32_t kPakMagic = 0x414b504b, kTexMagic = 0x00584554;
constexpr size_t kPakHeader = 16, kPakRow = 48, kTexHeader = 40, kMipRow = 16, kGob = 512;
constexpr int64_t kLargestNamed = 40'000'000;  // no file with texture names is larger

template <class T>
T load(const uint8_t* p) {
    T v;
    memcpy(&v, p, sizeof v);
    return v;
}
template <class T>
void store(uint8_t* p, T v) {
    memcpy(p, &v, sizeof v);
}

std::atomic<bool> g_read_error{false};  // the disk, not the content of a file: the next start may do better

bool read_at(int fd, int64_t offset, void* out, size_t size) {
    for (size_t done = 0; done < size;) {
        const ssize_t n = pread(fd, static_cast<char*>(out) + done, size - done, offset + done);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) g_read_error = true;
        if (n <= 0) return false;
        done += n;
    }
    return true;
}

// --- Paks (table and hash as in RE-Engine-Lib, kagenocookie/RE-Engine-Lib, MIT) ---

struct Entry {
    int fd;
    int64_t offset, packed, size;
    uint64_t attributes;  // the low 4 bits: 0 stored, 1 deflate, 2 zstd
};
using Table = std::unordered_map<uint64_t, Entry>;

uint32_t murmur3(const std::string& ascii) {
    std::u16string wide(ascii.begin(), ascii.end());
    const auto* bytes = reinterpret_cast<const uint8_t*>(wide.data());
    const size_t size = wide.size() * 2;
    auto rotate = [](uint32_t v, int n) { return v << n | v >> (32 - n); };
    auto scramble = [&](uint32_t k) { return rotate(k * 0xCC9E2D51u, 15) * 0x1B873593u; };
    uint32_t h = ~0u;
    for (size_t i = 0; i + 4 <= size; i += 4) h = rotate(h ^ scramble(load<uint32_t>(bytes + i)), 13) * 5 + 0xE6546B64u;
    if (size & 2) h ^= scramble(load<uint16_t>(bytes + size - 2));
    h ^= static_cast<uint32_t>(size);
    h = (h ^ h >> 16) * 0x85EBCA6Bu;
    h = (h ^ h >> 13) * 0xC2B2AE35u;
    return h ^ h >> 16;
}

uint64_t path_hash(std::string path) {
    std::transform(path.begin(), path.end(), path.begin(), [](unsigned char c) { return tolower(c); });
    const uint64_t lower = murmur3(path);
    std::transform(path.begin(), path.end(), path.begin(), [](unsigned char c) { return toupper(c); });
    return lower | uint64_t{murmur3(path)} << 32;
}

// The key of the PC paks' table (Ekey/REE.PAK.Tool): the 128 bytes after it, to the power of 65537
using Number = std::array<uint32_t, 33>;  // 1024 bits, and one word for the carry
constexpr uint8_t kModulus[128] = {
    0x7D, 0x0B, 0xF8, 0xC1, 0x7C, 0x23, 0xFD, 0x3B, 0xD4, 0x75, 0x16, 0xD2, 0x33, 0x21, 0xD8, 0x10, 0x71, 0xF9, 0x7C, 0xD1, 0x34, 0x93,
    0xBA, 0x77, 0x26, 0xFC, 0xAB, 0x2C, 0xEE, 0xDA, 0xD9, 0x1C, 0x89, 0xE7, 0x29, 0x7B, 0xDD, 0x8A, 0xAE, 0x50, 0x39, 0xB6, 0x01, 0x6D,
    0x21, 0x89, 0x5D, 0xA5, 0xA1, 0x3E, 0xA2, 0xC0, 0x8C, 0x93, 0x13, 0x36, 0x65, 0xEB, 0xE8, 0xDF, 0x06, 0x17, 0x67, 0x96, 0x06, 0x2B,
    0xAC, 0x23, 0xED, 0x8C, 0xB7, 0x8B, 0x90, 0xAD, 0xEA, 0x71, 0xC4, 0x40, 0x44, 0x9D, 0x1C, 0x7B, 0xBA, 0xC4, 0xB6, 0x2D, 0xD6, 0xD2,
    0x4B, 0x62, 0xD6, 0x26, 0xFC, 0x74, 0x20, 0x07, 0xEC, 0xE3, 0x59, 0x9A, 0xE6, 0xAF, 0xB9, 0xA8, 0x35, 0x8B, 0xE0, 0xE8, 0xD3, 0xCD,
    0x45, 0x65, 0xB0, 0x91, 0xC4, 0x95, 0x1B, 0xF3, 0x23, 0x1E, 0xC6, 0x71, 0xCF, 0x3E, 0x35, 0x2D, 0x6B, 0xE3};

void reduce(Number& n, const Number& modulus) {
    for (int i = 32; i >= 0; i--)
        if (n[i] != modulus[i]) {
            if (n[i] < modulus[i]) return;
            break;
        }
    int64_t borrow = 0;
    for (int i = 0; i < 33; i++) {
        borrow += int64_t{n[i]} - modulus[i];
        n[i] = static_cast<uint32_t>(borrow);
        borrow >>= 32;
    }
}

Number multiply(const Number& a, const Number& b, const Number& modulus) {
    Number out{};
    auto add = [&](const Number& v) {
        uint64_t carry = 0;
        for (int i = 0; i < 33; i++) {
            carry += uint64_t{out[i]} + v[i];
            out[i] = static_cast<uint32_t>(carry);
            carry >>= 32;
        }
        reduce(out, modulus);
    };
    for (int bit = 1023; bit >= 0; bit--) {
        add(Number(out));
        if (a[bit / 32] >> (bit % 32) & 1) add(b);
    }
    return out;
}

void decrypt(Bytes& table, const uint8_t* block) {
    Number modulus{}, base{};
    memcpy(modulus.data(), kModulus, sizeof kModulus);
    memcpy(base.data(), block, sizeof kModulus);
    reduce(base, modulus);
    Number power = base;
    for (int i = 0; i < 16; i++) power = multiply(power, power, modulus);
    power = multiply(power, base, modulus);
    uint8_t key[128];
    memcpy(key, power.data(), sizeof key);
    for (size_t i = 0; i < table.size(); i++) table[i] ^= static_cast<uint8_t>(i + key[i % 32] * key[i % 29]);
}

// The game's paks in a folder, in the order they replace each other
std::vector<std::string> paks_in(const std::string& folder) {
    std::vector<std::string> found;
    std::error_code error;
    for (const auto& file : files::directory_iterator(folder, error)) {
        const std::string name = file.path().filename();
        if (name == "re_chunk_000.pak" || (name.starts_with("re_chunk_000.pak.patch_") && name.ends_with(".pak"))) found.push_back(file.path());
    }
    std::sort(found.begin(), found.end());
    return found;
}

bool read_table(int fd, Table& into) {
    uint8_t header[kPakHeader];
    if (!read_at(fd, 0, header, sizeof header)) return false;
    const uint16_t features = load<uint16_t>(header + 6);
    if (load<uint32_t>(header) != kPakMagic || header[4] != 4 || features & ~8) return false;
    Bytes table(size_t{load<uint32_t>(header + 8)} * kPakRow);
    if (!read_at(fd, sizeof header, table.data(), table.size())) return false;
    if (features & 8) {
        uint8_t block[sizeof kModulus];
        if (!read_at(fd, sizeof header + table.size(), block, sizeof block)) return false;
        decrypt(table, block);
    }
    for (size_t at = 0; at < table.size(); at += kPakRow) {
        const uint8_t* row = table.data() + at;
        into[load<uint64_t>(row)] = {fd, load<int64_t>(row + 8), load<int64_t>(row + 16), load<int64_t>(row + 24), load<uint64_t>(row + 32)};
    }
    return true;
}

// Gives the packed file to unpack() piece by piece until it says that it has enough (false: broken)
template <class Unpack>
bool unpack_entry(const Entry& entry, size_t piece, Unpack unpack) {
    Bytes packed(std::min<size_t>(entry.packed, piece));
    for (int64_t done = 0; done < entry.packed;) {
        const size_t n = std::min<int64_t>(packed.size(), entry.packed - done);
        if (!read_at(entry.fd, entry.offset + done, packed.data(), n)) return false;
        done += n;
        if (!unpack(packed.data(), n)) break;
    }
    return true;
}

// The first bytes of a file in a pak: all of it with size = entry.size
bool read_entry(const Entry& entry, uint8_t* out, size_t size) {
    if (static_cast<size_t>(entry.size) < size) return false;
    const size_t piece = size == static_cast<size_t>(entry.size) ? entry.packed : 65536;
    switch (entry.attributes & 15) {
        case 0: return read_at(entry.fd, entry.offset, out, size);
        case 1: {
            z_stream z{};
            z.next_out = out, z.avail_out = static_cast<uInt>(size);
            if (inflateInit2(&z, -MAX_WBITS) != Z_OK) return false;
            const bool read = unpack_entry(entry, piece, [&](uint8_t* in, size_t n) {
                z.next_in = in, z.avail_in = static_cast<uInt>(n);
                return inflate(&z, Z_NO_FLUSH) == Z_OK && z.avail_out;
            });
            inflateEnd(&z);
            return read && !z.avail_out;
        }
        case 2: {
            const std::unique_ptr<ZSTD_DStream, size_t (*)(ZSTD_DStream*)> stream(ZSTD_createDStream(), ZSTD_freeDStream);
            ZSTD_outBuffer to{out, size, 0};
            const bool read = unpack_entry(entry, piece, [&](uint8_t* in, size_t n) {
                ZSTD_inBuffer from{in, n, 0};
                while (from.pos < from.size && to.pos < to.size)
                    if (ZSTD_isError(ZSTD_decompressStream(stream.get(), &to, &from))) return false;
                return to.pos < to.size;
            });
            return read && to.pos == size;
        }
        default: return false;
    }
}

// --- Textures (TEX version 28) ---

struct Shape {
    int width, height, mips, block_bytes;
    int rows(int mip) const { return (std::max(1, height >> mip) + 3) / 4; }
    int pitch(int mip) const { return (std::max(1, width >> mip) + 3) / 4 * block_bytes; }
    int block_height() const {  // in GOBs of 8 rows
        int gobs = 1;
        while (gobs < 16 && 8 * gobs < rows(0)) gobs *= 2;
        return gobs;
    }
    int block_height(int mip) const {
        int gobs = block_height();
        while (gobs > 1 && rows(mip) <= 4 * gobs) gobs /= 2;
        return gobs;
    }
    size_t tiled(int mip) const {
        const int gobs = block_height(mip);
        return size_t(pitch(mip) + 63) / 64 * ((rows(mip) + 8 * gobs - 1) / (8 * gobs)) * gobs * kGob;
    }
    size_t switch_size() const {
        size_t bytes = kTexHeader + kMipRow * mips;
        for (int mip = 0; mip < mips; mip++) bytes += tiled(mip);
        return bytes;
    }
};

// Bytes of a 4x4 block of the BC formats, 0 for the rest (DXGI_FORMAT)
int block_bytes(uint32_t format) {
    switch (format) {
        case 71: case 72: case 80: case 81: return 8;                                                      // BC1, BC4
        case 74: case 75: case 77: case 78: case 83: case 84: case 95: case 96: case 98: case 99: return 16;  // BC2, BC3, BC5, BC6H, BC7
        default: return 0;
    }
}

bool is_texture(const uint8_t* header) { return load<uint32_t>(header) == kTexMagic && load<uint32_t>(header + 4) == 28; }

// A plain 2D PC texture's shape
bool pc_shape(const uint8_t* header, Shape& shape) {
    shape = {load<uint16_t>(header + 8), load<uint16_t>(header + 10), header[15] / 16, block_bytes(load<uint32_t>(header + 16))};
    return is_texture(header) && load<uint16_t>(header + 12) == 1 && header[14] == 1 && load<int32_t>(header + 20) == -1 && shape.block_bytes &&
           shape.width && shape.height && shape.mips;
}

// Rows to the Switch's block linear layout: blocks of GOBs of 64 bytes by 8 rows, in sectors of 16 bytes
// (as RiseTexture.java does for imported PC mods)
void tile(uint8_t* out, const uint8_t* in, size_t pitch, size_t rows, size_t block_height) {
    const size_t gobs = (pitch + 63) / 64, blocks = (rows + 8 * block_height - 1) / (8 * block_height);
    for (size_t block = 0; block < blocks; block++)
        for (size_t gob = 0; gob < gobs; gob++)
            for (size_t y = 0; y < block_height; y++)
                for (size_t sector = 0; sector < kGob; sector += 16, out += 16) {
                    const size_t x = gob * 64 + (sector >> 8 & 1) * 32 + (sector >> 5 & 1) * 16;
                    const size_t row = (block * block_height + y) * 8 + (sector >> 6 & 3) * 2 + (sector >> 4 & 1);
                    if (row < rows && x < pitch) memcpy(out, in + row * pitch + x, std::min<size_t>(16, pitch - x));
                }
}

bool to_switch(const Bytes& pc, Bytes& out) {
    Shape shape;
    if (pc.size() < kTexHeader || !pc_shape(pc.data(), shape) || pc.size() < kTexHeader + kMipRow * shape.mips) return false;
    out.assign(shape.switch_size(), 0);
    memcpy(out.data(), pc.data(), kTexHeader);
    store<int32_t>(out.data() + 20, 1);                                       // block linear
    store<uint32_t>(out.data() + 28, load<uint32_t>(pc.data() + 28) & ~1u);  // all sizes in this file, none in streaming/
    store<uint32_t>(out.data() + 32, __builtin_ctz(shape.block_height()));
    store<uint16_t>(out.data() + 36, 7);
    store<uint16_t>(out.data() + 38, 1);
    size_t at = kTexHeader + kMipRow * shape.mips;
    for (int mip = 0; mip < shape.mips; mip++) {
        const uint8_t* row = pc.data() + kTexHeader + kMipRow * mip;
        const uint64_t from = load<uint64_t>(row), bytes = uint64_t(shape.pitch(mip)) * shape.rows(mip);
        if (load<uint32_t>(row + 8) != static_cast<uint32_t>(shape.pitch(mip)) || from > pc.size() || bytes > pc.size() - from) return false;
        const size_t tiled = shape.tiled(mip);
        tile(out.data() + at, pc.data() + from, shape.pitch(mip), shape.rows(mip), shape.block_height(mip));
        uint8_t* to = out.data() + kTexHeader + kMipRow * mip;
        store<uint64_t>(to, at);
        store<uint32_t>(to + 8, static_cast<uint32_t>(tiled));
        store<uint32_t>(to + 12, static_cast<uint32_t>(tiled));
        at += tiled;
    }
    return true;
}

// --- Which textures ---

template <class Work>
void on_all_cores(size_t count, Work work) {
    std::atomic<size_t> next{0};
    std::vector<std::thread> threads;
    for (unsigned k = 0; k < std::max(1u, std::thread::hardware_concurrency()); k++)
        threads.emplace_back([&] {
            for (size_t i; (i = next++) < count;) work(i);
        });
    for (std::thread& t : threads) t.join();
}

// The paks only have hashes: the names come from the game files that use the textures ("dir/name.tex" in UTF-16)
void texture_names(const Bytes& file, std::unordered_set<std::string>& names) {
    constexpr std::string_view kEnd = ".tex";
    auto letter = [&](size_t at) { return file[at + 1] == 0 && file[at] >= 0x20 && file[at] < 0x7f ? tolower(file[at]) : 0; };
    for (size_t at = 0; at + 2 * kEnd.size() <= file.size(); at++) {
        const void* dot = memchr(file.data() + at, '.', file.size() - 2 * kEnd.size() + 1 - at);
        if (!dot) return;
        at = static_cast<const uint8_t*>(dot) - file.data();
        size_t k = 0;
        while (k < kEnd.size() && letter(at + 2 * k) == kEnd[k]) k++;
        const size_t end = at + 2 * kEnd.size();
        if (k < kEnd.size() || (end + 2 <= file.size() && letter(end))) continue;
        size_t start = at;
        while (start >= 2 && letter(start - 2) && letter(start - 2) != '@') start -= 2;
        std::string name;
        for (size_t c = start; c < end; c += 2) name += static_cast<char>(letter(c));
        names.insert(name);
    }
}

// Larger on PC without showing more: at the Switch's size and back, less than 1 of 255 steps is lost on average and no more
// than 0.5 % of the pixels change by over 4
constexpr uint64_t kNothingGained[] = {
    0x0177799425bf1b3b, 0x01dfba8824b918d2, 0x0236d89df48f9c69, 0x048f7761b6c50c86, 0x06348241045cee80,
    0x067167b3f6129de7, 0x07a3da5e42ccab5c, 0x0a7728b77332a026, 0x0c23583debc05998, 0x0d45ff10fa7f0ccf,
    0x0d71694827220475, 0x16f202892f29f8c3, 0x17b4dbf2e239a2c0, 0x1d3213c77630fbf2, 0x28394bdbcadc90ea,
    0x2e998a0597ac043d, 0x2ffb267b49f25945, 0x3211f32f1692decb, 0x325f36b3ab56e678, 0x3275f05999ece82e,
    0x33c619ae42749448, 0x398ffcf103fc9978, 0x3df3ced36e09f926, 0x3ed49b51a5794c17, 0x3eea5917c2bd638e,
    0x44baf4139e7c861b, 0x45b1ad30dad716a1, 0x4b4695f95ece61aa, 0x4ca103e27154aaf4, 0x515054784cdca48f,
    0x5c8c2e19160ec5e5, 0x5ccb5216f947819d, 0x5e61f6ffa83daae8, 0x65dcd072c90dd941, 0x66d1a33b696f75db,
    0x69be4d7dd3f822d5, 0x6b54d273453ccd7c, 0x6ea2dd6eb451a8ec, 0x714bdd4e127f98d9, 0x78a37163e809dc02,
    0x79e3ed355e09fa77, 0x7a4dd582e1798fa9, 0x7fab7913c1172489, 0x80a3a6ff27b09dba, 0x8da05acdf2ef37fb,
    0x927f00a346d34115, 0x94905a4a00bd5e69, 0x973f4d297aec741e, 0x98630cae6bd2a3fa, 0x9e442e90870ea404,
    0xaaf97a699d5506e2, 0xae3f6b5797757014, 0xb91e32bb3ece2e2c, 0xbbf874adbd7ed67e, 0xc0c9372989b9badd,
    0xc5b073996bf0aec4, 0xc7ddd6e39743898f, 0xc851672f7262aee8, 0xc9599dca9dfed2db, 0xca8799401453aa0c,
    0xcb3ef87efb8328f2, 0xcbc1194eb62e9ebb, 0xd123585d8afb1fa9, 0xd204cca4bf5b623d, 0xd52faf9faf94f2f1,
    0xd8173838d0ebed76, 0xdc64da620f364308, 0xe7e17d573bd940f7, 0xe8f6d6f193aa7412, 0xedba3a0fc7e230ef,
    0xf5ab19ea243ac98e, 0xfd4f66baadf5498c, 0xffa6331e8980adc2};

struct Texture {
    uint64_t hash;
    int64_t at, size;  // in the pak served
    int64_t offset, packed, unpacked;
    uint64_t attributes;
    uint32_t pak, reserved;
};

struct Source {
    std::vector<std::string> paks;  // the Steam copy's
    std::vector<int> fds;
    std::vector<Texture> textures;
    Bytes head;  // the pak's header and table
    int64_t end = 0;
};

std::vector<Texture> find_textures(const Source& steam, const std::string& romfs, const std::vector<std::string>& mod_roots) {
    std::vector<int> opened;
    auto add = [&](const std::string& folder, Table& into) {
        for (const std::string& pak : paks_in(folder)) {
            opened.push_back(open(pak.c_str(), O_RDONLY | O_CLOEXEC));
            if (!read_table(opened.back(), into)) printf("[pc textures] cannot read %s\n", pak.c_str());
        }
    };
    Table game, mods, pc;
    add(romfs, game);
    for (const std::string& root : mod_roots) add(root, mods);
    for (size_t i = 0; i < steam.fds.size(); i++)
        if (!read_table(steam.fds[i], pc)) printf("[pc textures] cannot read %s\n", steam.paks[i].c_str());

    std::vector<Entry> entries;
    for (const auto& [hash, entry] : game)
        if (entry.size > 64 && entry.size < kLargestNamed) entries.push_back(entry);
    std::unordered_set<std::string> names;
    std::mutex mutex;
    on_all_cores(entries.size(), [&](size_t i) {
        uint8_t type[4];
        if (!read_entry(entries[i], type, sizeof type) || load<uint32_t>(type) == kTexMagic || !memcmp(type, "MESH", 4)) return;
        Bytes file(entries[i].size);
        std::unordered_set<std::string> here;
        if (read_entry(entries[i], file.data(), file.size())) texture_names(file, here);
        std::lock_guard lock(mutex);
        names.merge(here);
    });

    const std::vector<std::string> all(names.begin(), names.end());
    std::vector<Texture> found;
    on_all_cores(all.size(), [&](size_t i) {
        const std::string file = all[i] + ".28";
        const uint64_t hash = path_hash("natives/NSW/" + file);
        const auto old = game.find(hash);
        auto larger = pc.end();
        for (const std::string& path : {"natives/STM/streaming/" + file, "natives/STM/streaming/" + file + ".STM", "natives/STM/" + file,
                                        "natives/STM/" + file + ".STM"})
            if (larger == pc.end()) larger = pc.find(path_hash(path));
        if (old == game.end() || larger == pc.end() || mods.count(hash) || std::ranges::binary_search(kNothingGained, hash)) return;
        const int streamed = game.count(path_hash("natives/NSW/streaming/" + file)) ? 2 : 1;  // that file is one more level, twice as wide
        uint8_t was[kTexHeader], header[kTexHeader];
        Shape shape;
        if (!read_entry(old->second, was, sizeof was) || !is_texture(was) || !read_entry(larger->second, header, sizeof header) ||
            !pc_shape(header, shape) || shape.width <= streamed * load<uint16_t>(was + 8) || shape.height <= streamed * load<uint16_t>(was + 10))
            return;
        const Entry& e = larger->second;
        const auto pak = std::find(steam.fds.begin(), steam.fds.end(), e.fd) - steam.fds.begin();
        const int64_t size = static_cast<int64_t>(shape.switch_size());
        std::lock_guard lock(mutex);
        found.push_back({hash, 0, size, e.offset, e.packed, e.size, e.attributes, static_cast<uint32_t>(pak), 0});
    });
    for (const int fd : opened) close(fd);
    std::sort(found.begin(), found.end(), [](const Texture& a, const Texture& b) { return a.hash < b.hash; });
    int64_t at = kPakHeader + kPakRow * found.size();
    for (Texture& t : found) t.at = at, at += t.size;
    return found;
}

// The Steam copy: steam_folder of mhr.ini, or the one in Steam's libraries
std::string steam_folder() {
    const ini::Values values = ini::read();
    if (const auto it = values.find("steam_folder"); it != values.end()) return it->second;
    const char* home = getenv("HOME");
    std::ifstream libraries(std::string(home ? home : "") + "/.local/share/Steam/steamapps/libraryfolders.vdf");
    for (std::string line; std::getline(libraries, line);) {
        const size_t key = line.find("\"path\""), end = line.rfind('"');
        if (key == std::string::npos) continue;
        const size_t start = line.find('"', key + 6);
        if (start >= end) continue;
        const std::string folder = line.substr(start + 1, end - start - 1) + "/steamapps/common/MonsterHunterRise";
        if (files::exists(folder + "/re_chunk_000.pak")) return folder;
    }
    return {};
}

// What the list depends on, to look for the textures again only when a pak changed
std::string fingerprint(const std::vector<std::string>& folders) {
    std::string text = "3\n";  // changes with what find_textures looks for
    for (const std::string& folder : folders)
        for (const std::string& pak : paks_in(folder)) {
            struct stat st{};
            stat(pak.c_str(), &st);
            text += pak + " " + std::to_string(st.st_size) + " " + std::to_string(st.st_mtim.tv_sec) + "\n";
        }
    return text;
}

bool load_list(const std::string& path, const std::string& stamp, std::vector<Texture>& textures) {
    std::ifstream file(path, std::ios::binary);
    std::string saved(stamp.size(), '\0');
    uint64_t count = 0;
    if (!file.read(saved.data(), saved.size()) || saved != stamp || !file.read(reinterpret_cast<char*>(&count), sizeof count) || count > 1'000'000)
        return false;
    textures.resize(count);
    return bool(file.read(reinterpret_cast<char*>(textures.data()), count * sizeof(Texture)));
}

void save_list(const std::string& path, const std::string& stamp, const std::vector<Texture>& textures) {
    const uint64_t count = textures.size();
    std::ofstream file(path, std::ios::binary);
    file << stamp;
    file.write(reinterpret_cast<const char*>(&count), sizeof count);
    file.write(reinterpret_cast<const char*>(textures.data()), count * sizeof(Texture));
    if (!file.flush()) printf("[pc textures] cannot write %s\n", path.c_str());
}

Source open_source(const std::string& romfs, const std::vector<std::string>& mod_roots) {
    Source s;
    if (!ini::on("pc_textures")) return s;
    if (!extended_memory()) {
        printf("[pc textures] off: the game runs out of texture memory with less than 12 GB of RAM\n");
        return s;
    }
    const std::string folder = steam_folder();
    s.paks = paks_in(folder.empty() ? "." : folder);
    if (folder.empty() || s.paks.empty()) {
        printf("[pc textures] no Steam copy found, its folder can be set with steam_folder\n");
        return s;
    }
    for (const std::string& pak : s.paks) s.fds.push_back(open(pak.c_str(), O_RDONLY | O_CLOEXEC));
    std::vector<std::string> folders{romfs, folder};
    folders.insert(folders.end(), mod_roots.begin(), mod_roots.end());
    const std::string stamp = fingerprint(folders), list = ini::data_dir() + "/pc_textures.bin";
    const auto start = std::chrono::steady_clock::now();
    if (!load_list(list, stamp, s.textures)) {
        s.textures = find_textures(s, romfs, mod_roots);
        if (!g_read_error) save_list(list, stamp, s.textures);
    }
    if (s.textures.empty()) return s;
    s.end = s.textures.back().at + s.textures.back().size;
    s.head.assign(kPakHeader + kPakRow * s.textures.size(), 0);
    store<uint32_t>(s.head.data(), kPakMagic);
    store<uint32_t>(s.head.data() + 4, 4);
    store<uint32_t>(s.head.data() + 8, static_cast<uint32_t>(s.textures.size()));
    uint8_t* row = s.head.data() + kPakHeader;
    for (const Texture& t : s.textures) {
        store(row, t.hash);
        store(row + 8, t.at);
        store(row + 16, t.size);
        store(row + 24, t.size);
        row += kPakRow;
    }
    printf("[pc textures] %zu from %s, %lld MB, list ready in %lld ms\n", s.textures.size(), folder.c_str(), static_cast<long long>(s.end >> 20),
           static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count()));
    return s;
}

const Source* g_source = nullptr;

// The texture in the Switch's layout. The last ones are kept: the game reads a file in pieces
std::shared_ptr<const Bytes> converted(const Texture& t) {
    struct Kept {
        int64_t at = -1;
        std::shared_ptr<const Bytes> bytes;
    };
    static std::mutex mutex;
    static std::array<Kept, 4> kept;
    static size_t next = 0;
    {
        std::lock_guard lock(mutex);
        for (const Kept& k : kept)
            if (k.at == t.at) return k.bytes;
    }
    Bytes pc(t.unpacked);
    auto out = std::make_shared<Bytes>();
    const Entry entry{g_source->fds[t.pak], t.offset, t.packed, t.unpacked, t.attributes};
    if (!read_entry(entry, pc.data(), pc.size()) || !to_switch(pc, *out) || out->size() != static_cast<size_t>(t.size)) {
        printf("[pc textures] cannot read %016llx from %s\n", static_cast<unsigned long long>(t.hash), g_source->paks[t.pak].c_str());
        return nullptr;
    }
    std::lock_guard lock(mutex);
    kept[next++ % kept.size()] = {t.at, out};
    return out;
}

}  // namespace

bool serves(const char* path, const std::string& romfs, const std::vector<std::string>& mod_roots) {
    if (strncmp(path, "rom:/re_chunk_000.pak.patch_", 28) != 0) return false;
    static const Source source = open_source(romfs, mod_roots);
    static const std::string last_pak = [&] {
        std::string last = "re_chunk_000.pak.patch_000.pak";
        auto note = [&](const std::string& folder) {
            for (const std::string& pak : paks_in(folder)) last = std::max(last, files::path(pak).filename().string());
        };
        note(romfs);
        for (const std::string& root : mod_roots) note(root);
        return last;
    }();
    g_source = &source;
    // The game asks for the number after the last one, and a later pak's files replace the earlier ones'
    return !source.textures.empty() && atoi(path + 28) == atoi(last_pak.c_str() + 23) + 1;
}

int64_t size() { return g_source->end; }

int64_t read(int64_t offset, void* buffer, size_t size) {
    const Source& s = *g_source;
    auto* out = static_cast<uint8_t*>(buffer);
    size_t done = 0;
    auto copy = [&](const Bytes& from, int64_t start) {
        const size_t skip = offset + done - start, n = std::min(size - done, from.size() - skip);
        memcpy(out + done, from.data() + skip, n);
        done += n;
    };
    if (offset < static_cast<int64_t>(s.head.size())) copy(s.head, 0);
    while (done < size && offset + static_cast<int64_t>(done) < s.end) {
        const int64_t here = offset + done;
        const auto after = std::upper_bound(s.textures.begin(), s.textures.end(), here, [](int64_t at, const Texture& t) { return at < t.at; });
        const Texture& t = *std::prev(after);
        const auto bytes = converted(t);
        if (!bytes) return -1;
        copy(*bytes, t.at);
    }
    return done;
}

}  // namespace nnsdk::steam_textures
