// Assembler, çözücünün tersi olarak çalışır: ayrı bir kodlama tablosu yoktur. İlk kullanımda bütün opcode'lar
// çözücüden geçirilip "komut adı -> onu üreten opcode'lar" dizini çıkarılır. Komut yazılınca o adın her kodlaması
// işlenenlerle doldurulup geri çözülür; istenenle birebir aynı çıkanların en kısası alınır.
#include "nester/asm.h"

namespace nester::x86 {
namespace {

std::string low(std::string_view s) {
  std::string r(s);
  for (char& c : r) c = (char)tolower((u8)c);
  return r;
}

std::string stem(const Insn& in) {
  std::string s = fullMnemonic(in);
  for (const char* p : {"lock ", "repne ", "repe ", "rep "})
    if (s.starts_with(p)) s.erase(0, strlen(p));
  return s;
}

// ---------------------------------------------------------------- dizin

struct Enc {
  u8 map = 0;  // 0: tek bayt, 1: 0F, 2: 0F 38, 3: 0F 3A
  u8 op = 0;
  bool p66 = false, w = false, vex = false, wide = false;  // wide: VEX.L
  bool evex = false;  // AVX-512 öneki; vex de doğrudur
  u8 ll = 0;          // EVEX boyu: 0 xmm, 1 ymm, 2 zmm
  u8 rep = 0;
  bool modrm = false, a67 = false;
  i8 ext = -1;      // modrm.reg komutu seçiyorsa
  i16 fixed = -1;   // modrm'nin tamamı komutu seçiyorsa
};

bool hasModrm(int map, u8 op) {
  if (map >= 2) return true;
  if (map == 1) return !(op <= 0x0C && op >= 4) && op != 0x0E && op != 0x0B && !(op >= 0x30 && op <= 0x37) && op != 0x77 && !(op >= 0x80 && op <= 0x8F) && !(op >= 0xA0 && op <= 0xA2) && !(op >= 0xA8 && op <= 0xAA) && !(op >= 0xC8 && op <= 0xCF);
  if (op < 0x40) return (op & 7) < 4;
  return op == 0x62 || op == 0x63 || op == 0x69 || op == 0x6B || (op >= 0x80 && op <= 0x8F) || op == 0xC0 || op == 0xC1 || (op >= 0xC4 && op <= 0xC7) || (op >= 0xD0 && op <= 0xD3) || (op >= 0xD8 && op <= 0xDF) || op == 0xF6 || op == 0xF7 || op == 0xFE || op == 0xFF;
}
// modrm'nin yazmaç biçimi 64 ayrı komuta ayrılıyor
bool fullModrm(int map, u8 op, u8 rep) { return map == 0 ? op >= 0xD8 && op <= 0xDF : map == 1 && (op == 0x01 || op == 0xAE || (op == 0x1E && rep == 0xF3)); }

size_t putHead(u8* b, const Enc& e, bool R, bool X, bool B, int vvvv, bool rex) {
  size_t n = 0;
  if (e.evex) {
    const u8 pp = e.p66 ? 1 : e.rep == 0xF3 ? 2 : e.rep == 0xF2 ? 3 : 0;
    b[n++] = 0x62, b[n++] = (u8)((R ? 0 : 0x80) | (X ? 0 : 0x40) | (B ? 0 : 0x20) | 0x10 | e.map);
    b[n++] = (u8)((e.w ? 0x80 : 0) | (~vvvv & 15) << 3 | 4 | pp), b[n++] = (u8)(e.ll << 5 | 8);
  } else if (e.vex) {
    const u8 pp = e.p66 ? 1 : e.rep == 0xF3 ? 2 : e.rep == 0xF2 ? 3 : 0, last = (u8)((~vvvv & 15) << 3 | (e.wide ? 4 : 0) | pp);
    if (e.map == 1 && !e.w && !X && !B) b[n++] = 0xC5, b[n++] = (u8)((R ? 0 : 0x80) | last);
    else b[n++] = 0xC4, b[n++] = (u8)((R ? 0 : 0x80) | (X ? 0 : 0x40) | (B ? 0 : 0x20) | e.map), b[n++] = (u8)((e.w ? 0x80 : 0) | last);
  } else {
    if (e.p66) b[n++] = 0x66;
    if (e.rep) b[n++] = e.rep;
    if (rex || e.w || R || X || B) b[n++] = (u8)(0x40 | (e.w ? 8 : 0) | (R ? 4 : 0) | (X ? 2 : 0) | (B ? 1 : 0));
    if (e.map) b[n++] = 0x0F;
    if (e.map == 2) b[n++] = 0x38;
    if (e.map == 3) b[n++] = 0x3A;
  }
  b[n++] = e.op;
  return n;
}

using Index = std::unordered_map<std::string, std::vector<Enc>>;

Index buildIndex(bool x64) {
  struct Row {
    std::string name;
    Enc e;
  };
  // Deneme: opcode + modrm + sıfırlar. Metin boşsa komut geçersiz.
  auto probe = [x64](const Enc& e, int modrm, std::string* full) {
    u8 b[32]{};
    size_t n = 0;
    if (e.a67) b[n++] = 0x67;
    n += putHead(b + n, e, false, false, false, 0, false);
    if (modrm >= 0) b[n++] = (u8)modrm;
    Insn in;
    if (!decode(b, 15, 0x1000, x64, in) || in.len < n) return std::string();
    if (full) *full = format(in);
    return stem(in);
  };
  constexpr int kKinds = 10;  // 4 klasik harita + 3 VEX haritası + 3 EVEX haritası
  std::vector<std::vector<Row>> part(kKinds * 256);
  parallelFor(part.size(), [&](size_t slot) {
    Enc e;
    const int k = (int)(slot / 256);
    e.evex = k >= 7, e.vex = k >= 4, e.map = (u8)(e.evex ? k - 6 : e.vex ? k - 3 : k), e.op = (u8)slot;
    if (!e.vex && ((e.map == 0 && (e.op == 0x0F || e.op == 0x62 || e.op == 0xC4 || e.op == 0xC5 || e.op == 0x66 || e.op == 0x67 || e.op == 0xF0 || e.op == 0xF2 || e.op == 0xF3 || (e.op & 0xE7) == 0x26 || e.op == 0x64 || e.op == 0x65 || (x64 && (e.op & 0xF0) == 0x40))) || (e.map == 1 && (e.op == 0x38 || e.op == 0x3A)))) {
      if (!(e.map == 0 && !x64 && (e.op == 0x62 || e.op == 0xC4 || e.op == 0xC5))) return;
    }
    e.modrm = hasModrm(e.map, e.op) && !(e.vex && e.map == 1 && e.op == 0x77);
    std::vector<Row>& out = part[slot];
    std::vector<std::string> seen;  // gereksiz önekli tekrarlar elenir
    for (int pre = 0; pre < (e.vex ? 4 : 6); pre++)
      for (int w = 0; w < (x64 || e.vex ? 2 : 1); w++)
        for (int l = 0; l < (e.evex ? 3 : e.vex ? 2 : 1); l++) {
          e.p66 = pre == 1 || pre >= 4, e.rep = pre == 2 || pre == 4 ? 0xF3 : pre == 3 || pre == 5 ? 0xF2 : 0, e.w = w, e.wide = !e.evex && l, e.ll = (u8)(e.evex ? l : 0);
          std::string sign;
          std::vector<Row> rows;
          auto add = [&](int modrm, i8 ext, i16 fixed) {
            std::string full, n = probe(e, modrm, &full);
            sign += full + "\n";
            if (n.empty()) return;
            Enc q = e;
            q.ext = ext, q.fixed = fixed;
            rows.push_back({std::move(n), q});
          };
          if (!e.modrm) {
            add(-1, -1, -1);
          } else {
            const bool split = !e.vex && fullModrm(e.map, e.op, e.rep);
            for (int form = 0; form < 2; form++) {  // 0: bellek, 1: yazmaç
              if (form && split) {
                for (int m = 0xC0; m < 0x100; m++) add(m, -1, (i16)m);
                continue;
              }
              const size_t a = rows.size();
              for (int r = 0; r < 8; r++) add((form ? 0xC0 : 0) | r << 3, (i8)r, -1);
              // Sekizi de aynı adsa modrm.reg bir işlenendir
              if (rows.size() == a + 8 && std::all_of(rows.begin() + (ptrdiff_t)a, rows.end(), [&](const Row& x) { return x.name == rows[a].name; })) rows.resize(a + 1), rows[a].e.ext = -1;
            }
          }
          if (rows.empty() || std::find(seen.begin(), seen.end(), sign) != seen.end()) continue;
          seen.push_back(sign);
          for (auto& r : rows)
            if (std::none_of(out.begin(), out.end(), [&](const Row& x) { return x.name == r.name && !memcmp(&x.e, &r.e, sizeof(Enc)); })) out.push_back(std::move(r));
        }
  });
  Index ix;
  for (auto& p : part)
    for (auto& r : p) ix[r.name].push_back(r.e);
  // jecxz (64 bitte 67 önekiyle)
  Enc j;
  j.op = 0xE3, j.a67 = true;
  if (const std::string n = probe(j, -1, nullptr); !n.empty()) ix[n].push_back(j);
  return ix;
}

const Index& indexOf(bool x64) {
  static const Index a = buildIndex(false), b = buildIndex(true);
  return x64 ? b : a;
}

const std::unordered_map<std::string_view, std::string_view> kAlias = {
    {"sal", "shl"}, {"retn", "ret"}, {"movabs", "mov"}, {"fwait", "wait"}, {"loopz", "loope"}, {"loopnz", "loopne"}, {"xlatb", "xlat"}, {"icebp", "int1"}, {"fstcw", "fnstcw"}, {"fstsw", "fnstsw"}, {"finit", "fninit"}, {"fclex", "fnclex"}, {"endbr", "endbr64"}};
const std::unordered_map<std::string_view, std::string_view> kCond = {{"z", "e"}, {"nz", "ne"}, {"c", "b"}, {"nae", "b"}, {"nc", "ae"}, {"nb", "ae"}, {"na", "be"}, {"nbe", "a"}, {"nge", "l"}, {"nl", "ge"}, {"ng", "le"}, {"nle", "g"}, {"pe", "p"}, {"po", "np"}};

// ---------------------------------------------------------------- yazılanı okuma

struct Want {
  std::string name;
  bool lock = false, rep = false, repne = false;
  std::vector<Operand> op;
  u8 adsz = 0;           // köşeli parantezdeki yazmaçların boyu
  bool ripDisp = false;  // [rip+N]: hedef değil uzaklık verilmiş
  bool shortJump = false, nearJump = false;
};

struct Parser {
  std::string_view s;
  bool x64;
  const AsmOptions& o;
  std::string& err;
  size_t i = 0;
  bool inside = false;  // köşeli parantezin içi

