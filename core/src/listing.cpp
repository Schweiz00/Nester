#include "nester/listing.h"

namespace nester {
using namespace x86;

// ---------------------------------------------------------------- komut satırı

namespace {

bool identChar(char c) { return std::isalnum((u8)c) || c == '_' || (u8)c >= 0x80; }

bool registerName(std::string_view w) {
  static const std::unordered_set<std::string> set = [] {
    std::unordered_set<std::string> s;
    for (int i = 0; i < 16; i++)
      for (int z : {1, 2, 4, 8}) s.insert(regName({RC::Gpr, (u8)i}, z));
    for (int i = 0; i < 4; i++) s.insert(regName({RC::GprHi, (u8)i}, 1));
    for (int i = 0; i < 32; i++)
      for (const char* p : {"xmm", "ymm", "zmm"}) s.insert(p + std::to_string(i));
    for (int i = 0; i < 8; i++) s.insert("mm" + std::to_string(i)), s.insert("k" + std::to_string(i)), s.insert("dr" + std::to_string(i)), s.insert("cr" + std::to_string(i));
    for (const char* p : {"rip", "eip", "es", "cs", "ss", "ds", "fs", "gs", "st"}) s.insert(p);
    return s;
  }();
  return w.size() <= 5 && set.count(std::string(w));
}

std::string oneLine(std::string s) {
  for (size_t i = 0; i < s.size(); i++)
    if (s[i] == '\n') s.replace(i, 1, " | ");
    else if (s[i] == '\r') s.erase(i--, 1);
  return s;
}

AsmToken::Kind kindOf(const Program& p, u64 va, const std::string& label) {
  if (p.functionIndex(va) >= 0) return AsmToken::Func;
  if (p.importIndex(va) >= 0) return AsmToken::Import;
  if (!label.empty() && (label[0] == '"' || label.starts_with("L\""))) return AsmToken::String;
  if (p.isCode(va)) return AsmToken::Label;
  return AsmToken::Data;
}

void addRemarks(const Program& p, u64 va, std::string& s, std::vector<AsmToken>& out) {
  for (auto& r : p.remarks(va, va + 1)) {
    s += "  ";
    const std::string t = "; " + oneLine(r.text);
    out.push_back({(u32)s.size(), (u32)t.size(), r.user ? AsmToken::Comment : AsmToken::Note, 0});
    s += t;
  }
}

}  // namespace

std::string formatTokens(const Program& p, const Insn& in, std::vector<AsmToken>& out, bool remarks) {
  out.clear();
  // Adların nereye yazıldığı, biçimlendirici onları istedikçe kaydedilir
  std::vector<std::pair<std::string, u64>> names;
  FormatOptions fo;
  fo.symbol = [&](u64 va) {
    std::string l = p.img->contains(va) ? p.label(va) : std::string();
    if (!l.empty()) names.push_back({l, va});
    return l;
  };
  std::string s = format(in, fo);
  size_t pos = s.find(' ');
  if (pos == s.npos) pos = s.size();
  if (in.lock || in.rep || in.repne)  // "rep movsb", "lock xadd [...]": önek de adın parçası
    if (const size_t q = s.find(' ', pos + 1); in.nops || q == s.npos) pos = q == s.npos ? s.size() : q;
  out.push_back({0, (u32)pos, in.flow == Flow::Call ? AsmToken::CallOp : in.flow == Flow::Jump || in.flow == Flow::CondJump || in.flow == Flow::Ret ? AsmToken::Branch : AsmToken::Mnemonic, 0});
  // Hizalı görünüm: işlenenler sabit sütunda başlar
  if (pos < s.size()) {
    size_t pad = pos < 7 ? 7 - pos : 0;
    s.insert(pos, pad, ' ');
    pos += pad;
  }
  size_t nk = 0;
  while (pos < s.size()) {
    if (nk < names.size() && !s.compare(pos, names[nk].first.size(), names[nk].first)) {
      out.push_back({(u32)pos, (u32)names[nk].first.size(), kindOf(p, names[nk].second, names[nk].first), names[nk].second});
      pos += names[nk++].first.size();
      continue;
    }
    if (!identChar(s[pos])) { pos++; continue; }
    size_t e = pos;
    while (e < s.size() && identChar(s[e])) e++;
    const std::string_view w = std::string_view(s).substr(pos, e - pos);
    if (std::isdigit((u8)w[0])) out.push_back({(u32)pos, (u32)w.size(), AsmToken::Number, strtoull(std::string(w).c_str(), nullptr, 0)});
    else if (registerName(w)) out.push_back({(u32)pos, (u32)w.size(), AsmToken::Register, 0});
    else if (w == "ptr" || w == "byte" || w == "word" || w == "dword" || w == "qword" || w == "xmmword" || w == "ymmword" || w == "zmmword" || w == "tbyte" || w == "fword" || w == "offset") out.push_back({(u32)pos, (u32)w.size(), AsmToken::Directive, 0});
    pos = e;
  }
  if (remarks) addRemarks(p, in.va, s, out);
  return s;
}

// ---------------------------------------------------------------- yerleşim

Listing::Listing(const Program& p) : P(p) {
  for (u32 i = 0; i < p.funcs.size(); i++)
    for (u32 k = 0; k < p.funcs[i].blocks.size() && k < 0xFFFF; k++) sites_.push_back({p.funcs[i].blocks[k].start, p.funcs[i].blocks[k].end, i, k});
  // Ortak kod, başı en yakın fonksiyonun altında gösterilir
  std::sort(sites_.begin(), sites_.end(), [&](const Site& a, const Site& b) {
    if (a.start != b.start) return a.start < b.start;
    auto rank = [&](const Site& s) { return P.funcs[s.func].va <= s.start ? s.start - P.funcs[s.func].va : ~0ull; };
    return rank(a) < rank(b);
  });
  sites_.erase(std::unique(sites_.begin(), sites_.end(), [](const Site& a, const Site& b) { return a.start == b.start; }), sites_.end());
  marks_.reserve(p.xrefs.size() / 2);
  for (auto& x : p.xrefs)
    if (marks_.empty() || marks_.back() != x.to) marks_.push_back(x.to);
  for (auto& i : p.img->imports) marks_.push_back(i.iat);
  for (auto& [a, b] : p.notCode) marks_.push_back(a), marks_.push_back(b);
  std::sort(marks_.begin(), marks_.end());
  marks_.erase(std::unique(marks_.begin(), marks_.end()), marks_.end());

  std::vector<const Section*> secs;
  for (auto& s : p.img->sections) secs.push_back(&s);
  std::stable_sort(secs.begin(), secs.end(), [](auto* a, auto* b) { return a->rva < b->rva; });
  u64 at = p.img->base;
  for (auto* s : secs) {
    const u64 a = std::max(at, p.img->base + s->rva), b = std::min(p.img->end(), p.img->base + s->rva + s->vsize);
    if (a >= b) continue;
    Chunk c;
    c.va = a, c.kind = Chunk::SectionHead, c.head = 3;
    push(c, 0);
    s->exec() ? code(a, b) : data(a, b);
    at = b;
  }
}

void Listing::push(Chunk c, u32 lines) {
  c.line = (u32)total_;
  chunks_.push_back(c);
  total_ += (size_t)c.head + lines;
}

void Listing::code(u64 a, u64 b) {
  auto it = std::lower_bound(sites_.begin(), sites_.end(), a, [](const Site& s, u64 v) { return s.start < v; });
  u64 at = a;
  for (; it != sites_.end() && it->start < b; ++it) {
    if (it->start < at) continue;  // başka bir bloğun içine giren kod
    if (it->start > at) data(at, it->start);
    const Function& f = P.funcs[it->func];
    const Block& bl = f.blocks[it->block];
    Chunk c;
    c.va = it->start, c.bytes = (u32)(it->end - it->start), c.func = (i32)it->func, c.block = (u16)it->block, c.kind = Chunk::Code;
    c.entry = it->start == f.va;
    // Başlık: fonksiyonda boş satır, çizgi, ad, başvurular; blokta (atlanan yerse) etiket
    if (c.entry) c.head = 4;
    else if (std::binary_search(marks_.begin(), marks_.end(), it->start)) c.head = 1;
    push(c, bl.insns);
    at = it->end;
  }
  if (at < b) data(at, b);
}

void Listing::data(u64 a, u64 b) {
  const Image& I = *P.img;
  const int ps = I.ptrSize();
  const bool exec = P.isCode(a);
  while (a < b) {
    const u8* p = I.at(a);
    if (!p) return;
    const auto next = std::upper_bound(marks_.begin(), marks_.end(), a);
    u64 e = next == marks_.end() ? b : std::min(b, *next);
    Chunk c;
    c.va = a;
    c.head = std::binary_search(marks_.begin(), marks_.end(), a) || !P.symbol(a).empty() ? 1 : 0;
    // Metin
    if (const StringItem* s = P.stringAt(a)) {
      c.bytes = (u32)std::min<u64>((u64)s->bytes + (s->wide ? 2 : 1), b - a), c.kind = Chunk::Text;
      push(c, 1);
      a += c.bytes;
      continue;
    }
    if (P.importIndex(a) >= 0 && a + (u64)ps <= b) {
      c.bytes = (u32)ps, c.kind = Chunk::Imp;
      push(c, 1);
      a += (u64)ps;
      continue;
    }
    auto si = std::upper_bound(P.strings.begin(), P.strings.end(), a, [](u64 v, const StringItem& s) { return v < s.va; });
    if (si != P.strings.end()) e = std::min(e, si->va);
    // Kod bölümündeki dolgu
    if (exec) {
      u64 q = a;
      const u8 v = *p;
      if (!v) q = I.skipZeros(a, e);
      else if (v == 0xCC || v == 0x90)
        while (q < e && *I.at(q) == v) q++;
      if (q > a && (q == e || q - a >= 4)) {
        c.bytes = (u32)(q - a), c.kind = Chunk::Align;
        push(c, 1);
        a = q;
        continue;
      }
    }
    // İşaretçi dizisi
    u64 v = 0;
    auto pointer = [&](u64 at) { return !(at & (u64)(ps - 1)) && at + (u64)ps <= e && I.isRelocated(at) && I.readPtr(at, v) && I.contains(v); };
    if (pointer(a)) {
      u64 q = a;
      while (pointer(q) && q - a < 0x100000) q += (u64)ps;
      c.bytes = (u32)(q - a), c.kind = Chunk::Pointers;
      push(c, c.bytes / (u32)ps);
      a = q;
      continue;
    }
    // Sıfırlar
    u64 z = I.skipZeros(a, e);
    if (z - a >= 16 && (z == e || z - a >= 32)) {
      if (z < e) z -= (z - a) % 16;
      c.bytes = (u32)std::min<u64>(z - a, 0x40000000), c.kind = Chunk::Zeros;
      push(c, 1);
      a += c.bytes;
      continue;
    }
    const u64 n = e - a;
    if ((n == 1 || n == 2 || n == 4 || n == 8) && c.head) {
      c.bytes = (u32)n, c.kind = Chunk::Value;
      push(c, 1);
      a = e;
      continue;
    }
    // Ham baytlar: 16'şar. Uzun sıfır dizisine ya da işaretçiye kadar
    u64 q = a;
    for (; q < e && q - a < 0x4000000; q += 16) {
      if (q > a && (pointer(q) || (q + 64 <= e && std::all_of(I.at(q, 64), I.at(q, 64) + 64, [](u8 x) { return !x; })))) break;
    }
    q = std::min(q, e);
    c.bytes = (u32)(q - a), c.kind = Chunk::Bytes;
    push(c, (c.bytes + 15) / 16);
    a = q;
  }
}

// ---------------------------------------------------------------- satırlar

const std::vector<u64>& Listing::insns(size_t k) const {
  if (cached_ != k) {
    insns_.clear();
    const Chunk& c = chunks_[k];
    Insn in;
    for (u64 a = c.va; a < c.va + c.bytes; a = in.next()) {
      insns_.push_back(a);
      if (!P.decode(a, in)) break;
    }
    cached_ = k;
  }
  return insns_;
}

size_t Listing::lineOf(u64 va, bool exact) const {
  auto it = std::upper_bound(chunks_.begin(), chunks_.end(), va, [](u64 v, const Chunk& c) { return v < c.va; });
  if (it == chunks_.begin()) return 0;
  --it;
  // Aynı adreste bölüm başlığı ve asıl parça art arda durur; sonuncusu istenendir
  const Chunk& c = *it;
  if (!exact && va == c.va) return c.line;
  const size_t first = (size_t)c.line + c.head;
  if (va >= c.va + c.bytes) return std::min(first, total_ ? total_ - 1 : 0);
  switch (c.kind) {
    case Chunk::Code: {
      std::lock_guard g(lock_);
      const auto& v = insns((size_t)(it - chunks_.begin()));
      return first + (size_t)(std::upper_bound(v.begin(), v.end(), va) - v.begin()) - 1;
    }
    case Chunk::Pointers: return first + (size_t)(va - c.va) / (size_t)P.img->ptrSize();
    case Chunk::Bytes: return first + (size_t)(va - c.va) / 16;
    default: return first;
  }
}

u64 Listing::addressOf(size_t i) const {
  if (chunks_.empty()) return 0;
  auto it = std::upper_bound(chunks_.begin(), chunks_.end(), (u32)i, [](u32 v, const Chunk& c) { return v < c.line; });
  const Chunk& c = *--it;
  const u32 k = (u32)i - c.line;
  if (k < c.head) return c.va;
  switch (c.kind) {
    case Chunk::Code: {
      std::lock_guard g(lock_);
      const auto& v = insns((size_t)(it - chunks_.begin()));
      return v.empty() ? c.va : v[std::min<size_t>(k - c.head, v.size() - 1)];
    }
    case Chunk::Pointers: return c.va + (u64)(k - c.head) * (u64)P.img->ptrSize();
    case Chunk::Bytes: return c.va + (u64)(k - c.head) * 16;
    default: return c.va;
  }
}

void Listing::head(const Chunk& c, u32 k, ListLine& r) const {
  const Image& I = *P.img;
  auto refs = [&](std::string& s) {
    const auto x = P.xrefsTo(c.va);
    if (x.empty()) return;
    std::string t = "; kullanan: ";
    std::set<int> seen;
    size_t n = 0, all = 0;
    for (auto& q : x) {
      const int f = P.functionContaining(q.from);
      if (f >= 0 && f == c.func && !c.entry) continue;
      if (f >= 0 && !seen.insert(f).second) continue;
      if (++all > 4) continue;
      t += (n++ ? ", " : "") + (f >= 0 ? P.functionName(P.funcs[(size_t)f]) + (q.from == P.funcs[(size_t)f].va ? "" : std::format("+{:X}", q.from - P.funcs[(size_t)f].va)) : P.label(q.from));
    }
    if (!n) return;
    if (all > 4) t += std::format(" ve {} yer daha", all - 4);
    if (!s.empty()) s += "  ";
    r.tokens.push_back({(u32)s.size(), (u32)t.size(), AsmToken::Note, x[0].from});
    s += t;
  };
  if (c.kind == Chunk::SectionHead) {
    const Section* s = I.sectionAt(c.va);
    r.kind = k == 1 ? ListLine::Section : ListLine::Blank;
    if (k == 1 && s) {
      r.text = std::format("; ──────── {}  {:X} - {:X}  {}{}{} ────────", s->name.empty() ? "(adsız)" : s->name, I.base + s->rva, I.base + s->rva + s->vsize, s->read() ? "okunur" : "", s->write() ? ", yazılır" : "", s->exec() ? ", çalıştırılır" : "");
      r.tokens.push_back({0, (u32)r.text.size(), AsmToken::Directive, 0});
    }
    return;
  }
  if (c.entry) {
    const Function& f = P.funcs[(size_t)c.func];
    const std::string n = P.functionName(f);
    if (k == 1) {
      r.kind = ListLine::Title;
      r.text = std::format("; ════════ {} ════════  {} bayt, {} komut{}{}", n, f.bytes, f.insns, f.library ? ", kitaplık" : "", f.noreturn ? ", geri dönmez" : "");
      r.tokens.push_back({0, (u32)r.text.size(), AsmToken::Directive, 0});
    } else if (k == 2) {
      r.kind = ListLine::Info;
      refs(r.text);
    } else if (k == 3) {
      r.kind = ListLine::Name;
      r.text = n + ":";
      r.tokens.push_back({0, (u32)n.size(), AsmToken::Func, c.va});
    }
    return;
  }
  r.kind = ListLine::Name;
  const std::string n = c.kind == Chunk::Text || c.kind == Chunk::Imp ? P.symbol(c.va).empty() ? std::format("{}_{:X}", c.kind == Chunk::Text ? "metin" : "api", c.va) : P.symbol(c.va) : P.label(c.va);
  r.text = n + ":";
  r.tokens.push_back({0, (u32)n.size(), P.isCode(c.va) ? AsmToken::Label : AsmToken::Data, c.va});
  refs(r.text);
}

ListLine Listing::line(size_t i) const {
  ListLine r;
  if (i >= total_ || chunks_.empty()) return r;
  auto it = std::upper_bound(chunks_.begin(), chunks_.end(), (u32)i, [](u32 v, const Chunk& c) { return v < c.line; });
  const Chunk& c = *--it;
  u32 k = (u32)i - c.line;
  r.func = c.func, r.va = c.va;
  if (k < c.head) {
    head(c, k, r);
    return r;
  }
  k -= c.head;
  const Image& I = *P.img;
  auto dir = [&](const char* d) {
    r.tokens.push_back({(u32)r.text.size(), (u32)strlen(d), AsmToken::Directive, 0});
    r.text += d, r.text += ' ';
  };
  r.kind = ListLine::Data;
  switch (c.kind) {
    case Chunk::Code: {
      r.kind = ListLine::Code;
      {
        std::lock_guard g(lock_);
        const auto& v = insns((size_t)(it - chunks_.begin()));
        if (k >= v.size()) return r;
        r.va = v[k];
      }
      Insn in;
      P.decode(r.va, in);
      r.size = in.len;
      r.text = formatTokens(P, in, r.tokens);
      return r;
    }
    case Chunk::Align:
      r.size = c.bytes;
      dir("align");
      r.text += std::format("({} bayt dolgu)", c.bytes);
      break;
    case Chunk::Text: {
      const StringItem* s = P.stringAt(c.va);
      r.size = c.bytes;
      dir(s && s->wide ? "dw" : "db");
      std::string t = s ? (s->wide ? "L\"" : "\"") + cEscape(s->text) + "\"" : "?";
      if (t.size() > 400) {
        size_t q = 396;
        while (q && ((u8)t[q] & 0xC0) == 0x80) q--;
        t = t.substr(0, q) + "...\"";
      }
      r.tokens.push_back({(u32)r.text.size(), (u32)t.size(), AsmToken::String, c.va});
      r.text += t;
      break;
    }
    case Chunk::Imp: {
      const Import* m = P.importAt(c.va);
      r.size = c.bytes;
      dir("extrn");
      const std::string t = m ? m->dll + "!" + demangle(m->name) : "?";
      r.tokens.push_back({(u32)r.text.size(), (u32)t.size(), AsmToken::Import, c.va});
      r.text += t;
      break;
    }
    case Chunk::Pointers: {
      r.va = c.va + (u64)k * (u64)I.ptrSize(), r.size = (u32)I.ptrSize();
      u64 v = 0;
      I.readPtr(r.va, v);
      dir(I.x64 ? "dq" : "dd");
      dir("offset");
      const std::string t = P.label(v);
      r.tokens.push_back({(u32)r.text.size(), (u32)t.size(), kindOf(P, v, t), v});
      r.text += t.empty() ? std::format("0x{:X}", v) : t;
      break;
    }
    case Chunk::Zeros:
      r.size = c.bytes;
      dir("db");
      r.text += std::format("{:#x} dup(0)", c.bytes);
      break;
    case Chunk::Value: {
      r.size = c.bytes;
      u64 v = 0;
      memcpy(&v, I.at(c.va, c.bytes), c.bytes);
      dir(c.bytes == 1 ? "db" : c.bytes == 2 ? "dw" : c.bytes == 4 ? "dd" : "dq");
      const std::string t = v < 10 ? std::to_string(v) : std::format("0x{:X}", v);
      r.tokens.push_back({(u32)r.text.size(), (u32)t.size(), AsmToken::Number, v});
      r.text += t;
      break;
    }
    case Chunk::Bytes: {
      r.va = c.va + (u64)k * 16, r.size = std::min<u32>(16, c.bytes - k * 16);
      dir("db");
      const u8* p = I.at(r.va, r.size);
      const u32 from = (u32)r.text.size();
      std::string chars;
      for (u32 q = 0; q < r.size; q++) r.text += std::format("{:02X} ", p[q]), chars += p[q] >= 0x20 && p[q] < 0x7F ? (char)p[q] : '.';
      r.tokens.push_back({from, (u32)r.text.size() - from, AsmToken::Number, 0});
      r.text.append((size_t)(16 - r.size) * 3 + 1, ' ');
      r.tokens.push_back({(u32)r.text.size(), (u32)chars.size(), AsmToken::String, 0});
      r.text += chars;
      break;
    }
    default: break;
  }
  addRemarks(P, r.va, r.text, r.tokens);
  return r;
}

}  // namespace nester
