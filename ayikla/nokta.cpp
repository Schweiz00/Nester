#include "nokta.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#ifdef _WIN64
#define CIP Rip
#define CSP Rsp
#define CAX Rax
#else
#define CIP Eip
#define CSP Esp
#define CAX Eax
#endif

namespace nokta {
namespace x86 = nester::x86;

bool readMem(HANDLE h, Addr a, void* buf, size_t n, size_t* got) {
  SIZE_T k = 0;
  const bool ok = ReadProcessMemory(h, (void*)a, buf, n, &k) && k == n;
  if (got) *got = k;
  return ok;
}
bool writeMem(HANDLE h, Addr a, const void* buf, size_t n) {
  SIZE_T k = 0;
  if (!WriteProcessMemory(h, (void*)a, buf, n, &k) || k != n) {
    DWORD old = 0;
    if (!VirtualProtectEx(h, (void*)a, n, PAGE_EXECUTE_READWRITE, &old)) return false;
    const bool ok = WriteProcessMemory(h, (void*)a, buf, n, &k) && k == n;
    VirtualProtectEx(h, (void*)a, n, old, &old);
    if (!ok) return false;
  }
  FlushInstructionCache(h, (void*)a, n);
  return true;
}

static bool likely(Addr p) {
#ifdef _WIN64
  return p >= 0x10000 && p < 0x7FFFFFFE0000ull;
#else
  return p >= 0x10000 && p < 0xFFFE0000u;
#endif
}

static std::string utf8(const wchar_t* s, int n) {
  std::string r(n * 3 + 1, 0);
  const int k = n ? WideCharToMultiByte(CP_UTF8, 0, s, n, r.data(), (int)r.size(), nullptr, nullptr) : 0;
  r.resize(k > 0 ? k : 0);
  return r;
}
static std::string ansi(const std::string& s) {  // programın dil ayarıyla yazılmış metin
  if (std::all_of(s.begin(), s.end(), [](char c) { return (u8)c < 0x80; })) return s;
  std::wstring w(s.size() + 1, 0);
  int k = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), (int)s.size(), w.data(), (int)w.size());
  if (k <= 0) k = MultiByteToWideChar(CP_ACP, 0, s.data(), (int)s.size(), w.data(), (int)w.size());
  return k > 0 ? utf8(w.data(), k) : s;
}

// Boş belleğin dolgusu: hata ayıklanan programın yığını (BAADF00D, ABABABAB, FEEEFEEE), derleyicinin CC, CD, DD, FD'si. Metin orada biter
static bool filler(const u8* b) {
  if (b[0] == b[1] && b[1] == b[2] && b[2] == b[3]) return b[0] == 0xAB || b[0] == 0xCC || b[0] == 0xCD || b[0] == 0xDD || b[0] == 0xFD;
  u32 v = 0;
  std::memcpy(&v, b, 4);
  for (int k = 0; k < 32; k += 8)
    if (const u32 r = std::rotr(v, k); r == 0xBAADF00D || r == 0xFEEEFEEE) return true;
  return false;
}
static bool committed(HANDLE h, Addr p) {
  MEMORY_BASIC_INFORMATION q;
  return VirtualQueryEx(h, (void*)p, &q, sizeof q) && q.State == MEM_COMMIT;
}