  bool fail(std::string m) {
    if (err.empty()) err = std::move(m);
    return false;
  }
  void skip() {
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) i++;
  }
  bool eat(char c) {
    skip();
    if (i >= s.size() || s[i] != c) return false;
    i++;
    return true;
  }
  static bool isWord(char c) { return std::isalnum((u8)c) || c == '_' || c == '?' || c == '@' || c == '$' || c == '.' || (u8)c >= 0x80; }
  std::string_view word() {
    skip();
    const size_t a = i;
    while (i < s.size()) {
      if (isWord(s[i])) i++;
      else if (s[i] == ':' && i + 1 < s.size() && s[i + 1] == ':') i += 2;  // C++ adları
      else if (s[i] == '~' && i > a && s[i - 1] == ':') i++;
      else break;
    }
    return s.substr(a, i - a);
  }
  std::string_view peekWord() {
    const size_t k = i;
    const auto w = word();
    i = k;
    return w;
  }

  static bool regOf(const std::string& n, Reg& r, int& size) {
    static const std::unordered_map<std::string, std::pair<Reg, int>> m = [] {
      std::unordered_map<std::string, std::pair<Reg, int>> t;
      for (int k = 0; k < 16; k++) {
        for (int z : {1, 2, 4, 8}) t[regName({RC::Gpr, (u8)k}, z)] = {{RC::Gpr, (u8)k}, z};
        for (int c = 0; c < 2; c++) t[std::format("{}{}", c ? "dr" : "cr", k)] = {{c ? RC::Dr : RC::Cr, (u8)k}, 8};
        t[std::format("xmm{}", k)] = {{RC::Xmm, (u8)k}, 16}, t[std::format("ymm{}", k)] = {{RC::Ymm, (u8)k}, 32};
      }
      for (int k = 0; k < 8; k++) t[std::format("mm{}", k)] = {{RC::Mmx, (u8)k}, 8}, t[std::format("k{}", k)] = {{RC::K, (u8)k}, 8};
      for (int k = 0; k < 4; k++) t[regName({RC::GprHi, (u8)k}, 1)] = {{RC::GprHi, (u8)k}, 1};
      for (int k = 0; k < 6; k++) t[regName({RC::Seg, (u8)k}, 2)] = {{RC::Seg, (u8)k}, 2};
      t["rip"] = {{RC::Rip, 0}, 8}, t["st"] = {{RC::X87, 0}, 10};
      return t;
    }();
    auto it = m.find(n);
    if (it == m.end()) return false;
    r = it->second.first, size = it->second.second;
    return true;
  }

