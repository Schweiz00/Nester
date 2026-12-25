// x64dbg'nin iz dosyası: "TRAC", u32 başlık boyu, JSON başlık; sonra bloklar. Komut bloğu (0):
//   u8 değişen yazmaç sayısı, u8 bellek erişimi sayısı, u8 bayraklar (0x80: iş parçacığı yazılı, alt 4 bit: komut boyu),
//   [u32 iş parçacığı], komut baytları, yazmaç yerleri (öncekinden fark), değerleri, bellek bayrakları (1: değişmedi),
//   bellek adresleri, eski değerler, değişenlerin yeni değerleri. 512 komutta bir yazmaçların hepsi yazılır.
#include "nester/record.h"

#include <algorithm>
#include <cstring>

namespace nester {
namespace {

struct Block {
  u8 changed = 0, mems = 0, flags = 0;
  const u8 *tid = nullptr, *code = nullptr, *where = nullptr, *values = nullptr, *same = nullptr, *addr = nullptr, *was = nullptr, *now = nullptr;
  size_t size = 0;
  int len() const { return flags & 15; }
};
// Dosyanın sonunda yarım kalmış blok okunmaz
bool parse(const u8* p, size_t left, size_t w, Block& b) {
  if (left < 4 || p[0]) return false;
  b.changed = p[1], b.mems = p[2], b.flags = p[3];
  size_t at = 4;
  auto take = [&](size_t n) { const u8* r = p + at; at += n; return at <= left ? r : nullptr; };
  if (b.flags & 0x80) b.tid = take(4);
  b.code = take((size_t)b.len());
  b.where = take(b.changed), b.values = take(b.changed * w);
  b.same = take(b.mems), b.addr = take(b.mems * w), b.was = take(b.mems * w);
  if (at > left) return false;
  size_t fresh = 0;
  for (int i = 0; i < b.mems; i++) fresh += !(b.same[i] & 1);
  b.now = take(fresh * w);
  return b.size = at, at <= left;
}
u64 word(const u8* p, size_t w) {
  u64 v = 0;
  std::memcpy(&v, p, w);
  return v;
}
// Yazmaç dökümündeki sıra: 64 bitte 18, 32 bitte 10 sözcük bizim
int slotOf(size_t i, bool x64) {
  if (x64) return i < 18 ? (int)i : -1;
  return i < 8 ? (int)i : i == 8 ? 16 : i == 9 ? 17 : -1;
}
// Bloktaki yazmaç değerlerini işler
template <class F> void registers(const Block& b, size_t w, F f) {
  size_t i = (size_t)-1;
  for (int k = 0; k < b.changed; k++) i += b.where[k] + 1u, f(i, word(b.values + (size_t)k * w, w));
}
constexpr size_t kFullAt = 100;  // tam dökümde 172 (x64) ya da 216 (x86) sözcük vardır; sayı bir bayta sığdırılır

}  // namespace

const char* TraceFile::regName(int i, bool x64) {
  static const char* const a[] = {"rax", "rcx", "rdx", "rbx", "rsp", "rbp", "rsi", "rdi", "r8", "r9", "r10", "r11", "r12", "r13", "r14", "r15", "rip", "eflags"};
  static const char* const b[] = {"eax", "ecx", "edx", "ebx", "esp", "ebp", "esi", "edi", "", "", "", "", "", "", "", "", "eip", "eflags"};
  return i < 0 || i > 17 ? "" : (x64 ? a : b)[i];
}

std::shared_ptr<const TraceFile> TraceFile::open(const std::wstring& path, std::string& err) {
  auto t = std::make_shared<TraceFile>();
  FILE* f = _wfsopen(path.c_str(), L"rb", _SH_DENYNO);  // kayıt sürerken de okunabilir
  if (!f) return err = "iz dosyası açılamadı", nullptr;
  _fseeki64(f, 0, SEEK_END);
  const u64 size = (u64)_ftelli64(f);
  _fseeki64(f, 0, SEEK_SET);
  if (size > 1ull << 30) return fclose(f), err = "iz dosyası çok büyük (1 GB'tan fazla)", nullptr;
  t->d_.resize((size_t)size);
  t->d_.resize(size ? fread(t->d_.data(), 1, t->d_.size(), f) : 0);
  fclose(f);
  const std::vector<u8>& d = t->d_;
  u32 head = 0;
  if (d.size() < 8 || std::memcmp(d.data(), "TRAC", 4)) return err = "bu bir x64dbg iz dosyası değil", nullptr;
  std::memcpy(&head, d.data() + 4, 4);
  if (head > d.size() - 8) return err = "iz dosyası bozuk", nullptr;
  const std::string json((const char*)d.data() + 8, head);
  auto field = [&](const std::string& name) {
    std::string v;
    size_t k = json.find("\"" + name + "\"");
    if (k == json.npos || (k = json.find('"', json.find(':', k))) == json.npos) return v;
    for (k++; k < json.size() && json[k] != '"'; k++) {
      if (json[k] == '\\' && k + 1 < json.size()) k++;
      v += json[k];
    }
    return v;
  };
  t->x64_ = field("arch") != "x86", t->program_ = field("path");
  if (const std::string c = field("compression"); !c.empty()) return err = "sıkıştırılmış iz dosyası okunamıyor", nullptr;
  const size_t w = t->x64_ ? 8 : 4;
  for (size_t at = 8 + (size_t)head; at < d.size();) {
    if (d[at] >= 0x80) {  // eklentilerin bloğu: türü, boyu, verisi
      if (d.size() - at < 5) break;
      u32 n = 0;
      std::memcpy(&n, &d[at + 1], 4);
      at += 5 + (size_t)n;
      continue;
    }
    Block b;
    if (!parse(&d[at], d.size() - at, w, b)) break;
    if (b.changed >= kFullAt || t->at_.empty()) t->full_.push_back(t->at_.size());
    t->at_.push_back(at), at += b.size;
  }
  return t;
}

std::vector<TraceStep> TraceFile::steps(size_t from, size_t n) const {
  std::vector<TraceStep> r;
  if (from >= size()) return r;
  n = std::min(n, size() - from);
  const size_t w = x64_ ? 8 : 4;
  size_t i = *std::prev(std::upper_bound(full_.begin(), full_.end(), from));
  TraceStep s;
  auto step = [&](size_t k, Block& b) {
    parse(&d_[(size_t)at_[k]], d_.size() - (size_t)at_[k], w, b);
    registers(b, w, [&](size_t q, u64 v) { if (const int x = slotOf(q, x64_); x >= 0) s.regs[(size_t)x] = v; });
    if (b.tid) std::memcpy(&s.tid, b.tid, 4);
  };
  r.reserve(n);
  for (; i < from + n; i++) {
    Block b;
    step(i, b);
    if (!r.empty()) r.back().after = s.regs;
    if (i < from) continue;
    s.no = i, s.ip = s.regs[16];
    s.code.assign(b.code, b.code + b.len());
    s.mem.clear();
    const u8* now = b.now;
    for (size_t k = 0; k < b.mems; k++) {
      TraceStep::Mem m{word(b.addr + k * w, w), word(b.was + k * w, w), 0};
      m.now = m.was;
      if (!(b.same[k] & 1)) m.now = word(now, w), now += w;
      s.mem.push_back(m);
    }
    r.push_back(s);
  }
  if (i < size()) {  // son komutun sonucu bir sonraki blokta
    Block b;
    step(i, b);
    r.back().after = s.regs;
  } else if (!r.empty()) {
    r.back().after = r.back().regs;
  }
  return r;
}

std::vector<size_t> TraceFile::find(u64 value, size_t most) const {
  std::vector<size_t> r;
  const size_t w = x64_ ? 8 : 4;
  std::array<u64, 18> regs{};
  bool first = true;
  for (size_t i = 0; i < size() && r.size() < most; i++) {
    Block b;
    parse(&d_[(size_t)at_[i]], d_.size() - (size_t)at_[i], w, b);
    bool hit = false;
    registers(b, w, [&](size_t q, u64 v) {
      const int x = slotOf(q, x64_);
      if (x < 0) return;
      if (v == value && (first || regs[(size_t)x] != v) && x < 16) hit = true;
      regs[(size_t)x] = v;
    });
    // Yazmaç bu komuttan önce o değeri almış: onu üreten komut bir öncekidir
    if (hit && (r.empty() || r.back() != (i ? i - 1 : 0))) r.push_back(i ? i - 1 : 0);
    first = false;
    const u8* now = b.now;
    bool seen = false;
    for (size_t k = 0; k < b.mems; k++) {
      seen |= word(b.was + k * w, w) == value;
      if (!(b.same[k] & 1)) seen |= word(now, w) == value, now += w;
    }
    if (seen && (r.empty() || r.back() != i)) r.push_back(i);
  }
  return r;
}

}  // namespace nester