std::string look(HANDLE h, Addr p, char type, std::string* raw) {
  constexpr size_t kMax = 1024;
  u8 b[kMax + 8];
  if (!likely(p)) return {};
  size_t n = std::min<size_t>(64, 0x1000 - (p & 0xFFF));
  if (!readMem(h, p, b, n)) return {};
  if (n < 64) {
    size_t more = 0;
    readMem(h, p + n, b + n, 64 - n, &more);
    if (more == 64 - n) n = 64;
  }
  auto grow = [&] {
    const size_t step = std::min({kMax - n, (size_t)(0x1000 - ((p + n) & 0xFFF)), (size_t)256});
    if (!step || !readMem(h, p + n, b + n, step)) return false;
    n += step;
    return true;
  };
  auto good = [](u32 c) { return c >= 0x20 && c != 0x7F ? true : c == '\t' || c == '\n' || c == '\r'; };
  auto keep = [&](size_t len) { if (raw) raw->assign((char*)b, len); };
  if (type != 'w') {  // char*
    size_t i = 0;
    bool end = false;
    for (;;) {
      bool full = false;
      while (i < n && good(b[i]) && !(full = b[i] != ' ' && i + 4 <= n && filler(b + i))) i++;
      if (i < n) { end = !b[i] || full; break; }
      if (!grow()) break;
    }
    if (type != 's') {  // türü bilinmeyen gösterge: rastgele baytlar metin sanılmasın
      size_t high = 0, letters = 0;
      for (size_t k = 0; k < i; k++) high += b[k] >= 0x80, letters += (b[k] | 32) >= 'a' && (b[k] | 32) <= 'z';
      if (high * 4 > i || (i < 8 && letters * 2 < i)) i = 0, end = false;
      Addr q = 0;  // birkaç harflik "metin" bir adresin baytları da olabilir
      std::memcpy(&q, b, sizeof q);
      if (i && i < 8 && letters < i && likely(q) && committed(h, q)) i = 0, end = false;
    }
    if (end ? (i >= 4 || type == 's') : i >= 32) {
      keep(i + (end ? 1 : 0));
      return ";a;" + escape(ansi(std::string((char*)b, i)));
    }
  }
  if (type != 's') {  // wchar_t*
    size_t i = 0;
    bool end = false;
    for (;;) {
      bool full = false;
      while (i + 1 < n && good(b[i] | b[i + 1] << 8) && !(full = i + 4 <= n && filler(b + i)) && (type == 'w' || b[i + 1] < 0x06 || b[i + 1] == 0x1E || b[i + 1] == 0x20)) i += 2;
      if (i + 1 < n) { end = !(b[i] | b[i + 1]) || full; break; }
      if (!grow()) break;
    }
    if (end ? (i >= 6 || type == 'w') : i >= 64) {
      keep(i + (end ? 2 : 0));
      return ";w;" + escape(utf8((const wchar_t*)b, (int)(i / 2)));
    }
  }
  const size_t k = std::min<size_t>(n, type == 'p' ? 64 : 32);
  keep(k);
  std::string r = ";b;";
  static const char* d = "0123456789ABCDEF";
  for (size_t i = 0; i < k; i++) r += d[b[i] >> 4], r += d[b[i] & 15];
  return r;
}

// ---------------------------------------------------------------- kurma ve kaldırma

void Collector::setPlan(Plan p) {
  std::lock_guard l(m_);
  p_ = std::move(p);
  base_ = 0, first_ = true, on_ = false;
  const size_t n = p_.hi > p_.lo ? p_.hi - p_.lo : 0;
  role_.assign(n, 0), orig_.assign(n, 0), live_.assign(n, 0), seen_.assign(n, 0);
  callAt_.clear(), funcAt_.clear(), far_.clear(), farSeen_.clear(), frames_.clear(), cover_.clear(), was_.clear(), kept_.clear(), named_.clear(), lost_.clear();
  for (u32 r : p_.blocks) if (r - p_.lo < n) role_[r - p_.lo] |= kBlock;
  for (u32 i = 0; i < p_.funcs.size(); i++) if (const u32 r = p_.funcs[i].rva; r - p_.lo < n) role_[r - p_.lo] |= kEntry, funcAt_[r] = i;
  for (u32 i = 0; i < p_.calls.size(); i++) if (const u32 r = p_.calls[i].rva; r - p_.lo < n) role_[r - p_.lo] |= kCall, callAt_[r] = i;
}

bool Collector::wants(const std::string& path) const {
  const size_t k = path.find_last_of("\\/");
  std::string n = k == std::string::npos ? path : path.substr(k + 1);
  std::transform(n.begin(), n.end(), n.begin(), [](char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; });
  return !p_.module.empty() && n == p_.module;
}