  // Sayı: 10, 0x1F, 1Fh, 0b101. Harf içeren ve rakamla başlayan çıplak yazım onaltılı sayılır (140001A00).
  static bool number(std::string_view w, u64& v) {
    if (w.empty() || !std::isdigit((u8)w[0])) return false;
    std::string t = low(w);
    int base = 10;
    if (t.starts_with("0x")) t.erase(0, 2), base = 16;
    else if (t.size() > 1 && t.back() == 'h') t.pop_back(), base = 16;
    else if (t.starts_with("0b") && t.find_first_not_of("01", 2) == t.npos) t.erase(0, 2), base = 2;
    else if (t.find_first_not_of("0123456789") != t.npos) base = 16;
    if (t.empty() || t.size() > (base == 2 ? 64u : 20u)) return false;
    char* e = nullptr;
    errno = 0;
    v = strtoull(t.c_str(), &e, base);
    return *e == 0 && errno == 0;
  }

  // Sayı ya da ad. address: atlama hedefi; "140001000" gibi rakamlar adres olarak da denenir.
  bool value(std::string_view w, bool address, u64& v) {
    if (address && !w.empty() && std::isdigit((u8)w[0]) && low(w).find_first_of("xh") == std::string::npos && o.symbol && o.symbol(std::string(w), false, v)) return true;
    if (number(w, v)) return true;
    if (o.symbol && o.symbol(std::string(w), inside, v)) return true;
    return fail(w.empty() ? "Eksik ya da anlaşılmayan işlenen" : std::format("'{}' ne bir yazmaç, ne bir sayı, ne de bilinen bir ad", w));
  }
  bool literal(u64& v) {  // 'ab' -> 0x6261
    skip();
    if (i >= s.size() || s[i] != '\'') return false;
    const size_t e = s.find('\'', i + 1);
    if (e == s.npos || e - i - 1 > 8 || e == i + 1) return false;
    v = 0;
    for (size_t k = e - 1; k > i; k--) v = v << 8 | (u8)s[k];
    i = e + 1;
    return true;
  }

