// Emülatörün çekirdeği: bellek, yazmaçlar, bayraklar, tam sayı komutları ve x87. Vektör komutları emuvec.cpp'de.
#include "nester/emu.h"

#include <intrin.h>

#include <bit>
#include <cmath>

#include "emupage.h"

namespace nester {
using namespace x86;

const char* stopName(Emulator::Stop s) {
  static const char* const n[] = {"sürüyor", "döndü", "komut sınırı doldu", "çözülemeyen komut", "eşlenmemiş bellek", "desteklenmeyen komut", "bölme hatası", "karşılanmayan API", "durdu", "durduruldu"};
  return n[(size_t)s];
}

Emulator::Emulator(const Image& img) : img_(img), x64_(img.x64) {
  auto freeAt = [&](u64 a, size_t n) { return a + n <= img.base || a >= img.end(); };
  const size_t stackSize = 0x100000;
  u64 s = x64_ ? 0x0000'00D3'4F00'0000 : 0x0D000000;
  while (!freeAt(s, stackSize)) s += 0x01000000;
  stackLow_ = s, stackTop_ = s + stackSize - 0x1000;
  heap_ = x64_ ? 0x0000'0237'1A40'0000 : 0x20000000;
  while (!freeAt(heap_, 0x08000000)) heap_ += 0x08000000;
  teb_ = x64_ ? 0x0000'0065'3C12'0000 : 0x7D7D0000;
  while (!freeAt(teb_, 0x4000)) teb_ += 0x01000000;
  peb_ = teb_ + 0x2000;
  maps_.push_back({heap_, 0});  // maps_[0]: yığın dışı ayırmalar, büyür
  maps_.push_back({stackLow_, stackSize});
  maps_.push_back({teb_, 0x4000});
  for (auto& i : img.imports) iatLow_ = std::min(iatLow_, i.iat), iatHigh_ = std::max(iatHigh_, i.iat);
  setupThread();
  resetCpu();
}
Emulator::~Emulator() = default;

void Emulator::setupThread() {
  const int p = ptr();
  auto w = [&](u64 a, u64 v) { write(a, &v, (size_t)p); };
  if (x64_) {
    w(teb_ + 8, stackTop_ + 0x1000), w(teb_ + 0x10, stackLow_), w(teb_ + 0x30, teb_), w(teb_ + 0x40, 0x1F34), w(teb_ + 0x48, 0x2A10), w(teb_ + 0x60, peb_);
    w(peb_ + 0x10, img_.base), put<u32>(peb_ + 0xB8, 8), put<u32>(peb_ + 0x118, 10), put<u32>(peb_ + 0x120, 19045);
  } else {
    w(teb_, 0xFFFFFFFF), w(teb_ + 4, stackTop_ + 0x1000), w(teb_ + 8, stackLow_), w(teb_ + 0x18, teb_), w(teb_ + 0x20, 0x1F34), w(teb_ + 0x24, 0x2A10), w(teb_ + 0x30, peb_);
    w(peb_ + 8, img_.base), put<u32>(peb_ + 0x64, 8), put<u32>(peb_ + 0xA4, 10), put<u32>(peb_ + 0xAC, 19045);
  }
  clearWritten();
}

void Emulator::resetCpu() {
  for (auto& v : reg) v = 0;
  for (auto& v : xmm) v = {};
  for (auto& v : mm) v = 0;
  for (auto& v : st) v = 0;
  fdepth = 0, fcw = 0x027F, fsw = 0, mxcsr = 0x1F80;
  cf = pf = af = zf = sf = of = df = false;
  reg[RSP] = stackTop_ - 0x100;
  count = 0, fault = 0, stop_ = Stop::None;
  why.clear();
}

void Emulator::resetMemory() {
  pages_.clear(), dropCode(), prot_.clear();
  for (auto& t : tlb_) t = {};
  heap_ = maps_[0].va, maps_[0].size = 0;
  maps_.resize(3);
  flush_ = false;
  setupThread();
}

void Emulator::dropCode() {
  epoch_++, codeVer_++;
  if (depth_ > 1) {
    for (auto& [a, c] : code_) oldCode_.push_back(std::move(c));
    for (auto& [a, t] : traces_) oldTraces_.push_back(std::move(t));
  }
  code_.clear(), traces_.clear();
  std::fill(jumps_.begin(), jumps_.end(), Jump{});
  std::fill(hops_.begin(), hops_.end(), Hop{});
}

void Emulator::addModule(u64 base, std::span<const u8> mem) {
  mods_.push_back({base, mem});
  modLow_ = std::min(modLow_, base), modHigh_ = std::max(modHigh_, base + mem.size());
}

void Emulator::protect(u64 va, size_t n, Prot p) {
  for (u64 a = va >> 12; a <= (va + (n ? n - 1 : 0)) >> 12; a++) {
    if (p == Prot::Normal) prot_.erase(a);
    else prot_[a] = p;
    tlb_[a & (kTlb - 1)] = {};
  }
}
bool Emulator::unmap(u64 va, size_t n) {
  for (size_t i = 3; i < maps_.size(); i++)
    if (maps_[i].va == va && (!n || maps_[i].size == n)) {
      n = maps_[i].size;
      maps_.erase(maps_.begin() + (ptrdiff_t)i);
      for (u64 a = va >> 12; a <= (va + n - 1) >> 12; a++) pages_.erase(a), prot_.erase(a), tlb_[a & (kTlb - 1)] = {};
      flush_ = true;
      return true;
    }
  return false;
}
bool Emulator::wasWritten(u64 va, size_t n) {
  for (u64 a = va; a < va + n; a++) {
    const Page* p = page(a);
    if (p && (p->mark[(a & 4095) >> 6] >> (a & 63) & 1)) return true;
  }
  return false;
}

Emulator::Cpu Emulator::saveCpu() const {
  Cpu c;
  std::memcpy(c.reg, reg, sizeof reg), std::memcpy(c.xmm, xmm, sizeof xmm), std::memcpy(c.mm, mm, sizeof mm), std::memcpy(c.st, st, sizeof st);
  c.ip = ip, c.teb = teb_, c.stackTop = stackTop_, c.fdepth = fdepth, c.fcw = fcw, c.fsw = fsw, c.mxcsr = mxcsr;
  c.cf = cf, c.pf = pf, c.af = af, c.zf = zf, c.sf = sf, c.of = of, c.df = df;
  return c;
}
void Emulator::loadCpu(const Cpu& c) {
  std::memcpy(reg, c.reg, sizeof reg), std::memcpy(xmm, c.xmm, sizeof xmm), std::memcpy(mm, c.mm, sizeof mm), std::memcpy(st, c.st, sizeof st);
  ip = c.ip, teb_ = c.teb, stackTop_ = c.stackTop, fdepth = c.fdepth, fcw = c.fcw, fsw = c.fsw, mxcsr = c.mxcsr;
  cf = c.cf, pf = c.pf, af = c.af, zf = c.zf, sf = c.sf, of = c.of, df = c.df;
}
u64 Emulator::flags() const {
  return 0x202 | (u64)cf | (u64)pf << 2 | (u64)af << 4 | (u64)zf << 6 | (u64)sf << 7 | (u64)df << 10 | (u64)of << 11;
}
void Emulator::setFlags(u64 v) {
  cf = v & 1, pf = v >> 2 & 1, af = v >> 4 & 1, zf = v >> 6 & 1, sf = v >> 7 & 1, df = v >> 10 & 1, of = v >> 11 & 1;
}

// ---- bellek ----
Emulator::Page* Emulator::page(u64 va) {
  const u64 k = va >> 12;
  Tlb& t = tlb_[k & (kTlb - 1)];
  if (t.tag == k) return t.p;
  if (!prot_.empty())
    if (auto pr = prot_.find(k); pr != prot_.end()) {
      if (pr->second == Prot::Guard) faultGuard = true, prot_.erase(pr);  // koruma sayfası bir kez uyarır
      return nullptr;
    }
  auto it = pages_.find(k);
  Page* p = it == pages_.end() ? nullptr : it->second.get();
  if (!p) {
    const u64 a = k << 12;
    const bool im = a + 4096 > img_.base && a < img_.end();
    const Range* m = nullptr;
    for (auto& e : maps_)
      if (a < e.va + e.size && e.va < a + 4096) m = &e;
    const Module* mod = nullptr;
    if (!im && !m && va >= modLow_ && va < modHigh_)
      for (auto& e : mods_)
        if (va >= e.base && va < e.base + ((e.mem.size() + 4095) & ~4095ull)) mod = &e;
    if (!im && !m && !mod) return nullptr;
    auto np = std::make_unique<Page>();
    if (mod) {
      const size_t at = (size_t)(a - mod->base);
      if (at < mod->mem.size()) std::memcpy(np->b, mod->mem.data() + at, std::min<size_t>(4096, mod->mem.size() - at));
    } else
    if (im) {
      const u64 lo = std::max(a, img_.base), hi = std::min(a + 4096, img_.end());
      std::memcpy(np->b + (lo - a), img_.mem.data() + (lo - img_.base), (size_t)(hi - lo));
      if (a <= iatHigh_ && a + 4096 > iatLow_)
        for (size_t i = 0; i < img_.imports.size(); i++)
          if (const u64 c = img_.imports[i].iat; c >= a && c + (u64)ptr() <= a + 4096) {
            const u64 v = importCell((u32)i);
            std::memcpy(np->b + (c - a), &v, (size_t)ptr());
          }
    } else {
      np->stack = m - maps_.data() == 1 || m - maps_.data() == 2;
    }
    p = np.get();
    pages_.emplace(k, std::move(np));
  }
  t.tag = k, t.p = p;
  return p;
}

bool Emulator::read(u64 va, void* out, size_t n) {
  u8* o = (u8*)out;
  while (n) {
    Page* p = page(va);
    if (!p) return fault = va, faultWrite = false, false;
    const size_t at = va & 4095, k = std::min<size_t>(n, 4096 - at);
    std::memcpy(o, p->b + at, k);
    if (trackReads) {
      if (k <= 64 - (at & 63)) p->seen[at >> 6] |= (k == 64 ? ~0ull : (1ull << k) - 1) << (at & 63);
      else
        for (size_t j = at; j < at + k; j++) p->seen[j >> 6] |= 1ull << (j & 63);
    }
    va += k, o += k, n -= k;
  }
  return true;
}

bool Emulator::write(u64 va, const void* in, size_t n) {
  const u8* i = (const u8*)in;
  if (!watch.empty() && onWatch)
    for (auto it = std::lower_bound(watch.begin(), watch.end(), va); it != watch.end() && *it < va + n; ++it) onWatch(*this, (size_t)(it - watch.begin()));
  while (n) {
    Page* p = page(va);
    if (!p) return fault = va, faultWrite = true, false;
    const size_t at = va & 4095, k = std::min<size_t>(n, 4096 - at);
    std::memcpy(p->b + at, i, k);
    if (k <= 64 - (at & 63)) p->mark[at >> 6] |= (k == 64 ? ~0ull : (1ull << k) - 1) << (at & 63);
    else
      for (size_t j = at; j < at + k; j++) p->mark[j >> 6] |= 1ull << (j & 63);
    p->dirty = true;
    if (p->code & Page::lines(at, k)) p->ver++, p->code = 0, codeVer_++;
    va += k, i += k, n -= k;
  }
  return true;
}

bool Emulator::mapped(u64 va, size_t n) {
  for (u64 a = va & ~4095ull; a < va + n; a += 4096)
    if (!page(a)) return false;
  return true;
}

bool Emulator::map(u64 va, size_t n) {
  maps_.push_back({va & ~4095ull, ((va & 4095) + n + 4095) & ~4095ull});
  return true;
}

u64 Emulator::alloc(size_t n) {
  if (n > 0x04000000) return 0;
  if (!x64_ && heap_ + n > 0x5F000000) return 0;
  const u64 a = heap_;
  heap_ += (n + 0x2F) & ~15ull;
  maps_[0].size = ((heap_ - maps_[0].va) + 4095) & ~4095ull;
  return a;
}

std::string Emulator::readString(u64 va, size_t max) {
  std::string s;
  for (char c; s.size() < max && read(va + s.size(), &c, 1) && c;) s += c;
  return s;
}
std::wstring Emulator::readWide(u64 va, size_t max) {
  std::wstring s;
  for (wchar_t c; s.size() < max && read(va + s.size() * 2, &c, 2) && c;) s += c;
  return s;
}

std::vector<Emulator::Range> Emulator::written(bool stackToo) const {
  std::vector<u64> keys;
  for (auto& [k, p] : pages_)
    if (p->dirty && (stackToo || !p->stack)) keys.push_back(k);
  std::sort(keys.begin(), keys.end());
  std::vector<Range> r;
  for (u64 k : keys) {
    const Page& p = *pages_.at(k);
    for (size_t i = 0; i < 4096; i++) {
      if (!p.mark[i >> 6]) {
        i |= 63;
        continue;
      }
      if (!(p.mark[i >> 6] >> (i & 63) & 1)) continue;
      const u64 a = (k << 12) + i;
      if (!r.empty() && r.back().va + r.back().size == a) r.back().size++;
      else r.push_back({a, 1});
    }
  }
  return r;
}
std::vector<Emulator::Range> Emulator::readFromImage() const {
  std::vector<u64> keys;
  for (auto& [k, p] : pages_)
    if (img_.contains(k << 12)) keys.push_back(k);
  std::sort(keys.begin(), keys.end());
  std::vector<Range> r;
  for (u64 k : keys) {
    const Page& p = *pages_.at(k);
    for (size_t i = 0; i < 4096; i++) {
      if (!p.seen[i >> 6]) {
        i |= 63;
        continue;
      }
      if (!(p.seen[i >> 6] >> (i & 63) & 1)) continue;
      const u64 a = (k << 12) + i;
      if (!r.empty() && r.back().va + r.back().size == a) r.back().size++;
      else r.push_back({a, 1});
    }
  }
  return r;
}
void Emulator::clearWritten() {
  for (auto& [k, p] : pages_) {
    p->dirty = false;
    std::memset(p->mark, 0, sizeof p->mark);
  }
}

// ---- işlenenler ----
bool Emulator::stop(Stop s, std::string w) {
  if (stop_ == Stop::None) stop_ = s, why = std::move(w);
  return false;
}

u64 Emulator::ea(const Operand& o) {
  u64 a;
  if (o.absMem()) a = (u64)o.imm;
  else {
    a = (u64)o.disp;
    if (o.base.cls == RC::Gpr) a += reg[o.base.idx & 15];
    if (o.index.cls == RC::Gpr) a += reg[o.index.idx & 15] * o.scale;
    if (adsz_ < 8) a &= maskOf(adsz_);
  }
  if (o.seg == (x64_ ? SegGS : SegFS)) a += teb_;
  return x64_ ? a : a & 0xFFFFFFFF;
}

u64 Emulator::rd(const Operand& o, int z) {
  if (!z) z = std::min<int>(o.size ? o.size : ptr(), 8);
  switch (o.type) {
    case OT::Imm: case OT::Rel: return (u64)o.imm & maskOf(z);
    case OT::Mem: {
      u64 v = 0;
      if (!read(ea(o), &v, (size_t)z)) stop(Stop::BadMemory);
      return v;
    }
    case OT::Reg:
      switch (o.reg.cls) {
        case RC::Gpr: return reg[o.reg.idx & 15] & maskOf(z);
        case RC::GprHi: return reg[o.reg.idx & 3] >> 8 & 0xFF;
        case RC::Xmm: case RC::Ymm: case RC::Zmm: return xmm[o.reg.idx & 15].q[0] & maskOf(z);
        case RC::Mmx: return mm[o.reg.idx & 7] & maskOf(z);
        case RC::Seg: {
          static const u16 s64[] = {0x2B, 0x33, 0x2B, 0x2B, 0x53, 0x2B, 0, 0}, s32[] = {0x2B, 0x23, 0x2B, 0x2B, 0x53, 0x2B, 0, 0};
          return (x64_ ? s64 : s32)[o.reg.idx & 7];
        }
        default: break;
      }
      [[fallthrough]];
    default: stop(Stop::Unsupported); return 0;
  }
}

void Emulator::setGpr(int i, u64 v, int z) {
  if (z == 8) reg[i] = v;
  else if (z == 4) reg[i] = v & 0xFFFFFFFF;
  else reg[i] = (reg[i] & ~maskOf(z)) | (v & maskOf(z));
}

void Emulator::wr(const Operand& o, u64 v) {
  if (stop_ != Stop::None) return;
  if (o.isMem()) {
    if (!write(ea(o), &v, std::min<size_t>(o.size ? o.size : (size_t)ptr(), 8))) stop(Stop::BadMemory);
    return;
  }
  if (!o.isReg()) return;
  switch (o.reg.cls) {
    case RC::Gpr: setGpr(o.reg.idx & 15, v, o.size); break;
    case RC::GprHi: reg[o.reg.idx & 3] = (reg[o.reg.idx & 3] & ~0xFF00ull) | (v & 0xFF) << 8; break;
    case RC::Xmm: case RC::Ymm: xmm[o.reg.idx & 15] = {}, xmm[o.reg.idx & 15].q[0] = v; break;
    case RC::Mmx: mm[o.reg.idx & 7] = v; break;
    case RC::Seg: break;
    default: stop(Stop::Unsupported);
  }
}

void Emulator::push(u64 v) {
  reg[RSP] = (reg[RSP] - (u64)ptr()) & maskOf(ptr());
  if (!write(reg[RSP], &v, (size_t)ptr())) stop(Stop::BadMemory);
}
u64 Emulator::pop() {
  u64 v = 0;
  if (!read(reg[RSP], &v, (size_t)ptr())) stop(Stop::BadMemory);
  reg[RSP] = (reg[RSP] + (u64)ptr()) & maskOf(ptr());
  return v;
}

u64 Emulator::arg(int i) {
  if (x64_ && i < 4) {
    static const int k[] = {RCX, RDX, 8, 9};
    return reg[k[i]];
  }
  u64 v = 0;
  read(reg[RSP] + (u64)ptr() * (u64)(i + 1), &v, (size_t)ptr());
  return v;
}
void Emulator::ret(u64 value, int stackArgs) {
  ip = pop();
  setGpr(RAX, value, ptr());
  if (!x64_) reg[RSP] = (reg[RSP] + 4ull * (u64)stackArgs) & 0xFFFFFFFF;
}

// ---- bayraklar ----
bool Emulator::cond(int cc) const {
  bool v = false;
  switch (cc >> 1) {
    case 0: v = of; break;
    case 1: v = cf; break;
    case 2: v = zf; break;
    case 3: v = cf || zf; break;
    case 4: v = sf; break;
    case 5: v = pf; break;
    case 6: v = sf != of; break;
    case 7: v = zf || sf != of; break;
  }
  return v != (bool)(cc & 1);
}
void Emulator::szp(u64 v, int z) {
  v &= maskOf(z);
  zf = !v, sf = v >> (z * 8 - 1) & 1, pf = !(std::popcount((u8)v) & 1);
}
u64 Emulator::add(u64 a, u64 b, u64 c, int z) {
  const u64 m = maskOf(z);
  a &= m, b &= m;
  const u64 v = (a + b + c) & m;
  cf = c ? v <= a : v < a;
  of = ((a ^ v) & (b ^ v)) >> (z * 8 - 1) & 1, af = (a ^ b ^ v) >> 4 & 1;
  szp(v, z);
  return v;
}
u64 Emulator::sub(u64 a, u64 b, u64 c, int z) {
  const u64 m = maskOf(z);
  a &= m, b &= m;
  const u64 v = (a - b - c) & m;
  cf = c ? a <= b : a < b;
  of = ((a ^ b) & (a ^ v)) >> (z * 8 - 1) & 1, af = (a ^ b ^ v) >> 4 & 1;
  szp(v, z);
  return v;
}

// ---- çalıştırma ----
Emulator::Stop Emulator::call(u64 fn, std::span<const u64> args, u64 maxInsns, int cc) {
  const int p = ptr();
  size_t first = 0;
  reg[RSP] = (reg[RSP] - 0x40) & ~0xFull;
  if (x64_) {
    static const int k[] = {RCX, RDX, 8, 9};
    const size_t stackN = args.size() > 4 ? args.size() - 4 : 0;
    reg[RSP] -= (0x20 + stackN * 8 + 15) & ~15ull;
    for (size_t i = 0; i < args.size(); i++) {
      if (i < 4) reg[k[i]] = args[i];
      else put<u64>(reg[RSP] + 0x20 + (i - 4) * 8, args[i]);
    }
  } else {
    if (cc >= 1 && !args.empty()) reg[RCX] = args[0], first = 1;
    if (cc >= 2 && args.size() > 1) reg[RDX] = args[1], first = 2;
    reg[RSP] -= (args.size() - first) * 4;
    for (size_t i = first; i < args.size(); i++) put<u32>(reg[RSP] + (i - first) * (u64)p, (u32)args[i]);
  }
  push(kLast);
  ip = fn;
  return run(maxInsns);
}

Emulator::Stop Emulator::run(u64 maxInsns) {
  const u64 lim = limit_;
  if (jumps_.empty()) jumps_.resize(4096);
  depth_++;
  const Stop r = loop(maxInsns);
  if (--depth_) stop_ = Stop::None, limit_ = lim;
  else oldCode_.clear(), oldTraces_.clear();
  return r;
}

Emulator::Stop Emulator::loop(u64 maxInsns) {
  stop_ = Stop::None;
  limit_ = count + maxInsns;
  // Hatayı programın kendi istisna işleyicisine verebilirsek yürütme sürer
  auto handled = [&](u64 at) {
    if (!onFault || (stop_ != Stop::BadMemory && stop_ != Stop::Halt && stop_ != Stop::Divide && stop_ != Stop::BadCode)) return false;
    const Stop s = stop_;
    ip = at, stop_ = Stop::None;
    const bool ok = onFault(*this, s, at);
    faultGuard = false;
    if (ok && stop_ == Stop::None) return true;
    if (stop_ == Stop::None) stop_ = s;
    return false;
  };
  while (stop_ == Stop::None) {
    if (ip == kLast) return stop_ = Stop::Return;
    if (ip >= kImport && ip < kImport + img_.imports.size() * 16) {
      const u32 i = (u32)((ip - kImport) / 16);
      if (!onImport || !onImport(*this, i)) {
        if (stop_ == Stop::None) stop(Stop::Import, img_.imports[i].name);
        return stop_;
      }
      count++;
      continue;
    }
    if (ip >= modLow_ && ip < modHigh_ && onExternal) {
      bool in = false;
      for (auto& m : mods_) in |= ip >= m.base && ip < m.base + m.mem.size();
      if (in) {
        if (!onExternal(*this, ip)) return stop_ == Stop::None ? stop_ = Stop::User : stop_;
        if (stop_ != Stop::None && !handled(ip)) return stop_;
        count++;
        continue;
      }
    }
    if (count >= limit_) return stop_ = Stop::Limit;
    if (onBlock && !onBlock(*this, ip)) return stop_ == Stop::None ? stop_ = Stop::User : stop_;
    if (flush_) dropCode(), flush_ = false;
    if (fast && !trap_ && !onBlock && !trackReads && watch.empty() && limit_ - count > 256) {
      const u64 to = ip;
      if (const Trace* t = trace(ip)) {
        const u64 at = runTrace(*t);
        if (stop_ == Stop::None || handled(at)) continue;
        ip = at;
        return stop_;
      }
      if (stop_ != Stop::None) return stop_;
      if (ip != to) continue;
    }
    Jump& jc = jumps_[(ip ^ ip >> 12) & 4095];
    if (jc.ip != ip || !jc.c || !jc.c->good()) {
     auto& slot = code_[ip];
     if (!slot || !slot->good()) {
      if (onFresh && wasWritten(ip)) {
        const u64 to = ip;
        onFresh(*this, ip, last);
        if (stop_ != Stop::None) return stop_;
        if (ip != to) continue;
      }
      slot = std::make_unique<Code>();
      u64 a = ip;
      if (Page* p = page(ip)) slot->p = p;
      for (int i = 0; i < 64; i++) {
        u8 buf[16];
        size_t n = std::min<size_t>(16, 4096 - (a & 4095));
        Page* p = page(a);
        if (!p || (slot->q && p != slot->p && p != slot->q)) break;
        if (p != slot->p) slot->q = p;
        std::memcpy(buf, p->b + (a & 4095), n);
        if (n < 16)
          if (Page* q = page(a + n); q && (!slot->q || q == slot->q)) slot->q = q, std::memcpy(buf + n, q->b, 16 - n), n = 16;
        Insn in;
        if (!decode(buf, n, a, x64_, in)) break;
        const size_t in1 = std::min<size_t>(in.len, 4096 - (a & 4095));
        p->code |= Page::lines(a & 4095, in1);
        if (in.len > in1) slot->q->code |= Page::lines(0, in.len - in1);
        slot->v.push_back(in);
        a = in.next();
        if (in.flow != Flow::Next) break;
      }
      if (slot->p) slot->pv = slot->p->ver;
      if (slot->q) slot->qv = slot->q->ver;
     }
     jc.ip = ip, jc.c = slot.get();
    }
    const Code* c = jc.c;
    const u32 epoch = epoch_;
    if (c->v.empty()) {
      if (!page(ip)) fault = ip, faultWrite = false, stop(Stop::BadMemory);
      else stop(Stop::BadCode);
      if (handled(ip)) continue;
      return stop_;
    }
    if (trap_) {  // tek adım: bir komut yürüt, sonra istisna oluştur
      trap_ = false;
      const Insn one = c->v[0];
      count++;
      ip = one.next(), adsz_ = one.adsz;
      if (!step(one) && stop_ == Stop::None) stop(Stop::Unsupported, fullMnemonic(one));
      if (stop_ == Stop::None) stop(Stop::Halt, "single-step");
      if (handled(why == "single-step" ? ip : one.va)) continue;
      return stop_;
    }
    for (const Insn& in : c->v) {
      if (count >= limit_) return stop_ = Stop::Limit;
      count++;
      ip = in.next(), adsz_ = in.adsz;
      // Bellek hatası veren komut hiç yürütülmemiş sayılır (push'un azalttığı yığın işaretçisi gibi)
      const bool undo = onFault && !in.rep && !in.repne;
      u64 old[16];
      if (undo) std::memcpy(old, reg, sizeof old);
      if (!step(in) && stop_ == Stop::None) stop(Stop::Unsupported, fullMnemonic(in));
      if (stop_ != Stop::None) {
        if (undo && stop_ == Stop::BadMemory) std::memcpy(reg, old, sizeof old);
        const u64 at = in.va;
        if (handled(at)) break;
        ip = at;
        return stop_;
      }
      if (ip != in.next()) {
        last = in.va;
        break;
      }
      if (trap_ || flush_ || epoch != epoch_ || !c->good()) break;
    }
  }
  return stop_;
}

static u32 crcStep(u32 c, u64 v, int n) {
  for (int i = 0; i < n * 8; i++, v >>= 1) c = (c >> 1) ^ (((c ^ (u32)v) & 1) ? 0x82F63B78u : 0);
  return c;
}

bool Emulator::step(const Insn& in) {
  const Operand &d = in.op[0], &s = in.op[1], &t = in.op[2];
  const int z = std::min<int>(d.size ? d.size : in.opsz, 8);
  const int bits = z * 8;
  switch (in.mn) {
    case I_nop: case I_endbr32: case I_endbr64: case I_pause: case I_prefetch: case I_prefetchnta: case I_prefetcht0: case I_prefetcht1: case I_prefetcht2: case I_prefetchw:
    case I_lfence: case I_mfence: case I_sfence: case I_wait: case I_emms: return true;
    case I_mov: case I_movnti:
      if (d.isReg() && (d.reg.cls == RC::Cr || d.reg.cls == RC::Dr)) return false;
      wr(d, rd(s, z));
      return true;
    case I_movzx: wr(d, rd(s)); return true;
    case I_movsx: case I_movsxd: wr(d, (u64)signExt(rd(s), s.size)); return true;
    case I_movbe: wr(d, _byteswap_uint64(rd(s, z)) >> (64 - bits)); return true;
    case I_lea: {
      Operand m = s;
      m.seg = SegNone;
      wr(d, ea(m));
      return true;
    }
    case I_xchg: {
      const u64 a = rd(d), b = rd(s, z);
      wr(d, b), wr(s, a);
      return true;
    }
    case I_push: {
      const u64 v = d.isImm() ? (u64)d.imm & maskOf(ptr()) : rd(d);
      if (in.opsz == 2 && !(d.isReg() && d.reg.cls == RC::Seg)) {
        if (stop_ != Stop::None) return true;
        reg[RSP] = (reg[RSP] - 2) & maskOf(ptr());
        return put<u16>(reg[RSP], (u16)v) || stop(Stop::BadMemory);
      }
      push(v);
      return true;
    }
    case I_pop: {
      if (in.opsz == 2 && !(d.isReg() && d.reg.cls == RC::Seg)) {
        u16 v = 0;
        if (!read(reg[RSP], &v, 2)) return stop(Stop::BadMemory);
        reg[RSP] = (reg[RSP] + 2) & maskOf(ptr());
        wr(d, v);
        return true;
      }
      const u64 v = pop();
      wr(d, v);
      return true;
    }
    case I_pushf: push(flags()); return true;
    case I_popf: {
      const u64 v = pop();
      setFlags(v), trap_ = v >> 8 & 1;
      return true;
    }
    case I_pusha: {
      const u64 sp = reg[RSP];
      for (int i : {RAX, RCX, RDX, RBX}) push(reg[i]);
      push(sp);
      for (int i : {RBP, RSI, RDI}) push(reg[i]);
      return true;
    }
    case I_popa:
      for (int i : {RDI, RSI, RBP}) reg[i] = pop();
      pop();
      for (int i : {RBX, RDX, RCX, RAX}) reg[i] = pop();
      return true;
    case I_leave: reg[RSP] = reg[RBP]; reg[RBP] = pop(); return true;
    case I_enter: push(reg[RBP]); reg[RBP] = reg[RSP]; reg[RSP] = (reg[RSP] - (u64)d.imm) & maskOf(ptr()); return true;
    case I_add: wr(d, add(rd(d), rd(s, z), 0, z)); return true;
    case I_adc: wr(d, add(rd(d), rd(s, z), cf, z)); return true;
    case I_sub: wr(d, sub(rd(d), rd(s, z), 0, z)); return true;
    case I_sbb: wr(d, sub(rd(d), rd(s, z), cf, z)); return true;
    case I_cmp: sub(rd(d), rd(s, z), 0, z); return true;
    case I_and: case I_or: case I_xor: case I_test: {
      const u64 a = rd(d), b = rd(s, z), v = in.mn == I_or ? a | b : in.mn == I_xor ? a ^ b : a & b;
      if (in.mn != I_test) wr(d, v);
      cf = of = af = false;
      szp(v, z);
      return true;
    }
    case I_not: wr(d, ~rd(d)); return true;
    case I_neg: wr(d, sub(0, rd(d), 0, z)); return true;
    case I_inc: case I_dec: {
      const bool c = cf;
      wr(d, in.mn == I_inc ? add(rd(d), 1, 0, z) : sub(rd(d), 1, 0, z));
      cf = c;
      return true;
    }
    case I_adcx: case I_adox: {
      bool& c = in.mn == I_adcx ? cf : of;
      const u64 a = rd(d), b = rd(s, z), v = (a + b + c) & maskOf(z);
      c = c ? v <= a : v < a;
      wr(d, v);
      return true;
    }
    case I_shl: case I_shr: case I_sar: {
      const int n = (int)rd(s, 1) & (z == 8 ? 63 : 31);
      const u64 a = rd(d);
      if (!n) {
        if (z == 4 && d.isReg()) wr(d, a);  // 32 bitlik yazma sayı sıfırken de üst yarıyı temizler
        return true;
      }
      u64 v;
      if (in.mn == I_shl) v = a << n, cf = n <= bits && (a >> (bits - n) & 1), of = ((v >> (bits - 1)) & 1) != (u64)cf;
      else if (in.mn == I_shr) v = a >> n, cf = a >> (n - 1) & 1, of = a >> (bits - 1) & 1;
      else {
        const i64 q = signExt(a, z);
        v = (u64)(q >> n), cf = q >> (n - 1) & 1, of = false;
      }
      szp(v, z);
      wr(d, v);
      return true;
    }
    case I_rol: case I_ror: {
      const int c = (int)rd(s, 1) & (z == 8 ? 63 : 31), n = c % bits;
      const u64 a = rd(d);
      if (!c) {
        if (z == 4 && d.isReg()) wr(d, a);
        return true;
      }
      const u64 m = maskOf(z);
      const u64 v = !n ? a : in.mn == I_rol ? (a << n | a >> (bits - n)) & m : (a >> n | a << (bits - n)) & m;
      if (in.mn == I_rol) cf = v & 1, of = (bool)(v >> (bits - 1) & 1) != cf;
      else cf = v >> (bits - 1) & 1, of = (v >> (bits - 1) & 1) != (v >> (bits - 2) & 1);
      wr(d, v);
      return true;
    }
    case I_rcl: case I_rcr: {
      int n = ((int)rd(s, 1) & (z == 8 ? 63 : 31)) % (bits + 1);
      u64 a = rd(d);
      if (!n) {
        if (z == 4 && d.isReg()) wr(d, a);
        return true;
      }
      for (; n--;) {
        const bool o = in.mn == I_rcl ? a >> (bits - 1) & 1 : a & 1;
        a = in.mn == I_rcl ? (a << 1 | (u64)cf) & maskOf(z) : a >> 1 | (u64)cf << (bits - 1);
        cf = o;
      }
      of = in.mn == I_rcl ? (bool)(a >> (bits - 1) & 1) != cf : (a >> (bits - 1) & 1) != (a >> (bits - 2) & 1);
      wr(d, a);
      return true;
    }
    case I_shlx: wr(d, rd(s) << (rd(t) & (u64)(bits - 1))); return true;
    case I_shrx: wr(d, rd(s) >> (rd(t) & (u64)(bits - 1))); return true;
    case I_sarx: wr(d, (u64)(signExt(rd(s), z) >> (rd(t) & (u64)(bits - 1)))); return true;
    case I_rorx: {
      const u64 a = rd(s);
      const int n = (int)t.imm & (bits - 1);
      wr(d, n ? a >> n | a << (bits - n) : a);
      return true;
    }
    case I_shld: case I_shrd: {
      const int n = (int)rd(t, 1) & (z == 8 ? 63 : 31);
      const u64 a = rd(d), b = rd(s, z);
      if (!n) {
        if (z == 4 && d.isReg()) wr(d, a);
        return true;
      }
      u64 v;
      if (z == 8) v = in.mn == I_shld ? __shiftleft128(b, a, (u8)n) : __shiftright128(a, b, (u8)n);
      else v = in.mn == I_shld ? (a << bits | b) << n >> bits : (b << bits | a) >> n;
      v &= maskOf(z);
      cf = n <= bits && (in.mn == I_shld ? a >> (bits - n) & 1 : a >> (n - 1) & 1);
      of = ((a ^ v) >> (bits - 1)) & 1;
      szp(v, z);
      wr(d, v);
      return true;
    }
    case I_bt: case I_bts: case I_btr: case I_btc: {
      const u64 k = rd(s, z);
      Operand m = d;
      u64 at = 0;
      if (d.isMem() && !s.isImm()) {
        at = ea(d) + (u64)((signExt(k, z) >> (z == 8 ? 6 : z == 4 ? 5 : 4)) * z);
        if (!x64_) at &= 0xFFFFFFFF;
        m = Operand{}, m.type = OT::Mem, m.size = d.size, m.imm = (i64)at;
      }
      const u64 a = rd(m), b = 1ull << (k & (u64)(bits - 1));
      cf = (a & b) != 0;
      if (in.mn != I_bt) wr(m, in.mn == I_bts ? a | b : in.mn == I_btr ? a & ~b : a ^ b);
      return true;
    }
    case I_mul: {
      const u64 a = gpr(RAX, z), b = rd(d);
      if (z == 8) {
        u64 hi;
        reg[RAX] = _umul128(a, b, &hi), reg[RDX] = hi;
        cf = of = hi != 0;
      } else {
        const u64 v = a * b;
        if (z == 1) setGpr(RAX, v, 2);
        else setGpr(RAX, v, z), setGpr(RDX, v >> bits, z);
        cf = of = (v >> bits) != 0;
      }
      return true;
    }
    case I_imul: {
      if (in.nops == 1) {
        const i64 a = signExt(gpr(RAX, z), z), b = signExt(rd(d), z);
        if (z == 8) {
          i64 hi;
          const i64 lo = _mul128(a, b, &hi);
          reg[RAX] = (u64)lo, reg[RDX] = (u64)hi;
          cf = of = hi != lo >> 63;
        } else {
          const i64 v = a * b;
          if (z == 1) setGpr(RAX, (u64)v, 2);
          else setGpr(RAX, (u64)v, z), setGpr(RDX, (u64)(v >> bits), z);
          cf = of = v != signExt((u64)v & maskOf(z), z);
        }
        return true;
      }
      const i64 a = signExt(in.nops == 3 ? rd(s, z) : rd(d), z), b = signExt(in.nops == 3 ? rd(t, z) : rd(s, z), z);
      i64 hi;
      const i64 lo = _mul128(a, b, &hi);
      cf = of = z == 8 ? hi != lo >> 63 : lo != signExt((u64)lo & maskOf(z), z);
      szp((u64)lo, z);
      wr(d, (u64)lo);
      return true;
    }
    case I_mulx: {
      const u64 a = gpr(RDX, z), b = rd(t);
      u64 hi, lo;
      if (z == 8) lo = _umul128(a, b, &hi);
      else lo = a * b, hi = lo >> 32;
      wr(s, lo), wr(d, hi);
      return true;
    }
    case I_div: case I_idiv: {
      const u64 b = rd(d);
      if (stop_ != Stop::None) return true;
      if (!b) return stop(Stop::Divide);
      u64 hi = z == 1 ? gpr(RAX, 2) >> 8 : gpr(RDX, z), lo = gpr(RAX, z);
      u64 q, m;
      if (in.mn == I_div) {
        if (hi >= b) return stop(Stop::Divide);
        if (z == 8) q = _udiv128(hi, lo, b, &m);
        else q = (hi << bits | lo) / b, m = (hi << bits | lo) % b;
      } else if (z == 8) {
        const bool na = (i64)hi < 0, nb = (i64)b < 0;
        if (na) lo = 0 - lo, hi = ~hi + (lo == 0);
        const u64 ub = nb ? 0 - b : b;
        if (hi >= ub) return stop(Stop::Divide);
        q = _udiv128(hi, lo, ub, &m);
        if (na != nb ? q > 1ull << 63 : q >> 63) return stop(Stop::Divide);
        if (na != nb) q = 0 - q;
        if (na) m = 0 - m;
      } else {
        const i64 n = signExt(hi << bits | lo, z * 2), k = signExt(b, z);
        if (n == INT64_MIN && k == -1) return stop(Stop::Divide);
        const i64 v = n / k;
        if (v != signExt((u64)v & maskOf(z), z)) return stop(Stop::Divide);
        q = (u64)v, m = (u64)(n % k);
      }
      if (z == 1) setGpr(RAX, (q & 0xFF) | (m & 0xFF) << 8, 2);
      else setGpr(RAX, q, z), setGpr(RDX, m, z);
      return true;
    }
    case I_cbw: setGpr(RAX, (u64)signExt(gpr(RAX, in.opsz / 2), in.opsz / 2), in.opsz); return true;
    case I_cwd: setGpr(RDX, (u64)(signExt(gpr(RAX, in.opsz), in.opsz) >> 63), in.opsz); return true;
    case I_setcc: wr(d, cond(in.cc)); return true;
    case I_cmovcc: {
      const u64 a = rd(s, z);
      wr(d, cond(in.cc) ? a : rd(d));
      return true;
    }
    case I_bswap: wr(d, _byteswap_uint64(rd(d)) >> (64 - bits)); return true;
    case I_bsf: case I_bsr: {
      const u64 a = rd(s, z);
      zf = !a;
      if (a) wr(d, (u64)(in.mn == I_bsf ? std::countr_zero(a) : 63 - std::countl_zero(a)));
      return true;
    }
    case I_tzcnt: case I_lzcnt: {
      const u64 a = rd(s, z);
      const u64 v = !a ? (u64)bits : in.mn == I_tzcnt ? (u64)std::countr_zero(a) : (u64)(std::countl_zero(a) - (64 - bits));
      cf = !a, zf = !v;
      wr(d, v);
      return true;
    }
    case I_popcnt: {
      const u64 a = rd(s, z);
      cf = of = sf = af = pf = false, zf = !a;
      wr(d, (u64)std::popcount(a));
      return true;
    }
    case I_andn: case I_blsr: case I_blsi: case I_blsmsk: case I_bzhi: case I_bextr: {
      const u64 a = rd(s, z);
      u64 v = 0;
      bool c = false;
      if (in.mn == I_andn) v = ~a & rd(t, z);
      else if (in.mn == I_blsr) v = a & (a - 1), c = !a;
      else if (in.mn == I_blsi) v = a & (0 - a), c = a != 0;
      else if (in.mn == I_blsmsk) v = a ^ (a - 1), c = !a;
      else if (in.mn == I_bzhi) {
        const int n = (int)(rd(t, z) & 0xFF);
        v = n < bits ? a & ((1ull << n) - 1) : a, c = n >= bits;
      } else {
        const u64 k = rd(t, z);
        const int at = k & 0xFF, n = k >> 8 & 0xFF;
        v = at < 64 ? a >> at : 0;
        if (n < 64) v &= (1ull << n) - 1;
      }
      szp(v, z);
      cf = c, of = false;
      wr(d, v);
      return true;
    }
    case I_pext: case I_pdep: {
      const u64 a = rd(s, z);
      u64 m = rd(t, z), v = 0;
      for (int k = 0; m; m &= m - 1, k++) {
        const u64 low = m & (0 - m);
        if (in.mn == I_pext ? (a & low) != 0 : (a >> k & 1)) v |= in.mn == I_pext ? 1ull << k : low;
      }
      wr(d, v);
      return true;
    }
    case I_crc32: wr(d, crcStep((u32)rd(d), rd(s), s.size)); return true;
    case I_xadd: {
      const u64 a = rd(d), b = rd(s, z);
      const u64 v = add(a, b, 0, z);
      // Adres değişecek yazmacı kullanıyor olabilir: önce bellek. "xadd eax, eax"ta ise son yazılan toplamdır
      if (d.isMem()) wr(d, v), wr(s, a);
      else wr(s, a), wr(d, v);
      return true;
    }
    case I_cmpxchg: {
      const u64 a = gpr(RAX, z), o = rd(d), n = rd(s, z);
      sub(a, o, 0, z);
      if (a == o) wr(d, n);
      else setGpr(RAX, o, z);
      return true;
    }
    case I_cmpxchg8b: case I_cmpxchg16b: {
      const int h = in.mn == I_cmpxchg8b ? 4 : 8;
      const u64 a = ea(d);
      u64 lo = 0, hi = 0;
      if (!read(a, &lo, (size_t)h) || !read(a + (u64)h, &hi, (size_t)h)) return stop(Stop::BadMemory);
      zf = lo == gpr(RAX, h) && hi == gpr(RDX, h);
      if (zf) {
        const u64 b = gpr(RBX, h), c = gpr(RCX, h);
        write(a, &b, (size_t)h), write(a + (u64)h, &c, (size_t)h);
      } else {
        setGpr(RAX, lo, h), setGpr(RDX, hi, h);
      }
      return true;
    }
    case I_lahf: reg[RAX] = (reg[RAX] & ~0xFF00ull) | (2ull | (u64)cf | (u64)pf << 2 | (u64)af << 4 | (u64)zf << 6 | (u64)sf << 7) << 8; return true;
    case I_sahf: {
      const u64 v = reg[RAX] >> 8;
      cf = v & 1, pf = v >> 2 & 1, af = v >> 4 & 1, zf = v >> 6 & 1, sf = v >> 7 & 1;
      return true;
    }
    case I_clc: cf = false; return true;
    case I_stc: cf = true; return true;
    case I_cmc: cf = !cf; return true;
    case I_cld: df = false; return true;
    case I_std: df = true; return true;
    case I_salc: setGpr(RAX, cf ? 0xFF : 0, 1); return true;
    case I_xlat: {
      u8 v = 0;
      if (!read((reg[RBX] + gpr(RAX, 1)) & maskOf(ptr()), &v, 1)) return stop(Stop::BadMemory);
      setGpr(RAX, v, 1);
      return true;
    }
    case I_aam: {
      const u64 a = gpr(RAX, 1), b = (u64)d.imm & 0xFF;
      if (!b) return stop(Stop::Divide);
      setGpr(RAX, (a / b) << 8 | a % b, 2);
      szp(a % b, 1);
      return true;
    }
    case I_aad: {
      const u64 v = (gpr(RAX, 1) + (gpr(RAX, 2) >> 8) * ((u64)d.imm & 0xFF)) & 0xFF;
      setGpr(RAX, v, 2);
      szp(v, 1);
      return true;
    }
    case I_aaa: case I_aas: {
      const bool fix = (reg[RAX] & 15) > 9 || af;
      if (fix) setGpr(RAX, in.mn == I_aaa ? gpr(RAX, 2) + 0x106 : gpr(RAX, 2) - 0x106, 2);
      af = cf = fix;
      setGpr(RAX, reg[RAX] & 15, 1);
      return true;
    }
    case I_daa: case I_das: {
      const u8 a = (u8)reg[RAX];
      const bool c = cf, lo = (a & 15) > 9 || af, hi = a > 0x99 || c;
      u8 v = a;
      const bool plus = in.mn == I_daa;
      if (lo) v = (u8)(plus ? v + 6 : v - 6);
      if (hi) v = (u8)(plus ? v + 0x60 : v - 0x60);
      af = lo, cf = hi;
      setGpr(RAX, v, 1);
      szp(v, 1);
      return true;
    }
    case I_movs: case I_stos: case I_lods: case I_scas: case I_cmps: return strings(in);
    case I_cpuid: {
      const u32 leaf = (u32)reg[RAX];
      u32 o[4]{};
      if (leaf == 0) o[0] = 0x16, o[1] = 0x756E6547, o[2] = 0x6C65746E, o[3] = 0x49656E69;  // GenuineIntel
      else if (leaf == 1) o[0] = 0x000906EA, o[1] = 0x00100800, o[2] = 0x7EDAF387 & ~(1u << 28), o[3] = 0xBFEBFBFF;
      else if (leaf == 7) o[1] = 0x000001A0;
      else if (leaf == 0x80000000) o[0] = 0x80000008;
      else if (leaf >= 0x80000002 && leaf <= 0x80000004) {
        static const char brand[49] = "Intel(R) Core(TM) i7-8700 CPU @ 3.20GHz\0\0\0\0\0\0\0\0";
        std::memcpy(o, brand + (leaf - 0x80000002) * 16, 16);
      }
      static const int k[] = {RAX, RBX, RCX, RDX};
      for (int i = 0; i < 4; i++) reg[k[i]] = o[i];
      return true;
    }
    case I_rdtsc: case I_rdtscp: {
      const u64 v = 0x1A2B3C4D5Eull + count * 3 + (u64)clock;
      setGpr(RAX, v & 0xFFFFFFFF, 4), setGpr(RDX, v >> 32, 4);
      if (in.mn == I_rdtscp) setGpr(RCX, 0, 4);
      return true;
    }
    case I_xgetbv: setGpr(RAX, 7, 4), setGpr(RDX, 0, 4); return true;
    case I_rdrand: case I_rdseed: {
      cf = true, of = sf = zf = af = pf = false;
      wr(d, (count * 0x9E3779B97F4A7C15ull) ^ 0x5DEECE66Dull);
      return true;
    }
    case I_ldmxcsr: mxcsr = (u32)rd(d, 4); return true;
    case I_stmxcsr: wr(d, mxcsr); return true;
    case I_jmp: ip = in.target() ? in.target() : rd(d) & maskOf(ptr()); return true;
    case I_call: {
      const u64 to = in.target() ? in.target() : rd(d) & maskOf(ptr());
      if (stop_ != Stop::None) return true;
      push(ip);
      ip = to;
      return true;
    }
    case I_ret: ip = pop(); if (in.nops) reg[RSP] = (reg[RSP] + (u64)d.imm) & maskOf(ptr()); return true;
    case I_jcc: if (cond(in.cc)) ip = in.target(); return true;
    case I_jcxz: if (!gpr(RCX, in.adsz)) ip = in.target(); return true;
    case I_loop: case I_loope: case I_loopne: {
      const u64 c = (gpr(RCX, in.adsz) - 1) & maskOf(in.adsz);
      setGpr(RCX, c, in.adsz);
      if (c && (in.mn == I_loop || zf == (in.mn == I_loope))) ip = in.target();
      return true;
    }
    case I_syscall: case I_sysenter: case I_int:
      if (onSyscall && (in.mn != I_int || (d.imm & 0xFF) == 0x2E)) {
        if (!onSyscall(*this, (u32)reg[RAX])) stop(Stop::User);
        return true;
      }
      if (in.mn != I_int) return false;
      [[fallthrough]];
    case I_int3: case I_int1: case I_hlt: case I_ud0: case I_ud1: case I_ud2: return stop(Stop::Halt, fullMnemonic(in));
    default: break;
  }
  if (in.mn >= I_fabs && in.mn <= I_f2xm1) return fpu(in);
  return vec(in);
}

bool Emulator::strings(const Insn& in) {
  const int z = in.op[0].isMem() ? in.op[0].size : in.op[1].size;
  const bool rep = in.rep || in.repne;
  const u64 am = maskOf(in.adsz), inc = df ? 0 - (u64)z : (u64)z;
  u64 n = rep ? gpr(RCX, in.adsz) : 1;
  const u64 srcBase = [&] {
    for (int i = 0; i < in.nops; i++)
      if (in.op[i].isMem() && in.op[i].seg == (x64_ ? SegGS : SegFS)) return teb_;
    return (u64)0;
  }();
  auto adv = [&](int i) { setGpr(i, (reg[i] + inc) & am, in.adsz); };
  for (u64 k = 0; n; k++) {
    u64 a = 0, b = 0;
    bool ok = true;
    switch (in.mn) {
      case I_movs: ok = read((reg[RSI] & am) + srcBase, &a, (size_t)z) && write(reg[RDI] & am, &a, (size_t)z); adv(RSI), adv(RDI); break;
      case I_stos: a = gpr(RAX, z), ok = write(reg[RDI] & am, &a, (size_t)z); adv(RDI); break;
      case I_lods: ok = read((reg[RSI] & am) + srcBase, &a, (size_t)z); setGpr(RAX, a, z), adv(RSI); break;
      case I_scas: ok = read(reg[RDI] & am, &b, (size_t)z); sub(gpr(RAX, z), b, 0, z), adv(RDI); break;
      default: ok = read((reg[RSI] & am) + srcBase, &a, (size_t)z) && read(reg[RDI] & am, &b, (size_t)z); sub(a, b, 0, z), adv(RSI), adv(RDI); break;
    }
    if (!ok) return stop(Stop::BadMemory);
    if (!rep) return true;
    setGpr(RCX, --n, in.adsz);
    if ((in.mn == I_scas || in.mn == I_cmps) && zf != !in.repne) break;
    if (!(k & 15) && ++count > limit_) return stop(Stop::Limit);
  }
  return true;
}

// ---- x87 (80 bit yerine double) ----
double Emulator::round(double v, int mode) const {
  switch (mode & 3) {
    case 0: {
      const double f = std::floor(v), k = v - f;
      return k < 0.5 ? f : k > 0.5 ? f + 1 : std::fmod(f, 2.0) == 0 ? f : f + 1;
    }
    case 1: return std::floor(v);
    case 2: return std::ceil(v);
    default: return std::trunc(v);
  }
}
void Emulator::fpush(double v) {
  for (int i = 7; i; i--) st[i] = st[i - 1];
  st[0] = v;
  fdepth++;
}
double Emulator::fpop() {
  const double v = st[0];
  for (int i = 0; i < 7; i++) st[i] = st[i + 1];
  st[7] = 0;
  fdepth--;
  return v;
}

static double from80(const u8* p) {
  u64 m;
  u16 e;
  std::memcpy(&m, p, 8), std::memcpy(&e, p + 8, 2);
  if (!m) return e >> 15 ? -0.0 : 0.0;
  if ((e & 0x7FFF) == 0x7FFF) return m << 1 ? std::nan("") : e >> 15 ? -INFINITY : INFINITY;
  const double v = std::ldexp((double)(m >> 11), (e & 0x7FFF) - 16383 - 52);
  return e >> 15 ? -v : v;
}
static void to80(double v, u8* p) {
  u64 u, m = 0;
  std::memcpy(&u, &v, 8);
  u16 e = (u16)(u >> 48 & 0x8000);
  if (std::isnan(v) || std::isinf(v)) e |= 0x7FFF, m = 1ull << 63 | (u << 11);
  else if (v != 0) {
    int k;
    const double f = std::frexp(std::fabs(v), &k);
    m = (u64)std::ldexp(f, 53) << 11, e |= (u16)(k - 1 + 16383);
  }
  std::memcpy(p, &m, 8), std::memcpy(p + 8, &e, 2);
}

bool Emulator::fpu(const Insn& in) {
  const Operand &a = in.op[0], &o = in.op[1];
  auto ldF = [&](const Operand& m) -> double {
    if (m.size == 4) return std::bit_cast<float>((u32)rd(m, 4));
    if (m.size == 8) return std::bit_cast<double>(rd(m, 8));
    u8 b[10]{};
    if (!read(ea(m), b, 10)) stop(Stop::BadMemory);
    return from80(b);
  };
  auto ldI = [&](const Operand& m) { return (double)signExt(rd(m), m.size); };
  auto arith = [&](int op, bool rev, bool isInt, bool popIt) {
    const int di = a.isMem() ? 0 : a.reg.idx & 7;
    double p = st[di], q = a.isMem() ? isInt ? ldI(a) : ldF(a) : st[o.reg.idx & 7];
    if (rev) std::swap(p, q);
    st[di] = op == 0 ? p + q : op == 1 ? p - q : op == 2 ? p * q : p / q;
    if (popIt) fpop();
    return true;
  };
  auto compare = [&](double q, int pops, bool toFlags) {
    const double p = st[0];
    const bool un = std::isnan(p) || std::isnan(q), lt = p < q, eq = p == q;
    if (toFlags) zf = un || eq, pf = un, cf = un || lt, of = sf = af = false;
    else fsw = (u16)((fsw & ~0x4500) | (un ? 0x4500 : lt ? 0x100 : eq ? 0x4000 : 0));
    while (pops--) fpop();
    return true;
  };
  auto stI = [&](int mode, bool popIt) {
    const double v = round(st[0], mode);
    const int n = a.size;
    const double lim = std::ldexp(1.0, n * 8 - 1);
    i64 q = v >= -lim && v < lim ? (i64)v : (i64)(1ull << (n * 8 - 1));
    wr(a, (u64)q);
    if (popIt) fpop();
    return true;
  };
  const int rc = fcw >> 10 & 3;
  switch (in.mn) {
    case I_fld: fpush(a.isMem() ? ldF(a) : st[a.reg.idx & 7]); return true;
    case I_fild: fpush(ldI(a)); return true;
    case I_fld1: fpush(1.0); return true;
    case I_fldz: fpush(0.0); return true;
    case I_fldpi: fpush(3.14159265358979323846); return true;
    case I_fldl2e: fpush(1.44269504088896340736); return true;
    case I_fldl2t: fpush(3.32192809488736234787); return true;
    case I_fldlg2: fpush(0.30102999566398119521); return true;
    case I_fldln2: fpush(0.69314718055994530942); return true;
    case I_fst: case I_fstp: {
      if (!a.isMem()) st[a.reg.idx & 7] = st[0];
      else if (a.size == 4) wr(a, std::bit_cast<u32>((float)st[0]));
      else if (a.size == 8) wr(a, std::bit_cast<u64>(st[0]));
      else {
        u8 b[10];
        to80(st[0], b);
        if (!write(ea(a), b, 10)) stop(Stop::BadMemory);
      }
      if (in.mn == I_fstp) fpop();
      return true;
    }
    case I_fist: return stI(rc, false);
    case I_fistp: return stI(rc, true);
    case I_fisttp: return stI(3, true);
    case I_fadd: return arith(0, false, false, false);
    case I_faddp: return arith(0, false, false, true);
    case I_fiadd: return arith(0, false, true, false);
    case I_fsub: return arith(1, false, false, false);
    case I_fsubp: return arith(1, false, false, true);
    case I_fisub: return arith(1, false, true, false);
    case I_fsubr: return arith(1, true, false, false);
    case I_fsubrp: return arith(1, true, false, true);
    case I_fisubr: return arith(1, true, true, false);
    case I_fmul: return arith(2, false, false, false);
    case I_fmulp: return arith(2, false, false, true);
    case I_fimul: return arith(2, false, true, false);
    case I_fdiv: return arith(3, false, false, false);
    case I_fdivp: return arith(3, false, false, true);
    case I_fidiv: return arith(3, false, true, false);
    case I_fdivr: return arith(3, true, false, false);
    case I_fdivrp: return arith(3, true, false, true);
    case I_fidivr: return arith(3, true, true, false);
    case I_fchs: st[0] = -st[0]; return true;
    case I_fabs: st[0] = std::fabs(st[0]); return true;
    case I_fsqrt: st[0] = std::sqrt(st[0]); return true;
    case I_fsin: st[0] = std::sin(st[0]); return true;
    case I_fcos: st[0] = std::cos(st[0]); return true;
    case I_fsincos: { const double v = st[0]; st[0] = std::sin(v); fpush(std::cos(v)); return true; }
    case I_fptan: st[0] = std::tan(st[0]); fpush(1.0); return true;
    case I_fpatan: st[1] = std::atan2(st[1], st[0]); fpop(); return true;
    case I_frndint: st[0] = round(st[0], rc); return true;
    case I_f2xm1: st[0] = std::exp2(st[0]) - 1; return true;
    case I_fyl2x: st[1] *= std::log2(st[0]); fpop(); return true;
    case I_fyl2xp1: st[1] *= std::log2(st[0] + 1); fpop(); return true;
    case I_fscale: st[0] = std::ldexp(st[0], (int)std::trunc(std::clamp(st[1], -40000.0, 40000.0))); return true;
    case I_fprem: st[0] = std::fmod(st[0], st[1]); fsw &= ~0x0400; return true;
    case I_fprem1: st[0] = std::remainder(st[0], st[1]); fsw &= ~0x0400; return true;
    case I_fxch: std::swap(st[0], st[a.isReg() ? a.reg.idx & 7 : 1]); return true;
    case I_fcom: case I_fucom: return compare(a.isMem() ? ldF(a) : st[in.nops ? a.reg.idx & 7 : 1], 0, false);
    case I_fcomp: case I_fucomp: return compare(a.isMem() ? ldF(a) : st[in.nops ? a.reg.idx & 7 : 1], 1, false);
    case I_ficom: return compare(ldI(a), 0, false);
    case I_ficomp: return compare(ldI(a), 1, false);
    case I_fcompp: case I_fucompp: return compare(st[1], 2, false);
    case I_ftst: return compare(0.0, 0, false);
    case I_fcomi: case I_fucomi: return compare(st[o.reg.idx & 7], 0, true);
    case I_fcomip: case I_fucomip: return compare(st[o.reg.idx & 7], 1, true);
    case I_fcmovcc: if (cond(in.cc)) st[0] = st[o.reg.idx & 7]; return true;
    case I_fxam: {
      const double v = st[0];
      const int c = fdepth <= 0 ? 0x4100 : std::isnan(v) ? 0x0100 : std::isinf(v) ? 0x0500 : v == 0 ? 0x4000 : std::fpclassify(v) == FP_SUBNORMAL ? 0x4400 : 0x0400;
      fsw = (u16)((fsw & ~0x4700) | c | (std::signbit(v) ? 0x200 : 0));
      return true;
    }
    case I_fnstsw: wr(a, (u64)((fsw & ~0x3800) | (((8 - fdepth) & 7) << 11))); return true;
    case I_fnstcw: wr(a, fcw); return true;
    case I_fldcw: fcw = (u16)rd(a); return true;
    case I_fnclex: fsw &= 0x7F00; return true;
    case I_fninit: fcw = 0x037F, fsw = 0, fdepth = 0; return true;
    case I_fnop: case I_ffree: return true;
    default: return false;
  }
}

}  // namespace nester