void Collector::loaded(HANDLE process, Addr base, u32 size) {
  std::lock_guard l(m_);
  if (base_) return;
  h_ = process, base_ = base, size_ = size;
  for (auto& [rva, bytes] : p_.patches) writeMem(h_, base + rva, bytes.data(), bytes.size());
  for (u32 rva : p_.cells) {
    Addr v = 0;
    if (readMem(h_, base + rva, &v, sizeof v)) v += base - (Addr)p_.base, writeMem(h_, base + rva, &v, sizeof v);
  }
  for (auto [rva, n] : p_.data) {
    std::string b(std::min<u32>(n, 64u << 20), 0);
    for (size_t i = 0; i < b.size(); i += 0x10000) readMem(h_, base + rva + i, b.data() + i, std::min<size_t>(0x10000, b.size() - i));
    was_.push_back({base + rva, std::move(b)});
  }
}

void Collector::unloaded() {
  std::lock_guard l(m_);
  std::fill(live_.begin(), live_.end(), (u8)0);
  base_ = 0, frames_.clear(), first_ = true, was_.clear();
}

// Bütün noktaları bir kerede yazar ya da geri alır
void Collector::sheet(bool on) {
  const size_t n = role_.size();
  if (!base_ || !n) return;
  std::vector<Addr> user = on ? userBreakpoints() : std::vector<Addr>();
  std::sort(user.begin(), user.end());
  std::vector<u8> b(0x10000);
  for (size_t at = 0; at < n; at += b.size()) {
    const size_t k = std::min(b.size(), n - at);
    bool any = false;
    for (size_t i = at; i < at + k && !any; i++) any = on ? role_[i] && !live_[i] : live_[i];
    if (!any && !(on && first_)) continue;
    const Addr a = base_ + p_.lo + at;
    if (!readMem(h_, a, b.data(), k)) {  // aralıkta okunamayan sayfa var: sayfa sayfa dene
      for (size_t pg = 0; pg < k; pg += 0x1000) {
        const size_t z = std::min<size_t>(0x1000, k - pg);
        if (!readMem(h_, a + pg, b.data() + pg, z)) std::fill(role_.begin() + at + pg, role_.begin() + at + pg + z, (u8)0), std::fill(live_.begin() + at + pg, live_.begin() + at + pg + z, (u8)0);
      }
    }
    size_t from = SIZE_MAX, to = 0;
    for (size_t i = 0; i < k; i++) {
      const size_t j = at + i;
      if (on ? !role_[j] || live_[j] : !live_[j]) continue;
      if (on) {
        if (role_[j] & kCall && first_) {  // bellekteki kod dosyadakiyle aynı mı?
          const Call& c = p_.calls[callAt_[p_.lo + (u32)j]];
          x86::Insn in;
          u8 t[16] = {};
          std::memcpy(t, b.data() + i, std::min<size_t>(c.len, k - i));
          if (k - i < c.len) readMem(h_, a + i, t, c.len);
          if (!x86::decode(t, c.len, a + i, sizeof(void*) == 8, in) || in.len != c.len || in.flow != (c.tail ? x86::Flow::Jump : x86::Flow::Call)) role_[j] &= ~kCall;
        }
        if (!role_[j] || b[i] == 0xCC || std::binary_search(user.begin(), user.end(), a + i)) continue;
        orig_[j] = b[i], live_[j] = seen_[j] = 1, b[i] = 0xCC;
      } else {
        live_[j] = 0;
        if (b[i] != 0xCC) continue;  // program o baytı kendisi değiştirmiş
        b[i] = orig_[j];
      }
      from = std::min(from, i), to = i + 1;
    }
    if (from < to && !writeMem(h_, a + from, b.data() + from, to - from))
      for (size_t i = from; i < to; i++) if (on) live_[at + i] = 0;
  }
  for (auto& [a, o] : far_) {
    u8 c = 0;
    if (!readMem(h_, a, &c, 1)) continue;
    if (on && c != 0xCC) o = c, c = 0xCC, writeMem(h_, a, &c, 1);
    else if (!on && c == 0xCC) writeMem(h_, a, &o, 1);
  }
  if (on) first_ = false;
}