  bool memory(Want& w, Operand& m) {
    m.type = OT::Mem, inside = true;
    bool neg = false, symbolic = false;
    u64 sum = 0;
    auto addReg = [&](Reg r, int size, u8 scale) {
      if (r.cls == RC::Rip) {
        if (m.base || m.index) return fail("rip başka yazmaçla toplanamaz");
        m.base = r, m.ripRel = true, w.ripDisp = true;
        return true;
      }
      const bool vec = r.cls == RC::Xmm || r.cls == RC::Ymm;
      if ((r.cls != RC::Gpr && !vec) || (!vec && size < 4)) return fail("Bu yazmaç adres olarak kullanılamaz");
      if (!vec) {
        if (w.adsz && w.adsz != size) return fail("Adresteki yazmaçların boyu farklı");
        w.adsz = (u8)size;
      }
      if (neg) return fail("Adresten yazmaç çıkarılamaz");
      if (!m.base && scale == 1 && !vec) return m.base = r, true;
      if (m.index) return fail("Adreste en çok iki yazmaç olabilir");
      m.index = r, m.scale = scale;
      return true;
    };
    do {
      skip();
      if (s.substr(i).starts_with("-")) i++, neg = !neg;
      u64 v = 0;
      if (literal(v)) {
        sum += neg ? 0 - v : v;
      } else {
        const std::string_view t = word();
        const std::string l = low(t);
        if (l == "rel" || l == "offset") {
          neg = false;
          continue;
        }
        Reg r;
        int size = 0;
        if (regOf(l, r, size)) {
          if (r.cls == RC::Seg && eat(':')) {
            m.seg = r.idx;
            continue;
          }
          u8 scale = 1;
          if (eat('*')) {
            u64 k = 0;
            if (!number(word(), k) || (k != 1 && k != 2 && k != 4 && k != 8)) return fail("Çarpan 1, 2, 4 ya da 8 olabilir");
            scale = (u8)k;
          }
          if (!addReg(r, size, scale)) return false;
        } else {
          u64 k = 0;
          if (!value(t, false, k)) return false;
          if (eat('*')) {
            const std::string n = low(word());
            if (regOf(n, r, size)) {
              if (k != 1 && k != 2 && k != 4 && k != 8) return fail("Çarpan 1, 2, 4 ya da 8 olabilir");
              if (!addReg(r, size, (u8)k)) return false;
              k = 0;
            } else {
              u64 q = 0;
              if (!number(n, q)) return fail("Çarpan anlaşılamadı");
              k *= q;
            }
          }
          if (!t.empty() && !std::isdigit((u8)t[0])) symbolic = true;
          sum += neg ? 0 - k : k;
        }
      }
      neg = false;
      skip();
      if (eat('+')) continue;
      if (i < s.size() && s[i] == '-') { neg = false; continue; }
      break;
    } while (true);
    if (!eat(']')) return fail("']' eksik");
    inside = false;
    m.disp = (i64)sum;
    if (m.ripRel && symbolic) w.ripDisp = false;  // [rip+ad]: ad hedefin kendisidir
    if (!m.base && !m.index) m.imm = x64 ? (i64)sum : (i64)(u32)sum;
    if (m.ripRel && !w.ripDisp) m.imm = (i64)sum, m.disp = 0;
    return true;
  }

