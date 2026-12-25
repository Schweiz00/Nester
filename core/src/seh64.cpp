#include "seh64.h"

namespace nester::seh64 {
using namespace x86;

bool directory(Emulator& e, u64 base, u32& rva, u32& size) {
  rva = size = 0;
  if (e.get<u16>(base) != 0x5A4D) return false;
  const u64 nt = base + e.get<u32>(base + 0x3C);
  if (e.get<u32>(nt) != 0x4550 || e.get<u16>(nt + 0x18) != 0x20B || e.get<u32>(nt + 0x18 + 0x6C) <= 3) return false;
  rva = e.get<u32>(nt + 0x18 + 0x70 + 3 * 8), size = e.get<u32>(nt + 0x18 + 0x70 + 3 * 8 + 4);
  return rva && size >= 12;
}

bool lookup(Emulator& e, u64 base, u32 rva, u32 size, u64 ip, Function& out) {
  if (ip < base || !rva || size < 12) return false;
  const u64 off = ip - base;
  if (off >> 32) return false;
  size_t lo = 0, hi = size / 12;
  while (lo < hi) {  // kayıtlar başlangıca göre sıralı
    const size_t mid = (lo + hi) / 2;
    const u64 at = base + rva + mid * 12;
    const u32 b = e.get<u32>(at), en = e.get<u32>(at + 4);
    if (off < b) hi = mid;
    else if (off >= en) lo = mid + 1;
    else return out = {at, b, en, e.get<u32>(at + 8)}, true;
  }
  return false;
}

namespace {

// Bölüm sonu mu: add/lea rsp, pop'lar, ret ya da işlev dışına jmp
bool inEpilog(Emulator& e, u64 pc, u64 base, const Function& f) {
  u8 b[16]{};
  e.read(pc, b, sizeof b);
  size_t i = 0;
  if ((b[0] & 0xF8) == 0x48) {
    if (b[0] == 0x48 && b[1] == 0x81 && b[2] == 0xC4) i = 7;
    else if (b[0] == 0x48 && b[1] == 0x83 && b[2] == 0xC4) i = 4;
    else if (b[1] == 0x8D && !(b[0] & 6) && (b[2] >> 3 & 7) == 4 && (b[2] & 7) != 4 && (b[2] >> 6) == 1) i = 4;
    else if (b[1] == 0x8D && !(b[0] & 6) && (b[2] >> 3 & 7) == 4 && (b[2] & 7) != 4 && (b[2] >> 6) == 2) i = 7;
  }
  for (int n = 0; n < 16; n++) {
    u8 x[8]{};
    e.read(pc + i, x, sizeof x);
    size_t k = 0;
    if ((x[0] & 0xF0) == 0x40) k = 1;
    const u8 op = x[k];
    if (op >= 0x58 && op <= 0x5F) {
      i += k + 1;
      continue;
    }
    if (op == 0xC3 || op == 0xC2) return true;
    if (op == 0xF3) return x[k + 1] == 0xC3;
    if (op == 0xFF && x[k + 1] == 0x25) return true;  // jmp [rip+n]: kuyruk çağrısı
    if (op == 0xE9 || op == 0xEB) {
      const u64 at = pc + i + k + (op == 0xE9 ? 5 + (u64)(i64)(i32)(x[k + 1] | x[k + 2] << 8 | x[k + 3] << 16 | (u32)x[k + 4] << 24) : 2 + (u64)(i64)(i8)x[k + 1]);
      return at < base + f.begin || at >= base + f.end;
    }
    return false;
  }
  return false;
}

void runEpilog(Emulator& e, u64 pc, Emulator::Cpu& c) {
  u8 b[8]{};
  e.read(pc, b, sizeof b);
  if ((b[0] & 0xF8) == 0x48) {
    if (b[1] == 0x81 && b[2] == 0xC4) c.reg[RSP] += (u64)(i64)(i32)(b[3] | b[4] << 8 | b[5] << 16 | (u32)b[6] << 24), pc += 7;
    else if (b[1] == 0x83 && b[2] == 0xC4) c.reg[RSP] += (u64)(i64)(i8)b[3], pc += 4;
    else if (b[1] == 0x8D) {
      const u64 r = c.reg[(b[2] & 7) + (b[0] & 1 ? 8 : 0)];
      if ((b[2] >> 6) == 1) c.reg[RSP] = r + (u64)(i64)(i8)b[3], pc += 4;
      else c.reg[RSP] = r + (u64)(i64)(i32)(b[3] | b[4] << 8 | b[5] << 16 | (u32)b[6] << 24), pc += 7;
    }
  }
  for (int n = 0; n < 16; n++) {
    e.read(pc, b, sizeof b);
    size_t k = (b[0] & 0xF0) == 0x40;
    if (b[k] < 0x58 || b[k] > 0x5F) break;
    c.reg[(b[k] & 7) + (k && (b[0] & 1) ? 8 : 0)] = e.get<u64>(c.reg[RSP]), c.reg[RSP] += 8, pc += k + 1;
  }
  e.read(pc, b, sizeof b);
  const size_t k = (b[0] & 0xF0) == 0x40;
  c.ip = e.get<u64>(c.reg[RSP]), c.reg[RSP] += 8;
  if (b[k] == 0xC2) c.reg[RSP] += (u64)(b[k + 1] | b[k + 2] << 8);
}

}  // namespace

bool unwind(Emulator& e, u64 base, const Function& first, Emulator::Cpu& c, u32 type, Unwound& out) {
  out = {};
  Function f = first;
  const u64 pc = c.ip;
  u64 frame = c.reg[RSP];
  bool mach = false, primary = true, inProlog = false;
  for (int depth = 0; depth < 32; depth++) {
    const u64 ui = base + f.unwind;
    u8 h[4]{};
    if (!e.read(ui, h, 4)) return false;
    const u8 ver = h[0] & 7, flags = h[0] >> 3, prolog = h[1], count = h[2], freg = h[3] & 15, foff = h[3] >> 4;
    if (ver != 1 && ver != 2) return false;
    u64 at = ~0ull;  // işlev başından uzaklık; ~0: prolog dışında
    if (primary) {
      const u64 off = pc - base - f.begin;
      if (off < prolog) at = off, inProlog = true;
      else if (count && inEpilog(e, pc, base, f)) return runEpilog(e, pc, c), out.frame = frame, true;
    }
    std::vector<u16> code(count);
    if (count && !e.read(ui + 4, code.data(), count * 2u)) return false;
    if (primary && freg) {  // çerçeve yazmacı kurulduysa EstablisherFrame ondan hesaplanır
      bool set = !inProlog;
      for (size_t i = 0; i < count && !set; i++)
        if ((code[i] >> 8 & 15) == 3 && (code[i] & 0xFF) <= at) set = true;
      if (set) frame = c.reg[freg] - foff * 16ull;
    }
    for (size_t i = 0; i < count;) {
      const u8 off = code[i] & 0xFF, op = code[i] >> 8 & 15, info = code[i] >> 12;
      size_t n = 1;
      switch (op) {
        case 1: n = info ? 3 : 2; break;
        case 4: case 8: n = 2; break;
        case 5: case 9: n = 3; break;
        default: break;
      }
      if (i + n > count && op != 6) return false;
      const bool skip = at != ~0ull && off > at;
      auto slot = [&](size_t j) { return (u64)code[i + j]; };
      if (!skip) {
        switch (op) {
          case 0: c.reg[info] = e.get<u64>(c.reg[RSP]), c.reg[RSP] += 8; break;              // UWOP_PUSH_NONVOL
          case 1: c.reg[RSP] += info ? (slot(1) | slot(2) << 16) : slot(1) * 8; break;       // UWOP_ALLOC_LARGE
          case 2: c.reg[RSP] += info * 8ull + 8; break;                                        // UWOP_ALLOC_SMALL
          case 3: c.reg[RSP] = frame; break;                                                   // UWOP_SET_FPREG
          case 4: c.reg[info] = e.get<u64>(frame + slot(1) * 8); break;                      // UWOP_SAVE_NONVOL
          case 5: c.reg[info] = e.get<u64>(frame + (slot(1) | slot(2) << 16)); break;        // UWOP_SAVE_NONVOL_FAR
          case 8: e.read(frame + slot(1) * 16, c.xmm[info].b, 16); break;                    // UWOP_SAVE_XMM128
          case 9: e.read(frame + (slot(1) | slot(2) << 16), c.xmm[info].b, 16); break;       // UWOP_SAVE_XMM128_FAR
          case 10:                                                                             // UWOP_PUSH_MACHFRAME
            if (info) c.reg[RSP] += 8;
            c.ip = e.get<u64>(c.reg[RSP]), c.reg[RSP] = e.get<u64>(c.reg[RSP] + 24), mach = true;
            break;
          case 6: n = 1; break;  // UWOP_EPILOG (sürüm 2): bilgi amaçlı
          default: return false;
        }
      }
      i += n;
    }
    const u64 tail = ui + 4 + ((count + 1u) & ~1u) * 2u;
    if (primary && (flags & (kEHandler | kUHandler)) && (flags & type) && !inProlog) out.handler = base + e.get<u32>(tail), out.data = tail + 4;
    if (!(flags & kChain)) break;
    f = {tail, e.get<u32>(tail), e.get<u32>(tail + 4), e.get<u32>(tail + 8)};
    primary = false;
  }
  if (!mach) c.ip = e.get<u64>(c.reg[RSP]), c.reg[RSP] += 8;
  out.frame = frame;
  return true;
}

}  // namespace nester::seh64
