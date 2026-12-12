#pragma once
// Finds the game's busy-wait loops in its AArch64 text (used by spin.cpp; kept free of the loader so a host test can
// feed it plain instruction words).
//
// A busy wait here is a short loop that can only end because another thread changed memory: its body is loads,
// flag-only compares and conditional branches, nothing else. Every register it writes is written before it is read in
// the same pass, so nothing in it counts, walks a pointer or otherwise moves on by itself. Anything with a store, a
// call, an exclusive pair, an `svc` or a system register is left alone.

#include <cstddef>
#include <cstdint>
#include <vector>

namespace spin {

struct Loop {
    size_t head;  // word index of the loop's first instruction
    size_t edge;  // word index of the branch that goes back to it
};

namespace detail {

inline int64_t sext(uint32_t v, int bits) {
    const int64_t m = int64_t{1} << (bits - 1);
    return (static_cast<int64_t>(v) ^ m) - m;
}

struct Regs {
    uint32_t reads = 0, writes = 0;  // x0..x30 as bits; sp and zr are not tracked
};

inline void rd(Regs& r, uint32_t n) {
    if (n < 31) r.reads |= 1u << n;
}
inline void wr(Regs& r, uint32_t n) {
    if (n < 31) r.writes |= 1u << n;
}

// Branch at word k: its target word index, or false if it isn't a direct branch.
inline bool branch_target(uint32_t insn, size_t k, bool& conditional, int64_t& target) {
    if ((insn & 0xFC000000) == 0x14000000) {  // b
        conditional = false;
        target = static_cast<int64_t>(k) + sext(insn & 0x3FFFFFF, 26);
        return true;
    }
    if ((insn & 0xFF000010) == 0x54000000 || (insn & 0x7E000000) == 0x34000000) {  // b.cond, cbz, cbnz
        conditional = true;
        target = static_cast<int64_t>(k) + sext((insn >> 5) & 0x7FFFF, 19);
        return true;
    }
    if ((insn & 0x7E000000) == 0x36000000) {  // tbz, tbnz
        conditional = true;
        target = static_cast<int64_t>(k) + sext((insn >> 5) & 0x3FFF, 14);
        return true;
    }
    return false;
}

// What a body instruction reads and writes, or false when it isn't one a busy wait may have. `load` is set for the
// ones that read memory.
inline bool classify(uint32_t insn, Regs& r, bool& load) {
    load = false;
    const uint32_t rt = insn & 31, rn = (insn >> 5) & 31, rm = (insn >> 16) & 31;
    if (insn == 0xD503201F || insn == 0xD503203F) return true;  // nop, yield
    if ((insn & 0xFFFFF0FF) == 0xD50330BF) return true;         // dmb
    // Loads: unsigned offset, unscaled, register offset (none of them with write-back, none of them SIMD).
    const uint32_t size = insn >> 30, opc = (insn >> 22) & 3;
    const bool plain_load = opc != 0 && !(size == 3 && opc >= 2);
    if ((insn & 0x3F000000) == 0x39000000 && plain_load) {
        load = true;
        rd(r, rn);
        wr(r, rt);
        return true;
    }
    if ((insn & 0x3F200C00) == 0x38000000 && plain_load) {
        load = true;
        rd(r, rn);
        wr(r, rt);
        return true;
    }
    if ((insn & 0x3F200C00) == 0x38200800 && plain_load) {
        load = true;
        rd(r, rn);
        rd(r, rm);
        wr(r, rt);
        return true;
    }
    if ((insn & 0x3FFFFC00) == 0x08DFFC00) {  // ldar, ldarb, ldarh
        load = true;
        rd(r, rn);
        wr(r, rt);
        return true;
    }
    // Compares that only set flags (cmp, cmn, tst).
    if ((insn & 0x7F80001F) == 0x7100001F || (insn & 0x7F80001F) == 0x3100001F ||
        (insn & 0x7F80001F) == 0x7200001F) {  // immediate
        rd(r, rn);
        return true;
    }
    if ((insn & 0x7F20001F) == 0x6B00001F || (insn & 0x7F20001F) == 0x2B00001F ||
        (insn & 0x7F20001F) == 0x6A00001F) {  // shifted register
        rd(r, rn);
        rd(r, rm);
        return true;
    }
    // Masking what was just loaded: and (immediate), ubfm (ubfx, lsr, ...), movz, movn.
    if (rt != 31 && (insn & 0x7F800000) == 0x12000000) {
        rd(r, rn);
        wr(r, rt);
        return true;
    }
    if (((insn & 0x7FC00000) == 0x53000000 || (insn & 0xFFC00000) == 0xD3400000) && rt != 31) {
        rd(r, rn);
        wr(r, rt);
        return true;
    }
    if (rt != 31 && ((insn & 0x7F800000) == 0x52800000 || (insn & 0x7F800000) == 0x12800000)) {
        wr(r, rt);
        return true;
    }
    return false;
}

// The registers a conditional branch reads.
inline void branch_reads(uint32_t insn, Regs& r) {
    if ((insn & 0x7E000000) == 0x34000000 || (insn & 0x7E000000) == 0x36000000) rd(r, insn & 31);
}

}  // namespace detail

constexpr size_t kMaxBody = 12;  // words, back edge included

// Every busy-wait loop in text[0..words). Call with words of the code only.
inline std::vector<Loop> find_loops(const uint32_t* text, size_t words) {
    std::vector<Loop> out;
    for (size_t b = 1; b < words; b++) {
        bool cond = false;
        int64_t target = 0;
        if (!detail::branch_target(text[b], b, cond, target)) continue;
        if (target >= static_cast<int64_t>(b) || static_cast<int64_t>(b) - target >= static_cast<int64_t>(kMaxBody)) continue;
        const size_t t = static_cast<size_t>(target);

        uint32_t written = 0, live_in = 0;
        bool any_load = false, exit_branch = cond, ok = true;
        auto account = [&](const detail::Regs& r) {
            live_in |= r.reads & ~written;
            if (r.writes & live_in) ok = false;  // read first and changed after: it counts or walks
            written |= r.writes;
        };
        for (size_t k = t; k < b && ok; k++) {
            const uint32_t insn = text[k];
            bool c2 = false;
            int64_t t2 = 0;
            detail::Regs r;
            if (detail::branch_target(insn, k, c2, t2)) {
                if (t2 <= static_cast<int64_t>(k)) {  // another way back: a nested loop
                    ok = false;
                    break;
                }
                if (c2) detail::branch_reads(insn, r);
                exit_branch = exit_branch || c2;
                account(r);
                continue;
            }
            bool load = false;
            if (!detail::classify(insn, r, load)) {
                ok = false;
                break;
            }
            any_load = any_load || load;
            account(r);
        }
        if (!ok) continue;
        detail::Regs edge;
        detail::branch_reads(text[b], edge);
        account(edge);
        if (ok && any_load && exit_branch) out.push_back({t, b});
    }
    return out;
}

}  // namespace spin