  bool operand(Want& w) {
    Operand r;
    static const std::unordered_map<std::string_view, int> sizes = {{"byte", 1}, {"word", 2}, {"dword", 4}, {"fword", 6}, {"qword", 8}, {"mmword", 8}, {"tbyte", 10}, {"xmmword", 16}, {"oword", 16}, {"ymmword", 32}};
    const bool branch = w.name[0] == 'j' || w.name == "call" || w.name.starts_with("loop");
    bool offset = false;
    for (;;) {
      const std::string l = low(peekWord());
      if (l == "ptr") { word(); continue; }
      if (l == "short") { word(), w.shortJump = true; continue; }
      if (l == "near") { word(), w.nearJump = true; continue; }
      if (l == "offset") { word(), offset = true; continue; }
      auto z = sizes.find(l);
      if (z == sizes.end()) break;
      word(), r.size = (u16)z->second;
    }
    if (eat('[')) {
      const u8 seg = r.seg;
      if (!memory(w, r)) return false;
      if (r.seg == SegNone) r.seg = seg;
      w.op.push_back(r);
      return true;
    }
    u64 v = 0;
    skip();
    bool neg = false;
    while (i < s.size() && (s[i] == '-' || s[i] == '+')) neg ^= s[i] == '-', i++, skip();
    if (!literal(v)) {
      const std::string_view t = word();
      const std::string l = low(t);
      Reg g;
      int size = 0;
      if (!neg && !offset && regOf(l, g, size) && g.cls != RC::Rip) {
        if (g.cls == RC::X87 && eat('(')) {
          u64 k = 0;
          if (!number(word(), k) || k > 7 || !eat(')')) return fail("st(0) - st(7) bekleniyordu");
          g.idx = (u8)k;
        }
        if (g.cls == RC::Seg && eat(':')) {
          if (!eat('[')) return fail("'[' bekleniyordu");
          if (!memory(w, r)) return false;
          r.seg = g.idx;
          w.op.push_back(r);
          return true;
        }
        if (!x64 && g.cls == RC::Gpr && (size == 8 || g.idx > 7 || (size == 1 && g.idx > 3))) return fail(std::format("{} 32 bit kodda yok", t));
        r.type = OT::Reg, r.reg = g, r.size = (u16)size;
        w.op.push_back(r);
        return true;
      }
      if (!value(t, branch, v)) return false;
    }
    if (neg) v = 0 - v;
    // ad+4, 0x10-8
    for (;;) {
      skip();
      if (i >= s.size() || (s[i] != '+' && s[i] != '-')) break;
      const bool minus = s[i++] == '-';
      u64 q = 0;
      if (!value(word(), false, q)) return false;
      v += minus ? 0 - q : q;
    }
    if (r.size && !branch) return fail("Boyut yalnızca bellek işleneninde kullanılır");
    r.type = branch ? OT::Rel : OT::Imm;
    r.size = 0, r.imm = (i64)v;
    w.op.push_back(r);
    return true;
  }

  bool line(Want& w) {
    for (;;) {
      const std::string l = low(word());
      if (l.empty()) return fail("Komut yazılmamış");
      if (l == "lock") { w.lock = true; continue; }
      if (l == "rep" || l == "repe" || l == "repz") { w.rep = true; continue; }
      if (l == "repne" || l == "repnz") { w.repne = true; continue; }
      w.name = l;
      break;
    }
    if (auto a = kAlias.find(w.name); a != kAlias.end()) w.name = a->second;
    for (const char* p : {"j", "set", "cmov"})
      if (w.name.starts_with(p))
        if (auto c = kCond.find(std::string_view(w.name).substr(strlen(p))); c != kCond.end()) w.name = std::string(p) + std::string(c->second);
    skip();
    while (i < s.size()) {
      if (!operand(w)) return false;
      if (w.op.size() > 5) return fail("Çok fazla işlenen");
      skip();
      if (i >= s.size()) break;
      if (!eat(',')) return fail(std::format("Burası anlaşılamadı: {}", s.substr(i)));
      skip();
      if (i >= s.size()) return fail("Virgülden sonra işlenen bekleniyordu");
    }
    if (w.name == "int" && w.op.size() == 1 && w.op[0].isImm() && w.op[0].imm == 3) w.name = "int3", w.op.clear();
    return true;
  }
};

// ---------------------------------------------------------------- kodlama

struct Maker {
  const Want& w;
  u64 va;
  bool x64;
  std::vector<u8> best;
  std::vector<u16> memSizes;   // boyutu yazılmamış bellek işleneni için uyan boyutlar
  bool tooFar = false, noFit = false;

  static bool sameReg(const Operand& a, const Operand& b) {
    if (!a.isReg() || !b.isReg() || !(a.reg == b.reg)) return false;
    return a.reg.cls != RC::Gpr || a.size == b.size;
  }
  bool sameMem(const Insn& in, const Operand& have, const Operand& want) {
    if (!have.isMem() || have.seg != want.seg) return false;
    if (want.size && in.mn != I_lea && have.size && have.size != want.size) return false;
    if (want.base.cls == RC::Rip || (!want.base && !want.index)) {
      if (!have.absMem()) return false;
      if (w.ripDisp) return have.ripRel && have.disp == want.disp;
      return have.imm == want.imm;
    }
    if (have.ripRel || have.disp != (i64)(i32)want.disp) return false;
    if (have.base == want.base && have.index == want.index && have.scale == (want.index ? want.scale : 1)) return true;
    // [rax*1+rcx] ile [rcx+rax] aynıdır
    return want.index && want.scale == 1 && have.scale == 1 && have.base == want.index && have.index == want.base;
  }
  static bool sameImm(const Operand& have, u64 want) {
    const int n = have.size ? std::min<int>(have.size, 8) : 8;
    const u64 m = maskOf(n);
    if (((u64)have.imm & m) != (want & m)) return false;
    return want <= m || (u64)signExt(want & m, n) == want;
  }

