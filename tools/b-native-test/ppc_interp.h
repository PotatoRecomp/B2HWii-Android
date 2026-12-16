// A small PowerPC interpreter for the host checks of the natives that replace guest functions: it runs
// a function's own bytes from main.dol, so the native is checked against the game's code and not
// against a second reading of it. Integer, branch and condition-register instructions as the Gekko
// defines them (XER[CA] included), the scalar double loads, stores and arithmetic a few library
// routines use, the single-precision arithmetic of the matrix library (C_MTXLookAt), and nothing it
// does not know: an unknown instruction stops the run. Guest RAM is a flat 24 MiB at 0x80000000
// (`g_ram`). With `g_followCalls` set, bl calls into the callee (LR saved and restored by the guest code
// as usual) instead of asking which targets may be skipped; `g_nativeCall` can do a call in C++ instead
// (a paired-single helper the interpreter does not carry, such as VECNormalize).
#pragma once
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace ppc {

constexpr uint32_t kBase = 0x80000000u, kSize = 0x01800000u;
inline uint8_t* g_ram = nullptr;
inline bool g_followCalls = false;

inline uint8_t* At(uint32_t a, uint32_t n) {
    if (a < kBase || uint64_t(a) + n > uint64_t(kBase) + kSize) {
        std::fprintf(stderr, "bad address %08X\n", a);
        std::exit(2);
    }
    return g_ram + (a - kBase);
}
inline uint32_t R8(uint32_t a) { return *At(a, 1); }
inline uint32_t R16(uint32_t a) { const uint8_t* p = At(a, 2); return (uint32_t(p[0]) << 8) | p[1]; }
inline uint32_t R32(uint32_t a) { uint32_t v; std::memcpy(&v, At(a, 4), 4); return __builtin_bswap32(v); }
inline uint64_t R64(uint32_t a) { return (uint64_t(R32(a)) << 32) | R32(a + 4); }
inline void W8(uint32_t a, uint32_t v) { *At(a, 1) = uint8_t(v); }
inline void W16(uint32_t a, uint32_t v) { uint8_t* p = At(a, 2); p[0] = uint8_t(v >> 8); p[1] = uint8_t(v); }
inline void W32(uint32_t a, uint32_t v) { v = __builtin_bswap32(v); std::memcpy(At(a, 4), &v, 4); }
inline void W64(uint32_t a, uint64_t v) { W32(a, uint32_t(v >> 32)); W32(a + 4, uint32_t(v)); }

struct State {
    uint32_t r[32] = {};
    uint64_t f[32] = {};  // FPR bits (ps0 as a double)
    uint32_t cr = 0, ctr = 0, lr = 0;
    bool ca = false, so = false;
    long steps = 0;
};

// A bl whose target this returns true for is done (by it, on the registers and RAM) instead of followed.
inline bool (*g_nativeCall)(uint32_t target, State& s) = nullptr;

inline double D(uint64_t b) { return std::bit_cast<double>(b); }
inline uint64_t B(double d) { return std::bit_cast<uint64_t>(d); }
inline uint32_t Rotl(uint32_t v, int n) { n &= 31; return n ? (v << n) | (v >> (32 - n)) : v; }
inline uint32_t Mask(int mb, int me) {
    uint32_t m = 0;
    for (int i = mb;; i = (i + 1) & 31) { m |= 0x80000000u >> i; if (i == me) break; }
    return m;
}
inline bool CrBit(const State& s, int bit) { return (s.cr >> (31 - bit)) & 1; }
inline void SetCrBit(State& s, int bit, bool v) {
    const uint32_t m = 0x80000000u >> bit;
    s.cr = v ? (s.cr | m) : (s.cr & ~m);
}
inline void SetCrField(State& s, int field, bool lt, bool gt, bool eq, bool so) {
    const uint32_t v = (lt ? 8u : 0u) | (gt ? 4u : 0u) | (eq ? 2u : 0u) | (so ? 1u : 0u);
    const int shift = 28 - 4 * field;
    s.cr = (s.cr & ~(0xFu << shift)) | (v << shift);
}
inline void Record(State& s, uint32_t v) { SetCrField(s, 0, int32_t(v) < 0, int32_t(v) > 0, v == 0, s.so); }
inline void FCompare(State& s, int field, double a, double b) {
    const bool un = std::isnan(a) || std::isnan(b);
    SetCrField(s, field, !un && a < b, !un && a > b, !un && a == b, un);
}
// a + b + carry-in with XER[CA] out, as addic/subfic/adde compute it.
inline uint32_t AddCarry(State& s, uint32_t a, uint32_t b, uint32_t cin) {
    const uint64_t sum = uint64_t(a) + b + cin;
    s.ca = (sum >> 32) != 0;
    return uint32_t(sum);
}

// Runs from `pc` until the function returns to `s.lr`'s sentinel. `allowedCall` says what a bl does:
// false (0) stops the run, true (1) skips the call (register save/restore helpers that only touch the
// stack), 2 follows it into the callee, which returns through LR as the guest's would.
template <typename AllowedCall>
inline void Run(uint32_t pc, State& s, AllowedCall&& allowedCall) {
    constexpr uint32_t kReturn = 0xDEAD0000u;
    s.lr = kReturn;
    for (; s.steps < 100'000'000; ++s.steps) {
        if (pc == kReturn) return;
        const uint32_t w = R32(pc);
        const int op = w >> 26, rd = (w >> 21) & 31, ra = (w >> 16) & 31, rb = (w >> 11) & 31;
        const int16_t simm = int16_t(w & 0xFFFF);
        const uint16_t uimm = uint16_t(w & 0xFFFF);
        const uint32_t ea0 = (ra ? s.r[ra] : 0) + uint32_t(int32_t(simm));
        const bool rc = w & 1;
        uint32_t next = pc + 4;
        auto branchTaken = [&](int bo, int bi) {
            if (!(bo & 4)) --s.ctr;
            const bool ctrOk = (bo & 4) || ((s.ctr != 0) != bool(bo & 2));
            const bool condOk = (bo & 16) || (CrBit(s, bi) == bool(bo & 8));
            return ctrOk && condOk;
        };
        switch (op) {
        case 7: s.r[rd] = uint32_t(int32_t(s.r[ra]) * int32_t(simm)); break;  // mulli
        case 8: s.r[rd] = AddCarry(s, ~s.r[ra], uint32_t(int32_t(simm)), 1); break;  // subfic
        case 10: {  // cmpli
            const uint32_t a = s.r[ra];
            SetCrField(s, rd >> 2, a < uimm, a > uimm, a == uimm, s.so);
            break;
        }
        case 11: {  // cmpi
            const int32_t a = int32_t(s.r[ra]);
            SetCrField(s, rd >> 2, a < simm, a > simm, a == simm, s.so);
            break;
        }
        case 12: s.r[rd] = AddCarry(s, s.r[ra], uint32_t(int32_t(simm)), 0); break;  // addic
        case 13: s.r[rd] = AddCarry(s, s.r[ra], uint32_t(int32_t(simm)), 0); Record(s, s.r[rd]); break;  // addic.
        case 14: s.r[rd] = (ra ? s.r[ra] : 0) + uint32_t(int32_t(simm)); break;  // addi
        case 15: s.r[rd] = (ra ? s.r[ra] : 0) + (uint32_t(uimm) << 16); break;  // addis
        case 16: {  // bc
            if (w & 2) goto bad;
            if (w & 1) goto bad;
            if (branchTaken(rd, ra)) next = pc + int32_t(int16_t(w & 0xFFFC));
            break;
        }
        case 18: {  // b / bl
            int32_t li = int32_t(w & 0x03FFFFFC);
            if (li & 0x02000000) li |= ~0x03FFFFFF;
            const uint32_t target = pc + li;
            if (w & 2) goto bad;
            if (w & 1) {
                if (g_nativeCall != nullptr && g_nativeCall(target, s)) break;
                const int verdict = g_followCalls ? 2 : static_cast<int>(allowedCall(target));
                if (verdict == 0) goto bad;
                if (verdict == 2) {
                    s.lr = pc + 4;
                    next = target;
                }
            } else {
                next = target;
            }
            break;
        }
        case 19: {
            const int xo = (w >> 1) & 0x3FF;
            if (xo == 16) {  // bclr
                if (w & 1) goto bad;
                if (branchTaken(rd, ra)) next = s.lr & ~3u;
            } else if (xo == 449) {  // cror
                SetCrBit(s, rd, CrBit(s, ra) || CrBit(s, rb));
            } else {
                goto bad;
            }
            break;
        }
        case 20: {  // rlwimi
            const uint32_t m = Mask((w >> 6) & 31, (w >> 1) & 31);
            s.r[ra] = (Rotl(s.r[rd], rb) & m) | (s.r[ra] & ~m);
            if (rc) Record(s, s.r[ra]);
            break;
        }
        case 21: {  // rlwinm
            s.r[ra] = Rotl(s.r[rd], rb) & Mask((w >> 6) & 31, (w >> 1) & 31);
            if (rc) Record(s, s.r[ra]);
            break;
        }
        case 24: s.r[ra] = s.r[rd] | uimm; break;                    // ori
        case 25: s.r[ra] = s.r[rd] | (uint32_t(uimm) << 16); break;  // oris
        case 26: s.r[ra] = s.r[rd] ^ uimm; break;                    // xori
        case 27: s.r[ra] = s.r[rd] ^ (uint32_t(uimm) << 16); break;  // xoris
        case 28: s.r[ra] = s.r[rd] & uimm; Record(s, s.r[ra]); break;  // andi.
        case 31: {
            const int xo = (w >> 1) & 0x3FF;
            const uint32_t eax = (ra ? s.r[ra] : 0) + s.r[rb];
            uint32_t result = 0;
            bool writesRa = false, writesRd = false;
            switch (xo) {
            case 0: {  // cmp
                const int32_t a = int32_t(s.r[ra]), b = int32_t(s.r[rb]);
                SetCrField(s, rd >> 2, a < b, a > b, a == b, s.so);
                break;
            }
            case 32: {  // cmpl
                const uint32_t a = s.r[ra], b = s.r[rb];
                SetCrField(s, rd >> 2, a < b, a > b, a == b, s.so);
                break;
            }
            case 266: result = s.r[ra] + s.r[rb]; writesRd = true; break;   // add
            case 40: result = s.r[rb] - s.r[ra]; writesRd = true; break;    // subf
            case 104: result = 0u - s.r[ra]; writesRd = true; break;        // neg
            case 28: result = s.r[rd] & s.r[rb]; writesRa = true; break;    // and
            case 60: result = s.r[rd] & ~s.r[rb]; writesRa = true; break;   // andc
            case 444: result = s.r[rd] | s.r[rb]; writesRa = true; break;   // or
            case 124: result = ~(s.r[rd] | s.r[rb]); writesRa = true; break;  // nor
            case 316: result = s.r[rd] ^ s.r[rb]; writesRa = true; break;   // xor
            case 24: {  // slw
                const uint32_t n = s.r[rb] & 63;
                result = n > 31 ? 0 : s.r[rd] << n;
                writesRa = true;
                break;
            }
            case 536: {  // srw
                const uint32_t n = s.r[rb] & 63;
                result = n > 31 ? 0 : s.r[rd] >> n;
                writesRa = true;
                break;
            }
            case 824: {  // srawi
                const int32_t v = int32_t(s.r[rd]);
                const int n = rb;
                result = uint32_t(n ? (v >> n) : v);
                s.ca = v < 0 && n && (uint32_t(v) & ((1u << n) - 1)) != 0;
                writesRa = true;
                break;
            }
            case 339: {  // mfspr
                const int spr = ra | (rb << 5);
                if (spr == 8) s.r[rd] = s.lr; else if (spr == 9) s.r[rd] = s.ctr; else goto bad;
                break;
            }
            case 467: {  // mtspr
                const int spr = ra | (rb << 5);
                if (spr == 8) s.lr = s.r[rd]; else if (spr == 9) s.ctr = s.r[rd]; else goto bad;
                break;
            }
            case 23: s.r[rd] = R32(eax); break;                  // lwzx
            case 87: s.r[rd] = R8(eax); break;                   // lbzx
            case 151: W32(eax, s.r[rd]); break;                  // stwx
            case 215: W8(eax, s.r[rd]); break;                   // stbx
            case 279: s.r[rd] = R16(eax); break;                 // lhzx
            case 407: W16(eax, s.r[rd]); break;                  // sthx
            default: goto bad;
            }
            if (writesRd) { s.r[rd] = result; if (rc) Record(s, result); }
            else if (writesRa) { s.r[ra] = result; if (rc) Record(s, result); }
            else if (rc) goto bad;
            break;
        }
        case 32: s.r[rd] = R32(ea0); break;                                   // lwz
        case 33: s.r[rd] = R32(ea0); s.r[ra] = ea0; break;                    // lwzu
        case 34: s.r[rd] = R8(ea0); break;                                    // lbz
        case 35: s.r[rd] = R8(ea0); s.r[ra] = ea0; break;                     // lbzu
        case 36: W32(ea0, s.r[rd]); break;                                    // stw
        case 37: W32(ea0, s.r[rd]); s.r[ra] = ea0; break;                     // stwu
        case 38: W8(ea0, s.r[rd]); break;                                     // stb
        case 39: W8(ea0, s.r[rd]); s.r[ra] = ea0; break;                      // stbu
        case 40: s.r[rd] = R16(ea0); break;                                   // lhz
        case 42: s.r[rd] = uint32_t(int32_t(int16_t(R16(ea0)))); break;       // lha
        case 44: W16(ea0, s.r[rd]); break;                                    // sth
        case 48: s.f[rd] = B(double(std::bit_cast<float>(R32(ea0)))); break;  // lfs
        case 50: s.f[rd] = R64(ea0); break;                                   // lfd
        case 52: W32(ea0, std::bit_cast<uint32_t>(float(D(s.f[rd])))); break; // stfs
        case 54: W64(ea0, s.f[rd]); break;                                    // stfd
        case 59: {  // single precision: the double result rounded to a float, as the Gekko stores it
            const int xo5 = (w >> 1) & 31, rcf = (w >> 6) & 31;
            if (rc) goto bad;
            const double a = D(s.f[ra]), b = D(s.f[rb]), c = D(s.f[rcf]);
            double r;
            if (xo5 == 18) r = a / b;                 // fdivs
            else if (xo5 == 20) r = a - b;            // fsubs
            else if (xo5 == 21) r = a + b;            // fadds
            else if (xo5 == 25) r = a * c;            // fmuls
            else if (xo5 == 28) r = a * c - b;        // fmsubs
            else if (xo5 == 29) r = a * c + b;        // fmadds
            else if (xo5 == 30) r = -(a * c - b);     // fnmsubs
            else if (xo5 == 31) r = -(a * c + b);     // fnmadds
            else goto bad;
            s.f[rd] = B(double(float(r)));
            break;
        }
        case 63: {
            const int xo10 = (w >> 1) & 0x3FF, xo5 = (w >> 1) & 31, rcf = (w >> 6) & 31;
            if (rc) goto bad;
            if (xo10 == 32 || xo10 == 0) FCompare(s, rd >> 2, D(s.f[ra]), D(s.f[rb]));  // fcmpo / fcmpu
            else if (xo10 == 72) s.f[rd] = s.f[rb];                                    // fmr
            else if (xo10 == 40) s.f[rd] = s.f[rb] ^ 0x8000000000000000ull;            // fneg
            else if (xo10 == 264) s.f[rd] = s.f[rb] & ~0x8000000000000000ull;          // fabs
            else if (xo10 == 15) {                                                      // fctiwz
                // The runtime's: NaN and the low end to INT_MIN, the high end to INT_MAX, the word in
                // the low half and zero above it (PpcClampIntegerWordInline, PpcPackIntegerWordInline).
                const double v = D(s.f[rb]);
                const int32_t i = std::isnan(v) || v <= -2147483648.0 ? INT32_MIN
                                  : v >= 2147483647.0                 ? INT32_MAX
                                                                      : int32_t(v);
                s.f[rd] = uint32_t(i);
            }
            else if (xo5 == 25) s.f[rd] = B(D(s.f[ra]) * D(s.f[rcf]));                 // fmul
            else if (xo5 == 21) s.f[rd] = B(D(s.f[ra]) + D(s.f[rb]));                  // fadd
            else if (xo5 == 20) s.f[rd] = B(D(s.f[ra]) - D(s.f[rb]));                  // fsub
            else goto bad;
            break;
        }
        default:
        bad:
            std::fprintf(stderr, "unsupported instruction %08X at %08X\n", w, pc);
            std::exit(2);
        }
        pc = next;
    }
    std::fprintf(stderr, "runaway\n");
    std::exit(2);
}

// main.dol's text and data sections into guest RAM.
inline void LoadDol(const char* path, std::vector<uint8_t>& ram) {
    FILE* f = std::fopen(path, "rb");
    if (!f) { std::perror(path); std::exit(2); }
    std::vector<uint8_t> d;
    uint8_t buf[65536];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) d.insert(d.end(), buf, buf + n);
    std::fclose(f);
    auto be = [&](size_t o) { uint32_t v; std::memcpy(&v, &d[o], 4); return __builtin_bswap32(v); };
    ram.assign(kSize, 0);
    for (int i = 0; i < 18; ++i) {
        const uint32_t off = be(i * 4), addr = be(0x48 + i * 4), size = be(0x90 + i * 4);
        if (size && addr >= kBase && addr + size <= kBase + kSize) std::memcpy(&ram[addr - kBase], &d[off], size);
    }
}

} // namespace ppc
