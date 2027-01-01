// Faults in MH Rise 16.0.2's own code that show on the port, corrected in memory before the game starts

#include <cmath>
#include <cstdio>
#include <cstring>
#include <iterator>

#include "nnsdk/nvn/hdr.h"
#include "nnsdk/runtime.h"

namespace {

bool holds(size_t offset, uint32_t instruction) {
    uint32_t code;
    if (nnsdk::host().main_text_size < offset + sizeof code) return false;
    memcpy(&code, nnsdk::host().main_base + offset, sizeof code);
    return code == instruction;
}

constexpr uint32_t bl(size_t from, size_t to) {
    return 0x94000000u | (static_cast<uint32_t>((static_cast<int64_t>(to) - static_cast<int64_t>(from)) / 4) & 0x3FFFFFF);
}

// Fade of an effect's trail: with a NaN or infinite position no point is found where the fade starts, the game takes 0
// and its loop counts down past it (crash at main+0x6d65ddc). 1 is the lowest its search can find
void fix_trail_fade() {
    constexpr size_t kNotFound = 0x6d65d54;
    constexpr uint32_t kMovW24Zero = 0x2a1f03f8, kMovW24One = 0x52800038;
    if (holds(kNotFound, kMovW24Zero) && nnsdk::write_main_code(kNotFound, kMovW24One))
        printf("[game fix] effect trail fade\n");
}

// Camera damping: the Switch version raises the share of the way per frame to a power of the 60 Hz frames passed, right at
// 30 fps only. The PC version (16.0.2) multiplies by the frames
float follow_player(float share, float exponent) { return share * fminf(2 / exponent, 2); }  // exponent: 2 / frames
float follow_fixed(float share, float exponent) { return share * 2 * exponent; }             // exponent: frames / 2

template <size_t N>
bool replace_powf(const size_t (&calls)[N], size_t padding, float (*function)(float, float)) {
    constexpr size_t kPowf = 0x7d428a0;
    const uint64_t address = reinterpret_cast<uint64_t>(function);
    const uint32_t jump[] = {0x58000051, 0xD61F0220,  // ldr x17, address; br x17
                             static_cast<uint32_t>(address), static_cast<uint32_t>(address >> 32)};
    for (size_t call : calls)
        if (!holds(call, bl(call, kPowf))) return false;
    for (size_t k = 0; k < std::size(jump); k++)
        if (!holds(padding + 4 * k, 0) || !nnsdk::write_main_code(padding + 4 * k, jump[k])) return false;
    for (size_t call : calls)
        if (!nnsdk::write_main_code(call, bl(call, padding))) return false;
    return true;
}

void fix_camera_follow() {
    constexpr size_t kPadding = 0x7d46bc0;  // zeros between the end of the code and the end of its page
    constexpr size_t kCalcDampingForEachAxis[] = {0x65438a8, 0x65438b8, 0x65438c8};
    constexpr size_t kDampingVec3[] = {0x6809958, 0x6809a04};  // inlined in FixedCamera.CalcFixedCamera_Const.Update
    if (replace_powf(kCalcDampingForEachAxis, kPadding, follow_player)) printf("[game fix] camera follow\n");
    if (replace_powf(kDampingVec3, kPadding + 16, follow_fixed)) printf("[game fix] fixed camera follow\n");
}

// The game keeps at most 2 GB for textures. A cutscene with pc_textures needs more and crashes without it (main+0x77116b0)
void raise_texture_memory() {
    constexpr size_t kLimit = 0x771b514;
    constexpr uint32_t kMovW2TwoGb = 0x52b00002, kMovW2ThreeGb = 0x52b80002;
    if (nnsdk::extended_memory() && holds(kLimit, kMovW2TwoGb) && nnsdk::write_main_code(kLimit, kMovW2ThreeGb))
        printf("[game fix] 3 GB of texture memory\n");
}

bool g_hdr_tone_map = false;

// Scene in HDR (<data>/hdr, at start): the post process asks the renderer's features whether the display is HDR, and
// then leaves out the tone mapping's clamp at 1. The output pass has to go on writing sRGB: the port makes the HDR10
// picture from it (hdr10.comp)
void tone_map_for_hdr() {
    struct Read {
        size_t offset;
        uint32_t load;  // ldr or ldrb wN, [xM, #2892]
    };
    constexpr Read kReads[] = {{0x7786938, 0x396d3108}, {0x7786c10, 0x396d3108}, {0x7787340, 0x396d314a},
                               {0x7825540, 0x396d3108}, {0x7827828, 0xb94b4d29}, {0x7828d14, 0x396d3129},
                               {0x7829904, 0x396d3129}};
    constexpr uint32_t kMovHdrBit = 0x52800200;  // mov wN, #0x10
    for (const Read& read : kReads)
        if (!holds(read.offset, read.load)) return;
    for (const Read& read : kReads)
        if (!nnsdk::write_main_code(read.offset, kMovHdrBit | (read.load & 31))) return;
    g_hdr_tone_map = true;
    printf("[game fix] tone mapping for HDR\n");
}

}  // namespace

void nnsdk::set_scene_peak(float peak) {
    if (!g_hdr_tone_map) return;
    constexpr size_t kRenderSettings = 0x1295b5c0, kDisplayMaxNits = 112;
    uint8_t* settings;
    memcpy(&settings, host().main_base + kRenderSettings, sizeof settings);
    if (!settings) return;
    const float nits = peak * 100;  // the game's white is 100
    memcpy(settings + kDisplayMaxNits, &nits, sizeof nits);
}

void nnsdk::fix_game_code() {
    fix_trail_fade();
    fix_camera_follow();
    raise_texture_memory();
    if (nvn::hdr::wanted()) tone_map_for_hdr();
}