  bool same(const Insn& in) {
    if (stem(in) != w.name || in.lock != w.lock) return false;
    const bool text = in.mn == I_movs || in.mn == I_stos || in.mn == I_lods || in.mn == I_scas || in.mn == I_cmps || in.mn == I_ins || in.mn == I_outs;
    if (w.op.empty() && (text || in.mn == I_xlat)) return in.rep == w.rep && in.repne == w.repne;
    if (text && (in.rep != w.rep || in.repne != w.repne)) return false;
    if (in.nops != w.op.size()) return false;
    for (size_t k = 0; k < w.op.size(); k++) {
      const Operand &h = in.op[k], &q = w.op[k];
      if (q.isReg() ? !sameReg(h, q) : q.isMem() ? !sameMem(in, h, q) : q.type == OT::Rel ? !(h.type == OT::Rel && h.imm == (x64 ? q.imm : (i64)(u32)q.imm)) : !(h.isImm() && sameImm(h, (u64)q.imm))) return false;
    }
    return true;
  }

  // Kodlamayı verilen yerleşimle kurar. -1: o alan kullanılmıyor.
  void attempt(const Enc& e, int rm, int reg, int vv, int is4, int lowReg, bool absolute) {
    bool R = false, X = false, B = false, rex = false, high = false;
    auto field = [&](const Operand& q, bool& ext) {
      if (q.reg.cls == RC::GprHi) return high = true, q.reg.idx + 4;
      if (q.reg.cls == RC::Gpr && q.size == 1 && q.reg.idx >= 4 && q.reg.idx < 8) rex = true;
      ext = q.reg.idx >= 8;
      return q.reg.idx & 7;
    };
    int modrm = -1, sib = -1, dispN = 0;
    i64 disp = 0;
    bool rip = false, a67 = e.a67;
    u8 seg = SegNone;
    Enc q = e;
    if (e.fixed >= 0) {
      modrm = e.fixed;
    } else if (e.modrm) {
      int r = e.ext >= 0 ? e.ext : 0;
      if (reg >= 0) r = field(w.op[(size_t)reg], R);
      if (rm >= 0 && w.op[(size_t)rm].isMem()) {
        const Operand& m = w.op[(size_t)rm];
        seg = m.seg;
        if (m.base.cls == RC::Rip || (x64 && !m.base && !m.index && !absolute)) {
          if (!x64) return;
          modrm = r << 3 | 5, dispN = 4, rip = true;
        } else if (!m.base && !m.index) {
          if (x64 && m.imm != (i64)(i32)m.imm) return void(noFit = true);
          disp = m.imm, dispN = 4;
          if (x64) modrm = r << 3 | 4, sib = 0x25;
          else modrm = r << 3 | 5;
        } else {
          Reg base = m.base, index = m.index;
          u8 scale = m.scale;
          if (index.cls == RC::Gpr && index.idx == RSP) {
            if (scale != 1 || !base || base.idx == RSP) return;
            std::swap(base, index);
          }
          if (x64 ? w.adsz == 4 : w.adsz == 8) {
            if (!x64) return;
            a67 = true;
          }
          if (m.disp != (i64)(i32)m.disp && !((w.adsz == 4 || !x64) && (u64)m.disp <= 0xFFFFFFFF)) return void(noFit = true);
          disp = (i32)m.disp;
          int mod = 0;
          if (!base) dispN = 4;
          else if (!disp && (base.idx & 7) != 5) mod = 0;
          else if (disp == (i64)(i8)disp) mod = 1, dispN = 1;
          else mod = 2, dispN = 4;
          B = base && base.idx >= 8;
          if (index || !base || (base.idx & 7) == 4) {
            const int sc = scale == 8 ? 3 : scale == 4 ? 2 : scale == 2 ? 1 : 0;
            X = index && index.idx >= 8;
            modrm = mod << 6 | r << 3 | 4, sib = sc << 6 | (index ? index.idx & 7 : 4) << 3 | (base ? base.idx & 7 : 5);
          } else {
            modrm = mod << 6 | r << 3 | (base.idx & 7);
          }
        }
      } else {
        modrm = 0xC0 | r << 3;
        if (rm >= 0) modrm |= field(w.op[(size_t)rm], B);
      }
    } else if (lowReg >= 0) {
      const int n = field(w.op[(size_t)lowReg], B);
      if ((e.op & 7) != n) return;
    }
    if (high && (rex || R || X || B || e.w)) return;
    if (!x64 && (R || X || B) && !e.vex) return;

    u8 b[48]{};
    size_t n = 0;
    if (w.lock) b[n++] = 0xF0;
    if (a67) b[n++] = 0x67;
    if (seg != SegNone) b[n++] = "\x26\x2E\x36\x3E\x64\x65"[seg];
    const bool text = w.rep || w.repne;
    if (text) {
      if (e.rep || e.vex) return;
      q.rep = w.rep ? 0xF3 : 0xF2;
    }
    n += putHead(b + n, q, R, X, B, vv >= 0 ? w.op[(size_t)vv].reg.idx : 0, rex);
    if (modrm >= 0) b[n++] = (u8)modrm;
    if (sib >= 0) b[n++] = (u8)sib;
    const size_t dispAt = n;
    for (int k = 0; k < dispN; k++) b[n++] = (u8)((u64)disp >> (k * 8));
    // Kuyruk: anlık değer, dal uzaklığı ya da mutlak adres. Kaç bayt okunacağını çözücü söyler.
    u64 tail = 0;
    int rel = -1, imms = 0;
    for (size_t k = 0; k < w.op.size(); k++) {
      if (w.op[k].isImm()) {
        if (e.op == 0xC8 && !e.map && imms) tail = (tail & 0xFFFF) | ((u64)w.op[k].imm & 0xFF) << 16;
        else if (!imms) tail = (u64)w.op[k].imm;
        imms++;
      }
      if (w.op[k].type == OT::Rel) rel = (int)k;
      if (!e.map && !e.vex && e.op >= 0xA0 && e.op <= 0xA3 && w.op[k].isMem()) {
        if (w.op[k].base || w.op[k].index) return;
        tail = (u64)w.op[k].imm;
        if (w.op[k].seg != SegNone) {
          if (n + 1 >= sizeof b) return;
          memmove(b + 1, b, n), b[0] = (u8) "\x26\x2E\x36\x3E\x64\x65"[w.op[k].seg], n++;
        }
      }
    }
    if (is4 >= 0) tail = (tail & 15) | (u64)w.op[(size_t)is4].reg.idx << 4;
    memcpy(b + n, &tail, 8);
    Insn in;
    if (!decode(b, 15, va, x64, in) || in.len < n) return;
    if (rip || rel >= 0) {
      const u64 next = va + in.len;
      if (rip) {
        const i64 d = w.ripDisp ? w.op[(size_t)rm].disp : (i64)((u64)w.op[(size_t)rm].imm - next);
        if (d != (i64)(i32)d) return void(tooFar = true);
        for (int k = 0; k < 4; k++) b[dispAt + (size_t)k] = (u8)((u64)d >> (k * 8));
      }
      if (rel >= 0) {
        const size_t z = in.len - n;
        if (z != 1 && z != 2 && z != 4) return;
        if ((w.shortJump && z != 1) || (w.nearJump && z == 1) || (z == 2 && x64)) return;
        i64 d = (i64)((u64)w.op[(size_t)rel].imm - next);
        if (!x64) d = (i64)(i32)d;
        if (z == 1 ? d != (i64)(i8)d : z == 4 ? d != (i64)(i32)d : true) return void(tooFar = true);
        for (size_t k = 0; k < z; k++) b[n + k] = (u8)((u64)d >> (k * 8));
      }
      if (!decode(b, 15, va, x64, in)) return;
    }
    if (!same(in)) return;
    for (size_t k = 0; k < w.op.size(); k++)
      if (w.op[k].isMem() && !w.op[k].size && in.mn != I_lea && in.op[k].size && std::find(memSizes.begin(), memSizes.end(), in.op[k].size) == memSizes.end()) {
        // Kendiliğinden seçilen boyut: 66 öneki isteyen 16 bitlik biçim, başka seçenek varken sayılmaz
        if (!(e.p66 && (in.mn == I_push || in.mn == I_pop || in.mn == I_call || in.mn == I_jmp))) memSizes.push_back(in.op[k].size);
        else return;
      }
    if (best.empty() || in.len < best.size()) best.assign(b, b + in.len);
  }

