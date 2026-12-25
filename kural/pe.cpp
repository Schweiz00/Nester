#include "pe.h"

namespace nester::kural {
namespace {

// Yansıtılmış CRC-32C çokterimlisi, başlangıç 0, sonda evirme
struct Crc {
  u32 v = 0;
  void add(std::string_view s) {
    static const auto table = [] {
      std::array<u32, 256> t{};
      for (u32 k = 0; k < 256; k++) {
        u32 c = k;
        for (int b = 0; b < 8; b++) c = c & 1 ? c >> 1 ^ 0x82F63B78 : c >> 1;
        t[k] = c;
      }
      return t;
    }();
    for (const char c : s) v = table[(v ^ (u8)c) & 0xFF] ^ v >> 8;
  }
};
u32 crcOf(std::string_view s) {
  Crc c;
  c.add(s);
  return ~c.v;
}

}  // namespace

std::string latin(std::string_view s) {
  std::string r;
  r.reserve(s.size());
  for (const u8 c : s)
    if (c < 0x80) r += (char)c;
    else r += (char)(0xC0 | c >> 6), r += (char)(0x80 | (c & 0x3F));
  return r;
}

u64 Pe::num(i64 at, int n, bool big) const {
  u64 v = 0;
  if (at < 0 || (u64)at > d.size() || (size_t)n > d.size() - (size_t)at) return 0;
  for (int k = 0; k < n; k++) v |= (u64)d[(size_t)at + k] << 8 * (big ? n - 1 - k : k);
  return v;
}
std::string Pe::text(i64 at, i64 most) const {
  if (at < 0 || (u64)at >= d.size() || most <= 0) return {};
  const char* p = (const char*)d.data() + at;
  return latin({p, strnlen(p, (size_t)std::min<i64>({most, 0x10000, (i64)d.size() - at}))});
}

i64 Pe::toOffset(u64 rva) const {
  const auto o = rva < I.mem.size() ? I.fileOffset(I.base + rva) : std::nullopt;
  return o && *o < d.size() ? (i64)*o : -1;
}
i64 Pe::toRva(i64 o) const {
  if (o < 0 || (u64)o >= d.size()) return -1;
  for (auto& s : sections)
    if (const i64 a = I.fileAlign >= 0x200 ? s.off & ~0x1FFu : s.off; o >= a && o < a + s.size) return s.rva + (o - a);  // Windows konumu 512'ye yuvarlar
  return o < (i64)I.sizeOfHeaders ? o : -1;
}
int Pe::sectionOf(u32 rva) const {
  for (size_t k = 0; k < sections.size(); k++)
    if (rva >= sections[k].rva && (u64)rva < (u64)sections[k].rva + std::max(sections[k].vsize, sections[k].size)) return (int)k;
  return -1;
}

Pe::Pe(const Image& image) : I(image), d(image.file) {
  nt = (size_t)num(0x3C, 4), opt = nt + 24;
  const u64 b = I.base;
  if (I.entryRva) ep = toOffset(I.entryRva);

  const i64 table = (i64)opt + (i64)num(nt + 20, 2);
  const u64 symbols = num(nt + 12, 4), strings = symbols ? symbols + num(nt + 16, 4) * 18 : 0;
  for (int k = 0, n = (int)std::min<u64>(num(nt + 6, 2), 200); k < n; k++) {
    const i64 h = table + k * 40;
    if (h + 40 > (i64)d.size()) break;
    Sec s{text(h, 8), (u32)num(h + 12, 4), (u32)num(h + 8, 4), (u32)num(h + 20, 4), (u32)num(h + 16, 4), (u32)num(h + 36, 4)};
    if (s.name.size() > 1 && s.name[0] == '/' && strings)
      if (std::string l = text((i64)strings + atoi(s.name.c_str() + 1), 256); !l.empty()) s.name = std::move(l);
    sections.push_back(std::move(s));
  }

  auto word = [&](u64 rva, auto& v) { return I.read(b + rva, v); };
  // Bozuk dosyada bütün kitaplıklar aynı uzun listeyi gösterebilir: sayı ve yazı toplamda da sınırlı
  size_t left = 200000, room = 16u << 20;
  if (const auto [rva, size] = I.directory(1); rva) {
    std::string all;
    for (u32 at = rva; libs.size() < 4096; at += 20) {
      u32 orig = 0, name = 0, first = 0;
      if (!word(at, orig) || !word((u64)at + 12, name) || !word((u64)at + 16, first) || !name || (!orig && !first)) break;
      Lib l;
      l.name = latin(I.readCString(b + name, 256));
      std::string joined;
      const u32 step = I.x64 ? 8 : 4;
      for (u64 t = orig ? orig : first; left && room > 4096; t += step, left--) {
        u64 v = 0;
        if (!I.readPtr(b + t, v) || !v) break;
        std::string f = v >> (step * 8 - 1) ? std::to_string(v & 0xFFFF) : v < I.mem.size() ? latin(I.readCString(b + v + 2, 1024)) : std::string();
        hash64 += crcOf(l.name + " " + f);
        all += l.name + f, joined += f;
        room -= std::min(room, l.name.size() + f.size());
        l.functions.push_back(std::move(f));
      }
      l.hash = crcOf(joined);
      libs.push_back(std::move(l));
    }
    hash32 = libs.empty() ? 0 : crcOf(all);
  }

  if (const auto [rva, size] = I.directory(0); rva) {
    u32 count = 0, names = 0, nameTable = 0, ordinals = 0;
    if (word((u64)rva + 20, count) && word((u64)rva + 24, names) && word((u64)rva + 32, nameTable) && word((u64)rva + 36, ordinals)) {
      exports.resize(std::min(count, 65536u)), room = 16u << 20;
      for (u32 k = 0; k < std::min(names, 65536u) && room > 4096; k++) {
        u16 o = 0;
        u32 n = 0;
        if (!word((u64)ordinals + k * 2ull, o) || !word((u64)nameTable + k * 4ull, n)) break;
        if (o < exports.size()) exports[o] = latin(I.readCString(b + n, 1024)), room -= std::min(room, exports[o].size());
      }
    }
  }

  if (const auto [rva, size] = I.directory(6); rva)
    for (u32 k = 0; k < std::min(size / 28, 64u); k++) {
      const u64 e = (u64)rva + k * 28;
      u32 type = 0, len = 0, at = 0;
      if (word(e + 12, type) && word(e + 16, len) && word(e + 24, at)) debug.push_back({type, at, len});
    }

  if (const auto [root, size] = I.directory(2); root) {
    auto name = [&](u32 v) {
      std::string s;
      u16 n = 0;
      const u64 at = (u64)root + (v & 0x7FFFFFFF);
      if (v >> 31 && word(at, n))
        if (n = std::min<u16>(n, 512); const u8* p = I.at(b + at + 2, (size_t)n * 2)) {
          std::wstring w(n, 0);
          std::memcpy(w.data(), p, (size_t)n * 2);
          s = toUtf8(w);
        }
      return s;
    };
    size_t visits = 200000;  // kendini gösteren klasörlerde takılmamak için
    auto walk = [&](auto& self, u32 dir, int level, const Res& up) -> void {
      u16 a = 0, c = 0;
      if (!word((u64)root + dir + 12, a) || !word((u64)root + dir + 14, c)) return;
      for (u32 k = 0; k < (u32)a + c && resources.size() < 10000 && visits; k++) {
        visits--;
        u32 id = 0, to = 0;
        if (!word((u64)root + dir + 16 + k * 8ull, id) || !word((u64)root + dir + 20 + k * 8ull, to)) return;
        Res r = up;
        if (level == 0) r.typeName = name(id), r.type = id >> 31 ? 0 : id;
        if (level == 1) r.idName = name(id), r.id = id >> 31 ? 0 : id;
        if (to >> 31) {
          if (level < 2) self(self, to & 0x7FFFFFFF, level + 1, r);
          continue;
        }
        u32 rva = 0;
        if (!word((u64)root + to, rva) || !word((u64)root + to + 4, r.size)) continue;
        r.off = toOffset(rva);
        if (r.type == 16 && fixedVersion.empty() && num(r.off + 40, 4) == 0xFEEF04BD) fixedVersion = std::format("{}.{}", num(r.off + 50, 2), num(r.off + 48, 2));
        resources.push_back(std::move(r));
      }
    };
    walk(walk, 0, 0, {});
  }
}

}  // namespace nester::kural
