#include "tara.h"

#include <windows.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <mutex>

#include "bridge/bridgemain.h"
#include "nokta.h"

using namespace nokta;

namespace tara {
namespace {

constexpr size_t kChunk = 0x100000;
#ifdef _WIN64
constexpr u64 kMost = 3ull << 30;    // saklanan bellek hâli en çok bu kadar yer tutar
#else
constexpr u64 kMost = 600ull << 20;
#endif

// Belleğin bir parçası. Adayı çoksa baytları ve her yer için bir bit, azsa yalnız adayların yeri ile değeri durur.
struct Chunk {
  Addr at = 0;
  u32 size = 0;                                 // son adayın baytları dahil
  std::vector<u8> bytes;
  std::vector<u64> on;
  std::vector<std::pair<u32, u64>> few;
  size_t count = 0;
};
std::vector<Chunk> g_all;
char g_type = 0;
std::mutex g_m;
HANDLE process() { return DbgGetProcessHandle(); }

size_t sizeOf(char t) { return t == '1' ? 1 : t == '2' ? 2 : t == '8' || t == 'd' ? 8 : 4; }
size_t stepOf(char t) { return std::min<size_t>(sizeOf(t), 4); }

template <class T>
bool fits(T now, T was, char how, T lo, T hi) {
  if constexpr (std::is_floating_point_v<T>)
    if (!std::isfinite(now) || !std::isfinite(was)) return false;
  switch (how) {
    case '=': return now >= lo && now <= hi;
    case '!': return now != was;
    case '.': return now == was;
    case '>': return now > was;
    case '<': return now < was;
    default: return true;
  }
}
template <class T> T load(const u8* p) { T v; std::memcpy(&v, p, sizeof v); return v; }
template <class T> T from(u64 v) { T r; std::memcpy(&r, &v, sizeof r); return r; }
template <class T> u64 bits(T v) { u64 r = 0; std::memcpy(&r, &v, sizeof v); return r; }

// Parçayı yeni okunan baytlara göre daraltır; ilk taramada (first) her yer adaydır
template <class T>
void narrow(Chunk& c, std::vector<u8>& now, size_t got, char how, T lo, T hi, bool first) {
  constexpr size_t step = std::min<size_t>(sizeof(T), 4);
  const size_t places = got >= sizeof(T) ? (got - sizeof(T)) / step + 1 : 0;
  c.count = 0;
  if (!first && c.bytes.empty()) {
    size_t k = 0;
    for (auto& [off, was] : c.few)
      if (off + sizeof(T) <= got)
        if (const T v = load<T>(now.data() + off); fits(v, from<T>(was), how, lo, hi)) c.few[k++] = {off, bits(v)};
    c.few.resize(k), c.count = k;
    return;
  }
  std::vector<u64> on((places + 63) / 64);
  for (size_t w = 0; w < on.size(); w++) {
    const u64 had = first ? ~0ull : w < c.on.size() ? c.on[w] : 0;
    if (!had) continue;
    u64 r = 0;
    for (size_t i = w * 64, e = std::min(places, i + 64), b = 0; i < e; i++, b++)
      if (had >> b & 1) {
        const T v = load<T>(now.data() + i * step);
        r |= (u64)fits(v, first ? v : load<T>(c.bytes.data() + i * step), how, lo, hi) << b;
      }
    on[w] = r, c.count += (size_t)std::popcount(r);
  }
  c.few.clear();
  if (c.count * 64 < got) {  // azaldı: baytlar bırakılır
    c.few.reserve(c.count);
    for (size_t w = 0; w < on.size(); w++)
      for (u64 r = on[w]; r; r &= r - 1) {
        const size_t off = (w * 64 + (size_t)std::countr_zero(r)) * step;
        c.few.push_back({(u32)off, bits(load<T>(now.data() + off))});
      }
    c.bytes = {}, c.on = {}, c.size = (u32)got;
  } else {
    now.resize(got);
    c.bytes = std::move(now), c.on = std::move(on), c.size = (u32)got, now = {};
  }
}
void narrow(Chunk& c, std::vector<u8>& now, size_t got, char how, u64 lo, u64 hi, bool first) {
  switch (g_type) {
    case '1': return narrow<signed char>(c, now, got, how, from<signed char>(lo), from<signed char>(hi), first);
    case '2': return narrow<short>(c, now, got, how, from<short>(lo), from<short>(hi), first);
    case '8': return narrow<long long>(c, now, got, how, from<long long>(lo), from<long long>(hi), first);
    case 'f': return narrow<float>(c, now, got, how, from<float>(lo), from<float>(hi), first);
    case 'd': return narrow<double>(c, now, got, how, from<double>(lo), from<double>(hi), first);
    default: return narrow<int>(c, now, got, how, from<int>(lo), from<int>(hi), first);
  }
}
size_t total() {
  size_t n = 0;
  for (auto& c : g_all) n += c.count;
  return n;
}
u64 weight(const Chunk& c) { return c.bytes.size() + c.on.size() * 8 + c.few.size() * sizeof c.few[0]; }

}  // namespace

void clear() {
  std::lock_guard l(g_m);
  g_all = {}, g_type = 0;
}

bool start(char type, char how, u64 lo, u64 hi, std::string& out) {
  std::lock_guard l(g_m);
  g_all = {}, g_type = type;
  u64 held = 0;
  bool cut = false;
  std::vector<u8> b;
  MEMORY_BASIC_INFORMATION q;
  try {
    for (Addr a = 0; !cut && VirtualQueryEx(process(), (void*)a, &q, sizeof q); a = (Addr)q.BaseAddress + q.RegionSize) {
      const DWORD pr = q.Protect & 0xFF;
      if (q.State == MEM_COMMIT && !(q.Protect & (PAGE_GUARD | PAGE_NOCACHE)) && (pr == PAGE_READWRITE || pr == PAGE_WRITECOPY || pr == PAGE_EXECUTE_READWRITE || pr == PAGE_EXECUTE_WRITECOPY))
        for (size_t i = 0; i < q.RegionSize; i += kChunk) {
          const size_t n = std::min<size_t>(q.RegionSize - i, kChunk + sizeOf(type) - stepOf(type));
          size_t got = 0;
          Chunk c;
          c.at = (Addr)q.BaseAddress + i;
          b.resize(n);
          readMem(process(), c.at, b.data(), n, &got);
          if (!got) continue;
          hideOwn(c.at, b.data(), got);
          narrow(c, b, got, how, lo, hi, true);
          if (!c.count) continue;
          held += weight(c), g_all.push_back(std::move(c));
          if (held > kMost) { cut = true; break; }
        }
      if ((Addr)q.BaseAddress + q.RegionSize <= a) break;
    }
  } catch (const std::bad_alloc&) {
    cut = true;
  }
  out = hex(total()) + '\t' + (cut ? "1" : "0");
  return true;
}

bool again(char how, u64 lo, u64 hi, std::string& out) {
  std::lock_guard l(g_m);
  if (!g_type) return out = "önce ilk tarama yapılmalı", false;
  std::vector<u8> b;
  for (auto& c : g_all) {
    // Az adayda yalnız onların arası okunur
    const size_t n = c.bytes.empty() ? c.few.back().first + sizeOf(g_type) : c.size;
    size_t got = 0;
    b.resize(n);
    readMem(process(), c.at, b.data(), n, &got);
    hideOwn(c.at, b.data(), got);
    narrow(c, b, got, how, lo, hi, false);
  }
  std::erase_if(g_all, [](const Chunk& c) { return !c.count; });
  out = hex(total()) + "\t0";
  return true;
}

void list(size_t from, size_t most, std::string& out) {
  std::lock_guard l(g_m);
  out = hex(total()) + '\t';
  const size_t size = sizeOf(g_type), step = stepOf(g_type);
  auto put = [&](Addr at, u64 was) {
    u64 now = 0;
    size_t got = 0;
    readMem(process(), at, &now, size, &got);
    out += hex(at) + ' ' + (got == size ? hex(now) : "?") + ' ' + hex(was) + '\t';
  };
  for (auto& c : g_all) {
    if (from >= c.count) { from -= c.count; continue; }
    if (c.bytes.empty()) {
      for (size_t i = from; i < c.few.size() && most; i++, most--) put(c.at + c.few[i].first, c.few[i].second);
    } else {
      size_t skip = from;
      for (size_t w = 0; w < c.on.size() && most; w++)
        for (u64 r = c.on[w]; r && most; r &= r - 1) {
          if (skip) { skip--; continue; }
          const size_t off = (w * 64 + (size_t)std::countr_zero(r)) * step;
          u64 was = 0;
          std::memcpy(&was, c.bytes.data() + off, size);
          put(c.at + off, was), most--;
        }
    }
    from = 0;
    if (!most) break;
  }
}

}  // namespace tara