  void run(const std::vector<Enc>& list) {
    const int n = (int)w.op.size();
    std::vector<int> regs{-1}, places{-1};
    int mem = -1;
    for (int k = 0; k < n; k++) {
      if (w.op[(size_t)k].isReg()) regs.push_back(k), places.push_back(k);
      if (w.op[(size_t)k].isMem()) mem = k, places.push_back(k);
    }
    for (const Enc& e : list) {
      if (e.fixed >= 0) {
        attempt(e, -1, -1, -1, -1, -1, false);
      } else if (!e.modrm) {
        for (int r : regs) attempt(e, -1, -1, -1, -1, r, false);
      } else {
        for (int rm : places) {
          if (mem >= 0 && rm != mem) continue;  // bellek işleneni yalnızca r/m alanına girer
          for (int r : regs) {
            if (r >= 0 && (r == rm || e.ext >= 0)) continue;
            if (!e.vex) {
              attempt(e, rm, r, -1, -1, -1, false);
              if (rm == mem && mem >= 0) attempt(e, rm, r, -1, -1, -1, true);
              continue;
            }
            for (int v : regs) {
              if (v >= 0 && (v == rm || v == r)) continue;
              for (int q : regs) {
                if (q >= 0 && (q == rm || q == r || q == v)) continue;
                attempt(e, rm, r, v, q, -1, false);
              }
            }
          }
        }
      }
    }
  }
};

bool data(std::string_view s, int size, std::vector<u8>& out, std::string& err, const AsmOptions& o) {
  Parser p{s, true, o, err};
  do {
    p.skip();
    if (p.i < s.size() && (s[p.i] == '\'' || s[p.i] == '"')) {
      const size_t e = s.find(s[p.i], p.i + 1);
      if (e == s.npos) return p.fail("Tırnak kapanmamış");
      for (size_t k = p.i + 1; k < e; k++) {
        out.push_back((u8)s[k]);
        for (int z = 1; z < size; z++) out.push_back(0);
      }
      p.i = e + 1;
      continue;
    }
    const bool neg = p.eat('-');
    u64 v = 0;
    if (!p.value(p.word(), false, v)) return false;
    if (neg) v = 0 - v;
    if (v > maskOf(size) && (u64)signExt(v & maskOf(size), size) != v) return p.fail("Sayı bu boyuta sığmıyor");
    for (int z = 0; z < size; z++) out.push_back((u8)(v >> (z * 8)));
  } while (p.eat(','));
  p.skip();
  return p.i >= s.size() || p.fail(std::format("Burası anlaşılamadı: {}", s.substr(p.i)));
}

bool one(std::string_view text, u64 va, bool x64, std::vector<u8>& out, std::string& err, const AsmOptions& o) {
  Parser p{text, x64, o, err};
  const std::string first = low(p.peekWord());
  if (first == "db" || first == "dw" || first == "dd" || first == "dq") return p.word(), data(text.substr(p.i), first == "db" ? 1 : first == "dw" ? 2 : first == "dd" ? 4 : 8, out, err, o);
  Want w;
  if (!p.line(w)) return false;
  const Index& ix = indexOf(x64);
  auto it = ix.find(w.name);
  if (it == ix.end()) return p.fail(std::format("Bilinmeyen komut: {}", w.name));
  if (w.name == "nop" && w.op.empty() && !w.rep) return out.push_back(0x90), true;
  if ((w.rep || w.repne) && w.op.empty() && (w.name == "ret" || w.name == "retf")) return out.push_back(w.rep ? 0xF3 : 0xF2), out.push_back(w.name == "ret" ? 0xC3 : 0xCB), true;
  Maker m{w, va, x64};
  m.run(it->second);
  if (m.best.empty()) {
    if (m.tooFar) return p.fail(w.shortJump ? "Hedef kısa atlama için çok uzak" : "Hedef bu komut için çok uzak");
    if (m.noFit) return p.fail("Adres 32 bite sığmıyor");
    if (w.op.empty()) return p.fail(std::format("'{}' işlenen ister", w.name));
    return p.fail(std::format("'{}' bu işlenenlerle kullanılamaz", w.name));
  }
  if (m.memSizes.size() > 1) return p.fail("Bellek boyutu belirsiz: başına 'byte ptr', 'dword ptr' gibi bir boyut yaz");
  out.insert(out.end(), m.best.begin(), m.best.end());
  return true;
}
}  // namespace