void Collector::arm() {
  std::lock_guard l(m_);
  if (on_ || !base_) return;
  sheet(true);
  on_ = true;
}
void Collector::disarm() {
  std::lock_guard l(m_);
  if (!on_) return;
  sheet(false);
  on_ = false;
}

void Collector::one(Addr a, bool on) {
  const size_t j = at(a);
  if (on == (live_[j] != 0)) return;
  u8 c = 0;
  if (on) {
    if (!readMem(h_, a, &c, 1) || c == 0xCC) return;
    orig_[j] = c, c = 0xCC;
    if (writeMem(h_, a, &c, 1)) live_[j] = seen_[j] = 1;
  } else {
    writeMem(h_, a, &orig_[j], 1);
    live_[j] = 0;
  }
}

void Collector::hide(Addr a, void* buf, size_t n) {
  std::lock_guard l(m_);
  if (!on_ || !base_) return;
  const Addr lo = std::max(a, base_ + p_.lo), hi = std::min<Addr>(a + n, base_ + p_.hi);
  for (Addr x = lo; x < hi; x++) if (live_[at(x)]) ((u8*)buf)[x - a] = orig_[at(x)];
  for (auto& [x, o] : far_) if (x >= a && x < a + n) ((u8*)buf)[x - a] = o;
}
std::vector<std::pair<Addr, u8>> Collector::points() {
  std::lock_guard l(m_);
  std::vector<std::pair<Addr, u8>> v;
  if (!on_ || !base_) return v;
  for (Addr x = base_ + p_.lo; x < base_ + p_.hi; x++) if (live_[at(x)]) v.push_back({x, orig_[at(x)]});
  for (auto& [x, o] : far_) v.push_back({x, o});
  return v;
}
void Collector::drop(Addr a, size_t n) {
  std::lock_guard l(m_);
  if (!base_) return;
  const Addr lo = std::max(a, base_ + p_.lo), hi = std::min<Addr>(a + n, base_ + p_.hi);
  for (Addr x = lo; x < hi; x++) {
    if (live_[at(x)]) one(x, false);
    if (role_[at(x)] & kBlock) lost_[(u32)(x - base_)] = true;
    role_[at(x)] = 0;
  }
}
void Collector::yield(Addr a, size_t n) {
  std::lock_guard l(m_);
  if (!base_) return;
  for (Addr x = a; x < a + n; x++) {
    if (in(x)) {
      if (!live_[at(x)]) continue;
      one(x, false);
      if (role_[at(x)] & kBlock) lost_[(u32)(x - base_)] = true;
    } else if (auto f = far_.find(x); f != far_.end()) writeMem(h_, x, &f->second, 1), far_.erase(f);
  }
}
void Collector::mark(Addr a) {
  std::lock_guard l(m_);
  if (in(a) && lost_.erase((u32)(a - base_))) cover_.push_back((u32)(a - base_));
}

// ---------------------------------------------------------------- vurulan noktalar

