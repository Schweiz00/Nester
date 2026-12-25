// İmza yazımı ve eşleştirme. Davranış, Detect It Easy'nin kendi eşleştiricisiyle (horsicq/Formats, xbinary.cpp) aynıdır.
#include "imza.h"

namespace nester::kural {

Pattern parsePattern(std::string_view text) {
  Pattern r;
  // Tırnaklı metin onaltılığa çevrilir, boşluk atılır, ? ile . aynıdır
  std::string s;
  bool quoted = false;
  for (const char c : text) {
    if (c == '\'') quoted = !quoted;
    else if (quoted) s += std::format("{:02x}", (u8)c);
    else if (c == '?') s += '.';
    else if (c != ' ') s += (char)(c >= 'A' && c <= 'Z' ? c + 32 : c);
  }
  if (quoted || s.empty()) return r;
  auto digit = [](char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; };
  auto bytes = [&](size_t& i, std::string& out) {
    const size_t a = i;
    while (i < s.size() && digit(s[i]) >= 0) i++;
    if (i == a || ((i - a) & 1)) return false;
    for (size_t k = a; k < i; k += 2) out += (char)(digit(s[k]) << 4 | digit(s[k + 1]));
    return true;
  };
  auto same = [&](size_t& i, char c) {
    const size_t a = i;
    while (i < s.size() && s[i] == c) i++;
    return i - a;
  };
  for (size_t i = 0; i < s.size();) {
    Part p;
    const char c = s[i], d = i + 1 < s.size() ? s[i + 1] : 0;
    if (c == '.' || c == '*') {
      const size_t n = same(i, c);
      if (n & 1) return r;
      p.op = c == '.' ? Part::Skip : Part::NotNull, p.n = (u32)(n / 2);
    } else if ((c == '%' && (d == '%' || d == '&')) || (c == '!' && d == '%') || (c == '_' && d == '%')) {
      p.op = c == '!' ? Part::NotAnsi : c == '_' ? Part::NotAnsiNull : d == '%' ? Part::Ansi : Part::AnsiNumber;
      while (i + 1 < s.size() && s[i] == c && s[i + 1] == d) i += 2, p.n++;
    } else if (c == '+') {
      p.op = Part::Find, p.n = (u32)(32 * same(i, '+'));
      if (!bytes(i, p.bytes)) return r;
    } else if (c == '$' || c == '#') {
      const size_t n = same(i, c);
      if (n != 2 && n != 4 && n != 8 && n != 16) return r;
      p.op = c == '$' ? Part::Rel : Part::Abs, p.n = (u32)(n / 2);
      if (c == '#' && i < s.size() && s[i] == '[') {
        const size_t e = s.find(']', i);
        if (e == s.npos) return r;
        i = e + 1;
      }
    } else if (!bytes(i, p.bytes)) {
      return r;
    }
    if (p.op == Part::Bytes) p.n = (u32)p.bytes.size();
    r.parts.push_back(std::move(p));
  }
  size_t at = 0, best = 0;
  bool fixed = true;
  for (size_t k = 0; k < r.parts.size(); k++) {
    const Part& p = r.parts[k];
    if (p.op == Part::Find || p.op == Part::Rel || p.op == Part::Abs) {
      fixed = false;
      break;
    }
    if (p.op == Part::Bytes && p.bytes.size() > best) best = p.bytes.size(), r.anchor = (int)k, r.anchorAt = at;
    at += p.n;
  }
  if (fixed) r.length = at;
  r.ok = true;
  return r;
}

bool matchPattern(const Pattern& pt, std::span<const u8> d, i64 at, const Places& w) {
  const i64 size = (i64)d.size();
  if (!pt.ok || at < 0 || at > size) return false;
  for (auto& p : pt.parts) {
    const i64 need = p.op == Part::Find ? (i64)p.n + (i64)p.bytes.size() : p.n;
    if (need > size - at) return false;
    const u8* q = d.data() + at;
    auto all = [&](auto&& f) { return std::all_of(q, q + p.n, f); };
    const auto ansi = [](u8 c) { return c >= 0x20 && c < 0x80; };
    switch (p.op) {
      case Part::Bytes:
        if (std::memcmp(q, p.bytes.data(), p.bytes.size()) != 0) return false;
        at += p.n;
        break;
      case Part::Skip: at += p.n; break;
      case Part::NotNull:
        if (!all([](u8 c) { return c != 0; })) return false;
        at += p.n;
        break;
      case Part::Ansi:
        if (!all(ansi)) return false;
        at += p.n;
        break;
      case Part::NotAnsi:
        if (!all([&](u8 c) { return !ansi(c); })) return false;
        at += p.n;
        break;
      case Part::NotAnsiNull:
        if (!all([&](u8 c) { return c && !ansi(c); })) return false;
        at += p.n;
        break;
      case Part::AnsiNumber:
        if (!all([](u8 c) { return c >= '0' && c <= '9'; })) return false;
        at += p.n;
        break;
      case Part::Find: {
        const size_t k = std::string_view((const char*)q, (size_t)need).find(p.bytes);
        if (k == std::string_view::npos) return false;
        at += (i64)(k + p.bytes.size());
        break;
      }
      case Part::Rel: {
        u64 v = 0;
        std::memcpy(&v, q, p.n);
        const i64 va = w.toVa(at);
        if (va < 0) return false;
        at = w.toFile((u64)va + p.n + (u64)signExt(v, (int)p.n));
        break;
      }
      case Part::Abs: {
        u64 v = 0;
        std::memcpy(&v, q, p.n);
        at = w.toFile(v);
        break;
      }
    }
    if (at < 0 || at > size) return false;
  }
  return true;
}

i64 findPattern(const Pattern& p, std::span<const u8> d, i64 from, i64 size, const Places& w, const std::function<bool()>& stop) {
  const i64 total = (i64)d.size();
  if (!p.ok || from < 0 || from >= total) return -1;
  if (size < 0 || size > total - from) size = total - from;
  const i64 end = from + size - (p.length ? (i64)p.length - 1 : 0);  // boyu belli desen aralığa bütünüyle sığmalı
  if (end <= from) return -1;
  if (p.anchor >= 0) {
    const std::string& key = p.parts[(size_t)p.anchor].bytes;
    const std::string_view all((const char*)d.data(), (size_t)std::min<i64>(total, end + (i64)p.anchorAt + (i64)key.size()));
    u32 tick = 0;
    for (size_t k = (size_t)from + p.anchorAt; (k = all.find(key, k)) != all.npos; k++) {
      const i64 at = (i64)(k - p.anchorAt);
      if (at >= end) return -1;
      if (matchPattern(p, d, at, w)) return at;
      if (!(++tick & 0xFFF) && stop()) return -1;
    }
    return -1;
  }
  for (i64 at = from; at < end; at++) {
    if (matchPattern(p, d, at, w)) return at;
    if (!(at & 0xFFFF) && stop()) return -1;
  }
  return -1;
}

}  // namespace nester::kural