bool assemble(std::string_view text, u64 va, bool x64, std::vector<u8>& out, std::string& err, const AsmOptions& o) {
  out.clear(), err.clear();
  size_t i = 0;
  bool any = false;
  while (i <= text.size()) {
    // ';' tırnak içinde ayraç sayılmaz
    size_t j = i;
    for (char q = 0; j < text.size(); j++) {
      const char c = text[j];
      if (q ? c == q : c == '\'' || c == '"') q = q ? 0 : c;
      else if (!q && (c == ';' || c == '\n')) break;
    }
    std::string_view l = text.substr(i, j - i);
    while (!l.empty() && (u8)l.back() <= ' ') l.remove_suffix(1);
    while (!l.empty() && (u8)l.front() <= ' ') l.remove_prefix(1);
    if (!l.empty()) {
      any = true;
      if (!one(l, va + out.size(), x64, out, err, o)) return out.clear(), false;
    }
    i = j + 1;
  }
  if (!any) err = "Komut yazılmamış";
  return any;
}

std::vector<u8> nops(size_t n) {
  // Intel'in önerdiği çok baytlı boş komutlar
  static const std::vector<u8> k[10] = {{}, {0x90}, {0x66, 0x90}, {0x0F, 0x1F, 0x00}, {0x0F, 0x1F, 0x40, 0x00}, {0x0F, 0x1F, 0x44, 0x00, 0x00}, {0x66, 0x0F, 0x1F, 0x44, 0x00, 0x00}, {0x0F, 0x1F, 0x80, 0, 0, 0, 0}, {0x0F, 0x1F, 0x84, 0x00, 0, 0, 0, 0}, {0x66, 0x0F, 0x1F, 0x84, 0x00, 0, 0, 0, 0}};
  std::vector<u8> r;
  while (n) {
    const auto& p = k[std::min<size_t>(n, 9)];
    r.insert(r.end(), p.begin(), p.end()), n -= p.size();
  }
  return r;
}

}  // namespace nester::x86