HANDLE Collector::thread(DWORD tid) {
  HANDLE& h = threads_[tid];
  if (!h) h = OpenThread(THREAD_GET_CONTEXT | THREAD_SET_CONTEXT | THREAD_QUERY_INFORMATION | THREAD_SUSPEND_RESUME, FALSE, tid);
  return h;
}
void Collector::renew() {
  std::lock_guard l(m_);
  for (Call& c : p_.calls) {
    if (c.hits && (c.hits >= c.max || c.same >= 3) && c.rva >= p_.lo && c.rva < p_.hi) role_[c.rva - p_.lo] |= kCall;  // sayısı dolmuş nokta
    c.hits = c.same = 0, c.last = 0;
  }
}
void Collector::threadGone(DWORD tid) {
  std::lock_guard l(m_);
  if (auto it = threads_.find(tid); it != threads_.end()) { if (it->second) CloseHandle(it->second); threads_.erase(it); }
  if (auto it = frames_.find(tid); it != frames_.end()) {
    if (on_) for (const Frame& f : it->second) if (f.again) one(base_ + f.again, true);
    frames_.erase(it);
  }
}
void Collector::processGone() {
  std::lock_guard l(m_);
  for (auto& [t, h] : threads_) if (h) CloseHandle(h);
  threads_.clear(), frames_.clear(), on_ = false, base_ = 0, h_ = nullptr, far_.clear();
  std::fill(live_.begin(), live_.end(), (u8)0);
}

bool Collector::onEvent(const DEBUG_EVENT& e) {
  if (e.dwDebugEventCode != EXCEPTION_DEBUG_EVENT) return false;
  const auto& x = e.u.Exception.ExceptionRecord;
  if (x.ExceptionCode != (DWORD)STATUS_BREAKPOINT && x.ExceptionCode != 0x4000001F) return false;
  std::lock_guard l(m_);
  if (!base_) return false;
  const Addr a = (Addr)x.ExceptionAddress;
  const bool here = in(a);
  auto f = here ? far_.end() : far_.find(a);
  if (here ? !live_[at(a)] : f == far_.end()) {
    // Nokta az önce kalktı ama başka bir iş parçacığı ona çoktan çarpmıştı: komut baştan yürütülür
    if (here ? !seen_[at(a)] : !farSeen_.count(a)) return false;
    u8 c = 0xCC;
    if (!readMem(h_, a, &c, 1) || c == 0xCC) return false;
  }
  const HANDLE t = thread(e.dwThreadId);
  alignas(16) CONTEXT c{};
  c.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER | CONTEXT_FLOATING_POINT;
#ifndef _WIN64
  c.ContextFlags |= CONTEXT_EXTENDED_REGISTERS;
#endif
  if (!t || !GetThreadContext(t, &c)) return false;
  const bool moved = c.CIP != a && c.CIP != a + 1;  // sırada beklerken başka bir iş parçacığı onu başka yere yönlendirmiş
  if (!moved) {
    c.CIP = a;
    CONTEXT w = c;
    w.ContextFlags = CONTEXT_CONTROL;
    if (!SetThreadContext(t, &w)) return false;
  }
  if (here) {
    if (live_[at(a)]) one(a, false), hit((u32)(a - base_), e.dwThreadId, c);
  } else if (f != far_.end()) {
    writeMem(h_, a, &f->second, 1);
    far_.erase(f);
    back(a, e.dwThreadId, c);
  }
  return true;
}

bool Collector::justHit(Addr cip) const {
  std::lock_guard l(m_);
  return base_ && (in(cip - 1) ? seen_[at(cip - 1)] != 0 : farSeen_.count(cip - 1) != 0);
}

void Collector::hit(u32 rva, DWORD tid, CONTEXT& c) {
  u8& role = role_[rva - p_.lo];
  if (role & kReturn) role &= ~kReturn, back(base_ + rva, tid, c);
  if (role & kBlock) {
    role &= ~kBlock;
    cover_.push_back(rva);
    if (cover_.size() >= 2048) flush();
  }
  if (role & kEntry) {
    Func& f = p_.funcs[funcAt_[rva]];
    Addr ret = 0;
    readMem(h_, c.CSP, &ret, sizeof ret);
    if (!sample('F', rva, f.args, f.ret, true, ret, ret, tid, c, f.hits, f.same, f.last, p_.maxFunc)) role &= ~kEntry;
  }
  if (role & kCall) {
    Call& k = p_.calls[callAt_[rva]];
    Addr to = 0;
    x86::Insn in;
    u8 t[16] = {};
    readMem(h_, base_ + rva, t, std::min<size_t>(k.len, 15));
    x86::decode(t, k.len, base_ + rva, sizeof(void*) == 8, in);
    const x86::Operand& o = in.op[0];
    auto reg = [&](u8 i) -> Addr {
#ifdef _WIN64
      return (&c.Rax)[i];
#else
      const DWORD r[8] = {c.Eax, c.Ecx, c.Edx, c.Ebx, c.Esp, c.Ebp, c.Esi, c.Edi};
      return i < 8 ? r[i] : 0;
#endif
    };
    if (k.inRax) to = c.CAX;
    else if (o.type == x86::OT::Rel) to = (Addr)o.imm;
    else if (o.isReg()) to = reg(o.reg.idx);
    else if (o.isMem() && o.seg == x86::SegNone) {
      const Addr m = o.absMem() ? (Addr)o.imm : (Addr)o.disp + (o.base ? reg(o.base.idx) : 0) + (o.index ? reg(o.index.idx) * o.scale : 0);
      readMem(h_, m, &to, sizeof to);
    }
    Addr ret = base_ + rva + k.len;
    if (k.tail) readMem(h_, c.CSP, &ret, sizeof ret);
    if (!sample('C', rva, k.args, k.ret, k.tail, to, ret, tid, c, k.hits, k.same, k.last, k.max)) role &= ~kCall;
  }
}

// Dönüş adresi mi: hemen önünde bir çağrı komutu biter. Girişe atlanarak gelindiyse (Go'nun ve elle yazılmış kodun yaptığı
// gibi) yığının tepesindeki değer başka bir şeydir; oraya nokta yazmak programın verisini bozar.
bool Collector::returnsTo(Addr r) {
  if (r < 0x10000) return false;
  u8 b[7] = {};
  size_t n = std::min<size_t>(7, r & 0xFFF);  // sayfa başındaysa önceki sayfa okunamayabilir
  if (n < 5 || !readMem(h_, r - n, b + 7 - n, n)) {
    n = 7;
    if (!readMem(h_, r - n, b, n)) return false;
  }
  for (size_t i = 7 - n; i < 7; i++)
    if (const Addr x = r - 7 + i; in(x) && live_[at(x)]) b[i] = orig_[at(x)];
  if (!in(r)) {
    MEMORY_BASIC_INFORMATION q;
    if (!VirtualQueryEx(h_, (void*)r, &q, sizeof q) || !(q.Protect & 0xF0)) return false;
  }
  if (b[2] == 0xE8) return true;
  for (const size_t k : {2, 3, 4, 6, 7}) {
    x86::Insn i;
    if (k <= n && b[7 - k] == 0xFF && ((b[8 - k] >> 3) & 7) == 2 && x86::decode(b + 7 - k, k, r - k, sizeof(void*) == 8, i) && i.len == k) return true;
  }
  return false;
}

static std::string xmmText(const CONTEXT& c, int k) {  // k. xmm yazmacının tamamı
#ifdef _WIN64
  const u8* x = (const u8*)&c.FltSave.XmmRegisters[k];
#else
  const u8* x = c.ExtendedRegisters + 160 + (k & 7) * 16;
#endif
  std::string s = ";b;";
  for (int i = 0; i < 16; i++) s += "0123456789ABCDEF"[x[i] >> 4], s += "0123456789ABCDEF"[x[i] & 15];
  return s;
}

// Örnek alır. true: dönüşü beklenir ve nokta o zaman yeniden kurulur
bool Collector::sample(char what, u32 rva, const std::string& args, char ret, bool entry, Addr other, Addr r, DWORD tid, CONTEXT& c, u32& hits, u32& same, u64& last, u32 max) {
  Addr slot[24] = {};
  size_t got = 0;
  bool stack = false;
  for (size_t i = 0; i + 1 < args.size(); i += 2) stack |= args[i] >= '0' && args[i] <= '?';
  if (stack) readMem(h_, c.CSP + (entry ? sizeof(Addr) : 0), slot, sizeof slot, &got);
  Frame f;
  f.id = ++id_;
  std::string s(1, what);
  s += '\t' + hex(f.id) + '\t' + hex(rva) + '\t' + hex(tid) + '\t' + hex((u64)(clockMs() * 1000)) + '\t' + hex(other) + '\t' + args;
  const size_t head = s.size();
  if (other && !in(other) && named_.size() < 20000 && named_.emplace(other, true).second)
    if (const std::string n = addressName(other); !n.empty()) send("A\t" + hex(other) + '\t' + n);
  for (size_t i = 0; i + 1 < args.size(); i += 2) {
    const char loc = args[i], ty = args[i + 1];
    u64 v = 0;
    if (loc >= 'A' && loc <= 'P') {
#ifdef _WIN64
      v = (&c.Rax)[loc - 'A'];
#else
      const DWORD r[8] = {c.Eax, c.Ecx, c.Edx, c.Ebx, c.Esp, c.Ebp, c.Esi, c.Edi};
      v = loc - 'A' < 8 ? r[loc - 'A'] : 0;
#endif
    } else if (loc >= 'a' && loc <= 'p') {
#ifdef _WIN64
      v = c.FltSave.XmmRegisters[loc - 'a'].Low;
#else
      if (loc - 'a' < 8) std::memcpy(&v, c.ExtendedRegisters + 160 + (loc - 'a') * 16, 8);
#endif
    } else if (loc >= '0' && loc <= '?') {
      v = slot[loc - '0'];
      if (sizeof(Addr) == 4 && (ty == 'd' || ty == 'q')) v |= (u64)slot[loc - '0' + 1] << 32;
    }
    s += '\t' + hex(v);
    if (ty == 'm' && loc >= 'a' && loc <= 'p') s += xmmText(c, loc - 'a');
    if (ty == 'p' || ty == 's' || ty == 'w' || ty == '?') {
      std::string raw;
      s += look(h_, (Addr)v, ty, &raw);
      if (!raw.empty() && f.mem.size() < 8) f.mem.push_back({(int)(i / 2), ty, (Addr)v, std::move(raw)});
    }
  }
  const u64 h = std::hash<std::string>()(s.substr(head)) ^ other;
  same = h == last ? same + 1 : 0, last = h;
  hits++;
  f.send = same < 2;
  if (f.send) send(s);
  f.sp = c.CSP + (entry ? sizeof(Addr) : 0), f.back = r, f.ret = ret;
  f.again = hits < max && same < 3 ? rva : 0;
  if (!r || (entry && !returnsTo(r))) return false;
  if (in(r)) role_[at(r)] |= kReturn, one(r, true);
  else if (!far_.count(r)) {
    u8 o = 0;
    const u8 cc = 0xCC;
    if (far_.size() > 4096 || !readMem(h_, r, &o, 1) || o == 0xCC || !writeMem(h_, r, &cc, 1)) return false;
    far_[r] = o, farSeen_[r] = 1;
  }
  auto& st = frames_[tid];
  if (st.size() > 4096) st.erase(st.begin(), st.begin() + 2048);
  const bool again = f.again != 0;
  st.push_back(std::move(f));
  return again;
}

static double fromX87(const u8* p) {  // 80 bitlik sayı
  u64 m;
  u32 e = 0;
  std::memcpy(&m, p, 8), std::memcpy(&e, p + 8, 2);
  const bool neg = e & 0x8000;
  e &= 0x7FFF;
  if (!m) return neg ? -0.0 : 0.0;
  if (e == 0x7FFF) return m << 1 ? NAN : neg ? -INFINITY : INFINITY;
  const double d = std::ldexp((double)m, (int)e - 16383 - 63);
  return neg ? -d : d;
}

void Collector::back(Addr a, DWORD tid, CONTEXT& c) {
  auto it = frames_.find(tid);
  if (it == frames_.end()) return;
  auto& st = it->second;
  while (!st.empty() && st.back().sp <= c.CSP) {
    Frame f = std::move(st.back());
    st.pop_back();
    if (f.again && on_) one(base_ + f.again, true);
    if (f.back != a || !f.send || c.CSP - f.sp > 256) continue;
    u64 v = c.CAX;
    if (f.ret == 'v') v = 0;
#ifdef _WIN64
    else if (f.ret == 'f' || f.ret == 'd' || f.ret == 'x') v = c.FltSave.XmmRegisters[0].Low;
#else
    else if (f.ret == 'q') v |= (u64)c.Edx << 32;
    else if (f.ret == 'f' || f.ret == 'd') { const double d = fromX87(c.FloatSave.RegisterArea); std::memcpy(&v, &d, 8); }
    else if (f.ret == 'x' || f.ret == 'y') std::memcpy(&v, c.ExtendedRegisters + 160, f.ret == 'x' ? 8 : 4);  // xmm0: double, float
#endif
    std::string s = "R\t" + hex(f.id) + '\t' + f.ret + '\t' + hex(v);
    if (f.ret == 'm') s += xmmText(c, 0);
    if (f.ret == 'p' || f.ret == 's' || f.ret == 'w' || f.ret == '?') s += look(h_, (Addr)v, f.ret);
#ifdef _WIN64
    if (f.ret == 'g' && c.Rbx && c.Rbx < (1u << 24)) {  // Go metni: uzunluğu ikinci yazmaçta
      std::string t(std::min<size_t>((size_t)c.Rbx, 1024), 0);
      if (likely((Addr)v) && readMem(h_, (Addr)v, t.data(), t.size())) s += ";a;" + escape(ansi(t));
    }
#endif
    for (const Frame::Mem& m : f.mem) {  // çağrının değiştirdiği bellek
      std::string now;
      const std::string t = look(h_, m.at, m.type, &now);
      if (now != m.was && !t.empty()) s += '\t' + hex(m.arg) + t;
    }
    send(s);
  }
}

void Collector::flush() {
  std::lock_guard l(m_);
  if (cover_.empty()) return;
  std::string s = "B\t";
  for (u32 r : cover_) s += hex(r), s += ' ';
  cover_.clear();
  send(s);
}

// ---------------------------------------------------------------- veriler

void Collector::keepData() {
  std::lock_guard l(m_);
  if (!base_ || !h_) return;
  kept_ = was_;
  for (auto& [a, b] : kept_)
    for (size_t i = 0; i < b.size(); i += 0x10000) readMem(h_, a + i, b.data() + i, std::min<size_t>(0x10000, b.size() - i));
}
bool Collector::readKept(Addr a, void* buf, size_t n) const {
  std::lock_guard l(m_);
  for (auto& [x, b] : kept_) if (a >= x && a - x <= b.size() && n <= b.size() - (a - x)) return std::memcpy(buf, b.data() + (a - x), n), true;
  return false;
}
std::string Collector::changes() const {
  std::lock_guard l(m_);
  static const char* d = "0123456789ABCDEF";
  std::string r;
  size_t total = 0;
  for (size_t i = 0; i < kept_.size() && i < was_.size(); i++) {
    const std::string &x = was_[i].second, &y = kept_[i].second;
    for (size_t k = 0; k + 16 <= y.size() && total < (4u << 20);) {
      if (!std::memcmp(x.data() + k, y.data() + k, 16)) { k += 16; continue; }
      size_t e = k;
      while (e + 16 <= y.size() && e - k < 4096 && std::memcmp(x.data() + e, y.data() + e, 16)) e += 16;
      r += hex(kept_[i].first + k) + ':';
      for (size_t j = k; j < e; j++) r += d[(u8)y[j] >> 4], r += d[(u8)y[j] & 15];
      r += ' ', total += e - k, k = e;
    }
  }
  return r;
}

}  // namespace nokta
