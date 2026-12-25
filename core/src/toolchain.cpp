// Go tablolarının yerleşimi Ghidra'nın ghidra.app.util.bin.format.golang paketine bakılarak yazıldı (Apache 2.0).
// Sürümler arasında yeri değişen alanlar sabit uzaklıkla değil, tutarlılıklarıyla bulunur.
#include "nester/toolchain.h"
#include "nester/api.h"

#include "limit.h"

#include <sstream>

namespace nester {

bool readableText(const u8* p, size_t n) {
  for (size_t i = 0; i < n;) {
    const u8 c = p[i];
    if (c < 0x80) {
      if (c < 0x20 && c != '\n' && c != '\t' && c != '\r' && c != 0x1B) return false;
      if (c == 0x7F) return false;
      i++;
      continue;
    }
    const size_t k = c >= 0xC2 && c <= 0xDF ? 1 : (c & 0xF0) == 0xE0 ? 2 : c >= 0xF0 && c <= 0xF4 ? 3 : 0;
    if (!k || i + k >= n) return false;
    for (size_t q = 1; q <= k; q++)
      if ((p[i + q] & 0xC0) != 0x80) return false;
    if (c == 0xE0 && p[i + 1] < 0xA0) return false;
    i += k + 1;
  }
  return true;
}

namespace {

class Reader {
 public:
  Reader(const Image& i, BuildInfo& b) : I(i), B(b), ps((size_t)i.ptrSize()), left_(i) {}

  void run() {
    if (I.kind == Image::Pe) coff();
    else objects();
    if (!goTables()) rust();
    gcc();
    std::stable_sort(B.symbols.begin(), B.symbols.end(), [](auto& a, auto& b) { return a.va < b.va; });
    // Aynı adreste birkaç ad: boyu ya da kaynağı bilinen, sonra kısa olan
    std::vector<BuildInfo::Symbol> one;
    for (auto& s : B.symbols) {
      if (one.empty() || one.back().va != s.va) { one.push_back(std::move(s)); continue; }
      auto rank = [](const BuildInfo::Symbol& x) { return std::tuple(x.func, !x.file.empty(), x.name.find('$') == x.name.npos, -(i64)x.name.size()); };
      if (rank(s) > rank(one.back())) one.back() = std::move(s);
    }
    B.symbols = std::move(one);
    std::sort(B.goTypes.begin(), B.goTypes.end(), [](auto& a, auto& b) { return a.va < b.va; });
    std::sort(B.places.begin(), B.places.end(), [](auto& a, auto& b) { return a.va < b.va; });
  }

 private:
  const Image& I;
  BuildInfo& B;
  const size_t ps;
  ReadLimit left_;

  u64 word(u64 va) const {
    u64 v = 0;
    I.readPtr(va, v);
    return v;
  }
  template <class T>
  T get(u64 va) const {
    T v{};
    I.read(va, v);
    return v;
  }
  bool varint(u64& at, u32& v) const {
    v = 0;
    for (int sh = 0; sh < 35; sh += 7) {
      u8 b = 0;
      if (!I.read(at++, b)) return false;
      v |= (u32)(b & 0x7F) << sh;
      if (!(b & 0x80)) return true;
    }
    return false;
  }

  // Nesne dosyası ve kitaplık: semboller açılırken okundu
  void objects() {
    for (auto& s : I.symbols) {
      BuildInfo::Symbol y;
      y.va = I.base + s.rva, y.func = s.func, y.name = demangle(s.name);
      if (y.name.find("::`vftable'") != y.name.npos || y.name.find("::`vbtable'") != y.name.npos) continue;
      if (s.func && I.members.size() > 1) y.file = I.members[s.member];
      // Şablonlar ve satır içi kitaplık kodu her nesneye ayrıca konur
      y.library = s.func && !s.own && (y.name.starts_with("std::") || y.name.starts_with("__") || y.name.starts_with("_vfprintf") || y.name.starts_with("`") || y.name.starts_with("operator") || (y.name.find(':') == y.name.npos && findApi(y.name)));
      B.symbols.push_back(std::move(y));
    }
  }

  // ---------------------------------------------------------------- COFF sembolleri (MinGW, silinmemişse)
  void coff() {
    const std::vector<u8>& f = I.file;
    u32 pe = 0;
    auto rd = [&](size_t at, auto& v) { return at + sizeof v <= f.size() ? (std::memcpy(&v, f.data() + at, sizeof v), true) : false; };
    u32 tab = 0, n = 0;
    if (!rd(0x3C, pe) || !rd((size_t)pe + 12, tab) || !rd((size_t)pe + 16, n) || !tab || !n || (u64)tab + (u64)n * 18 > f.size()) return;
    const size_t strings = (size_t)tab + (size_t)n * 18;
    ReadLimit room(I, 2, 1u << 20);  // her adın çözülmesi de zaman alır
    std::string file;
    for (u32 i = 0; i < n; i++) {
      const u8* e = f.data() + tab + (size_t)i * 18;
      u32 lo = 0, off = 0, value = 0;
      i16 sec = 0;
      u16 type = 0;
      std::memcpy(&lo, e, 4), std::memcpy(&off, e + 4, 4), std::memcpy(&value, e + 8, 4), std::memcpy(&sec, e + 12, 2), std::memcpy(&type, e + 14, 2);
      const u8 cls = e[16], aux = e[17];
      const u32 next = i + aux;
      std::string name;
      if (lo) name.assign((const char*)e, strnlen((const char*)e, 8));
      else if (strings + off < f.size()) name.assign((const char*)f.data() + strings + off, strnlen((const char*)f.data() + strings + off, std::min<size_t>(f.size() - strings - off, 8000)));
      if (!room.take(name.size())) break;
      if (cls == 103 && aux && next < n) file.assign((const char*)e + 18, strnlen((const char*)e + 18, (size_t)aux * 18));
      i = next;
      if ((cls != 2 && cls != 3) || sec < 1 || (size_t)sec > I.sections.size() || name.empty()) continue;
      if (name[0] == '.' || name.starts_with("$") || (cls == 3 && aux)) continue;  // bölüm adları, yerel etiketler
      const Section& s = I.sections[(size_t)sec - 1];
      const u64 va = I.base + s.rva + value;
      if (!I.contains(va)) continue;
      BuildInfo::Symbol y;
      y.va = va, y.func = s.exec() && (type >> 4 == 2 || cls == 2 || name.starts_with("_Z") || name.starts_with("__Z"));
      if (s.exec() && !y.func) continue;
      // 32 bitte C adlarının başında bir alt çizgi vardır
      const std::string plain = demangle(name);
      y.name = plain == name && !I.x64 && name.size() > 1 && name[0] == '_' ? name.substr(1) : plain;
      if (y.name.find("::`vftable'") != y.name.npos || y.name.starts_with("__imp_") || y.name.starts_with("_head_lib") || y.name.ends_with("_iname")) continue;
      if (y.func && !file.empty() && file != "fake" && file.find("crt") == file.npos) y.file = file;
      B.symbols.push_back(std::move(y));
    }
  }

  // ---------------------------------------------------------------- Go

  struct Tab {
    u64 at = 0, text = 0, count = 0, names = 0, cu = 0, files = 0, pcs = 0, funcs = 0;
    u32 magic = 0;
    bool rel() const { return magic == 0xFFFFFFF0 || magic == 0xFFFFFFF1; }  // 1.18+: adresler koda göre, 4 bayt
    bool old() const { return magic == 0xFFFFFFFB; }                          // 1.2 - 1.15
  } G;

  bool readTab(u64 at) {
    Tab t;
    t.at = at;
    if (!I.read(at, t.magic) || (t.magic != 0xFFFFFFFB && t.magic != 0xFFFFFFFA && !t.rel())) return false;
    if (get<u16>(at + 4) || get<u8>(at + 7) != ps || (get<u8>(at + 6) != 1 && get<u8>(at + 6) != 2 && get<u8>(at + 6) != 4)) return false;
    t.count = word(at + 8);
    if (!t.count || t.count > 4000000) return false;
    if (t.old()) {
      t.funcs = at + 8 + ps, t.names = t.pcs = at;
      const u32 f = get<u32>(t.funcs + t.count * 2 * ps + ps);
      t.files = at + f, t.funcs = at + 8 + ps;
    } else {
      const u64 w = at + 8 + 2 * ps + (t.rel() ? ps : 0);
      if (t.rel()) t.text = word(at + 8 + 2 * ps);
      t.names = at + word(w), t.cu = at + word(w + ps), t.files = at + word(w + 2 * ps), t.pcs = at + word(w + 3 * ps), t.funcs = at + word(w + 4 * ps);
    }
    for (u64 p : {t.names, t.files, t.pcs, t.funcs})
      if (!I.contains(p)) return false;
    if (t.rel() && !I.isCode(t.text)) t.text = 0;
    G = t;
    return true;
  }

  // Modülün kaydı: ilk sözcüğü tabloyu gösterir (1.15 ve öncesinde tablonun dilimi)
  u64 module_ = 0, types_ = 0, etypes_ = 0, funcData_ = 0;
  int typesAt_ = 0;  // modül kaydında types alanının sırası
  std::vector<u64> links_;
  void findModule() {
    for (auto& s : I.sections) {
      if (s.exec() || !s.write()) continue;
      const u64 a = I.base + s.rva, e = std::min<u64>(a + s.vsize, I.end());
      for (u64 q = a; q + 60 * ps < e; q += ps) {
        if (word(q) != G.at) continue;
        if (!G.old() && word(q + ps) != G.names) continue;
        module_ = q;
        // text, etext: ikisi de kodda ve sıralı; ardından veri bölgeleri
        for (int k = G.old() ? 9 : 19; k < 26 && !G.text; k++) {
          const u64 x = word(q + (u64)k * ps), y = word(q + (u64)(k + 1) * ps);
          if (I.isCode(x) && y > x && y <= I.end() && I.isCode(y - 1) && word(q + (u64)(k - 1) * ps) >= x) G.text = x;
        }
        // typelinks: types'a göre artan 4 baytlık uzaklıklar; [types, etypes] ondan önce gelir
        for (int k = 26; k < 58 && links_.empty(); k++) {
          const u64 p = word(q + (u64)k * ps), n = word(q + (u64)(k + 1) * ps), c = word(q + (u64)(k + 2) * ps);
          if (!n || n != c || n > 3000000 || !I.contains(p, (size_t)n * 4) || (p & 3)) continue;
          for (int t = k - 1; t > k - 14 && t > 19 && links_.empty(); t--) {
            const u64 lo = word(q + (u64)t * ps), hi = word(q + (u64)(t + 1) * ps);
            if (lo >= hi || !I.contains(lo) || hi > I.end() || I.isCode(lo) || hi - lo < 64) continue;
            bool ok = true;
            u32 last = 0;
            for (u64 i = 0; i < n && ok; i++) {
              const u32 v = get<u32>(p + i * 4);
              ok = (i == 0 || v > last || n > 1) && v < hi - lo && goKind(lo + v) != 0, last = v;
              if (i > 64) break;
            }
            if (!ok) continue;
            types_ = lo, etypes_ = hi, typesAt_ = t;
            for (u64 i = 0; i < n; i++) links_.push_back(lo + get<u32>(p + i * 4));
          }
        }
        return;
      }
    }
  }

  // Fonksiyon kaydının sonu: ..., cuOffset, [startLine], funcID, bayraklar, -, nfuncdata, pcdata[], funcdata[]
  u64 funcTail(u64 rec, u32 es) const { return rec + es + (G.magic == 0xFFFFFFF1 ? 36 : 32); }
  u64 argInfo(u64 rec, u32 es) const {
    const u64 t = funcTail(rec, es);
    if (get<u8>(t + 3) < 6) return 0;
    u64 at = t + 4 + (u64)get<u32>(rec + es + 24) * 4;
    if (!G.rel()) return ps == 8 && (at & 4) ? word(at + 4 + 5 * ps) : word(at + 5 * ps);
    const u32 off = get<u32>(at + 5 * 4);
    return off == ~0u ? 0 : funcData_ + off;
  }
  // Kayıt düzgün mü: {uzaklık, boy} çiftleri, 0xFB-0xFE ayraçları, sonda 0xFF
  bool argStream(u64 at) const {
    for (int i = 0; i < 90; i++) {
      u8 b = 0, z = 0;
      if (!I.read(at++, b)) return false;
      if (b == 0xFF) return true;
      if (b >= 0xFB) continue;
      if (b >= 0xF0 || !I.read(at++, z) || !z || z > 16) return false;
    }
    return false;
  }
  template <class Rec>
  void findFuncData(u32 es, Rec&& rec) {
    if (!G.rel() || !typesAt_) return;
    for (int k = 1; k < 8 && !funcData_; k++) {
      const u64 c = word(module_ + (u64)(typesAt_ + k) * ps);
      if (!I.contains(c)) continue;
      funcData_ = c;
      int ok = 0, bad = 0;
      for (u64 i = 0; i < G.count && ok + bad < 300; i += std::max<u64>(1, G.count / 600))
        if (const u64 r = rec(i); I.contains(r, 48))
          if (const u64 a = argInfo(r, es)) (argStream(a) ? ok : bad)++;
      if (!ok || bad * 20 > ok) funcData_ = 0;
    }
  }

  // Komutun, içine alındığı en dıştaki fonksiyondaki yeri
  i32 valueAt(u32 table, u32 at) {
    if (!left_.left) return -1;
    const std::vector<BuildInfo::GoLine> v = B.goValues(I, table);
    left_.take(v.size());
    return BuildInfo::goValue(v, at);
  }
  u32 outer(const BuildInfo::Symbol& s, u32 at) {
    for (int k = 0; k < 40 && B.goPcs; k++) {
      const u32 n = get<u32>(s.record + B.goCounts), tab = n > 2 ? get<u32>(s.record + B.goTail + 4 + 8) : 0;
      if (!tab || get<u8>(s.record + B.goTail + 3) < 4) break;
      const i32 ix = at ? valueAt(tab, at) : firstValue(tab);
      const u32 tree = get<u32>(s.record + B.goTail + 4 + n * 4 + 12);
      if (ix < 0 || tree == ~0u) break;
      at = get<u32>(B.goData + tree + (u64)ix * B.goInlined + (B.goInlined == 16 ? 8 : 16));
    }
    return at;
  }
  std::string funcName(i32 off) const { return off < 0 ? "" : I.readCString(G.names + (u64)off, 2000); }

  // İlk satır ve dosya: tablo, -1'den başlayan farklar ve kod uzunluklarıdır; fonksiyonun başı ilk farktır
  i32 firstValue(u32 off) const {
    if (!off) return -1;
    u64 at = G.pcs + off;
    u32 v = 0;
    if (!varint(at, v)) return -1;
    return -1 + ((v & 1) ? -(i32)(v >> 1) - 1 : (i32)(v >> 1));
  }

  bool goTables() {
    for (auto& s : I.sections) {
      if (s.exec()) continue;
      const u64 a = I.base + s.rva, e = std::min<u64>(a + s.vsize, I.end());
      for (u64 q = (a + 7) & ~7ull; q + 64 < e && !G.at; q += 8) {
        u32 m = 0;
        std::memcpy(&m, I.mem.data() + (q - I.base), 4);
        if (m >= 0xFFFFFFF0 && readTab(q)) break;
      }
      if (G.at) break;
    }
    const bool info = goBuild();
    if (!G.at) {
      if (info) B.lang = BuildInfo::Go;
      return info;
    }
    B.lang = BuildInfo::Go;
    if (!B.goMinor) B.goMinor = G.magic == 0xFFFFFFF1 ? 20 : G.rel() ? 18 : G.old() ? 15 : 16;
    findModule();
    if (G.rel() && !G.text)
      for (auto& s : I.sections)
        if (s.exec() && !G.text) G.text = I.base + s.rva;
    std::string own;  // programın kendi paketleri: "main." ve modül yolu
    for (auto& [k, v] : B.facts)
      if (k == "Modül") own = v.substr(0, v.find(' '));
    const u32 es = G.rel() ? 4 : (u32)ps;
    auto entry = [&](u64 i) { return G.rel() ? G.text + get<u32>(G.funcs + i * 8) : word(G.funcs + i * 2 * ps); };
    auto record = [&](u64 i) { return (G.old() ? G.at : G.funcs) + (G.rel() ? get<u32>(G.funcs + i * 8 + 4) : word(G.funcs + (i * 2 + 1) * ps)); };
    findFuncData(es, record);
    if (G.rel() && funcData_) B.goPcs = G.pcs, B.goData = funcData_, B.goCounts = es + 24, B.goTail = (u32)funcTail(0, es), B.goInlined = G.magic == 0xFFFFFFF1 ? 16 : 20;
    B.symbols.reserve(B.symbols.size() + (size_t)G.count);
    for (u64 i = 0; i < G.count; i++) {
      BuildInfo::Symbol y;
      y.va = entry(i);
      const u64 rec = record(i);
      if (!I.isCode(y.va) || !I.contains(rec, 40)) continue;
      const u64 next = entry(i + 1);
      y.size = next > y.va && next - y.va < 0x4000000 ? (u32)(next - y.va) : 0;
      y.name = funcName(get<i32>(rec + es)), y.func = true;
      if (y.name.empty() || !readableText((const u8*)y.name.data(), y.name.size())) continue;
      // args, deferreturn, pcsp, pcfile, pcln, npcdata, cuOffset, startLine
      const u32 pcfile = get<u32>(rec + es + 16), pcln = get<u32>(rec + es + 20), cu = get<u32>(rec + es + 28);
      i32 fno = firstValue(pcfile), line = firstValue(pcln);
      if (G.magic == 0xFFFFFFF1) {
        // İlk komut içine alınmış başka fonksiyondan olabilir: dosya, çağrıldığı yerinki
        line = get<i32>(rec + es + 32);
        y.record = rec;
        if (const u32 at = outer(y, 0)) fno = valueAt(pcfile, at);
      }
      if (fno >= 0 && line > 0 && !G.old()) {
        const u32 fo = get<u32>(G.cu + ((u64)cu + (u32)fno) * 4);
        if (fo != ~0u) y.file = I.readCString(G.files + fo, 600);
      } else if (fno > 0 && line > 0) {
        y.file = I.readCString(G.at + get<u32>(G.files + (u64)fno * 4), 600);
      }
      if (!y.file.empty()) y.file += std::format(":{}", line);
      const std::string_view n = y.name;
      y.library = !(n.starts_with("main.") || (!own.empty() && n.starts_with(own) && n.size() > own.size() && strchr("./", n[own.size()])));
      if (n == "main.main") y.library = false;
      if (y.file.starts_with("<autogenerated>")) y.wrapper = y.library = true;
      if (!G.old() && B.goMinor >= 17) {
        y.args = get<i32>(rec + es + 4), y.assembly = get<u8>(funcTail(rec, es) + 1) & 4;
        if (const u64 a = funcData_ || !G.rel() ? argInfo(rec, es) : 0; a && argStream(a)) y.argInfo = a;
      }
      if (!left_.take(sizeof y + y.name.size() + y.file.size())) break;
      B.symbols.push_back(std::move(y));
    }
    goTypes();
    stringHeaders();
    return true;
  }

  // "\xff Go buildinf:" kaydı: sürüm ve modüller
  bool goBuild() {
    static const char sig[] = "\xff Go buildinf:";
    for (auto& s : I.sections) {
      if (s.exec()) continue;
      const std::string_view m((const char*)I.mem.data() + s.rva, std::min<size_t>(s.vsize, I.mem.size() - s.rva));
      for (size_t k = 0; (k = m.find({sig, 14}, k)) != m.npos; k++) {
        if (k & 15) continue;
        const u64 at = I.base + s.rva + k;
        const u8 fl = get<u8>(at + 15);
        std::string ver, mod;
        auto text = [&](u64 p, u64 n) { return n < 0x200000 && I.contains(p, (size_t)n) && left_.take(n) ? std::string((const char*)I.at(p), (size_t)n) : std::string(); };
        if (fl & 2) {
          u64 q = at + 32;
          u32 n = 0;
          if (varint(q, n)) ver = text(q, n), q += n;
          if (varint(q, n)) mod = text(q, n);
        } else {
          for (int i = 0; i < 2; i++) {
            const u64 h = word(at + 16 + (u64)i * ps);
            (i ? mod : ver) = text(word(h), word(h + ps));
          }
        }
        if (!ver.starts_with("go") && !ver.starts_with("devel")) continue;
        B.compiler = "Go " + (ver.starts_with("go") ? ver.substr(2) : ver);
        if (ver.starts_with("go1.")) B.goMinor = atoi(ver.c_str() + 4);
        if (mod.size() > 32) mod = mod.substr(16, mod.size() - 32);  // iki yanında 16 baytlık işaret var
        std::istringstream in(mod);
        for (std::string ln; std::getline(in, ln);) {
          std::vector<std::string> f;
          for (size_t i = 0; i <= ln.size();) {
            const size_t t = std::min(ln.find('\t', i), ln.size());
            f.push_back(ln.substr(i, t - i)), i = t + 1;
          }
          if (f.size() < 2) continue;
          if (f[0] == "path") B.facts.push_back({"Paket", f[1]});
          else if (f[0] == "mod") B.facts.push_back({"Modül", f[1] + (f.size() > 2 && f[2] != "(devel)" ? " " + f[2] : "")});
          else if (f[0] == "dep") B.packages.push_back(f[1] + (f.size() > 2 ? " " + f[2] : ""));
          else if (f[0] == "build" && f[1].starts_with("vcs.revision=")) B.facts.push_back({"Kaynak sürümü", f[1].substr(13)});
          else if (f[0] == "build" && f[1].starts_with("vcs.time=")) B.facts.push_back({"Kaynak tarihi", f[1].substr(9)});
        }
        return true;
      }
    }
    return false;
  }

  // Tip kaydı: boy, işaretçili kısım, özet, bayraklar, hizalar, tür, karşılaştırma, çöp toplayıcı, ad, işaretçi tipi
  u8 goKind(u64 t) const {
    const u64 k = t + 2 * ps + 7;
    u8 v = 0;
    if (t < I.base || !I.contains(t, 4 * ps + 16) || (t & 3)) return 0;
    if (!I.read(k, v)) return 0;
    v &= 0x1F;
    const u8 al = get<u8>(t + 2 * ps + 5);
    return v >= 1 && v <= 26 && (al == 1 || al == 2 || al == 4 || al == 8 || al == 16) && word(t) < 0x40000000 ? v : 0;
  }
  std::string goName(u64 at) const {  // bayrak, uzunluk, harfler
    u32 n = 0;
    u8 fl = 0;
    if (!I.read(at++, fl)) return "";
    if (G.rel() || G.magic == 0xFFFFFFFA) {
      const u64 was = at;
      if (!varint(at, n) || n > 4000) return "";
      // 1.16'da uzunluk hâlâ iki bayttır
      if (G.magic == 0xFFFFFFFA && !n) at = was, n = (u32)get<u8>(at) << 8 | get<u8>(at + 1), at += 2;
    } else {
      n = (u32)get<u8>(at) << 8 | get<u8>(at + 1), at += 2;
    }
    const u8* p = I.at(at, n);
    return p && n && n < 4000 && readableText(p, n) ? std::string((const char*)p, n) : "";
  }
  void goTypes() {
    if (links_.empty()) return;
    std::unordered_set<u64> seen;
    std::vector<u64> todo = links_;
    // Kodun ve verinin gösterdiği adsız olmayan tipler de typelinks'te olmayabilir: yeniden yerleştirme tablosundan
    for (u32 r : I.relocs) {
      const u64 v = word(I.base + r);
      if (v >= types_ && v < etypes_) todo.push_back(v);
    }
    std::sort(todo.begin(), todo.end());
    for (size_t at = 0; at < todo.size() && B.goTypes.size() < 400000; at++) {
      const u64 t = todo[at];
      if (t < types_ || t >= etypes_ || !seen.insert(t).second) continue;
      BuildInfo::GoType g;
      g.va = t, g.kind = goKind(t);
      if (!g.kind) continue;
      const u64 head = t + 4 * ps + 16;  // ortak kısmın sonu
      const size_t queued = todo.size();
      g.size = (u32)word(t);
      const u8 flag = get<u8>(t + 2 * ps + 4);
      const i32 str = get<i32>(t + 4 * ps + 8);
      if (str <= 0 || (u64)str >= etypes_ - types_) continue;
      g.name = goName(types_ + (u64)str);
      if (g.name.empty()) continue;
      if (flag & 2 && g.name[0] == '*') g.name.erase(0, 1);
      auto follow = [&](u64 x) { return x >= types_ && x < etypes_ ? (todo.push_back(x), x) : u64{0}; };
      switch (g.kind) {
        case 17: g.elem = follow(word(head)), g.count = word(head + 2 * ps); break;
        case 18: case 22: case 23: g.elem = follow(word(head)); break;
        case 21: g.key = follow(word(head)), g.elem = follow(word(head + ps)); break;
        case 19: {
          const u32 ni = get<u16>(head), no = get<u16>(head + 2) & 0x7FFF;
          const u64 list = head + ps + (flag & 1 ? 16 : 0);
          if (ni + no > 200 || !I.contains(list, (size_t)(ni + no) * ps)) break;
          g.variadic = get<u16>(head + 2) & 0x8000;
          for (u32 i = 0; i < ni + no; i++) (i < ni ? g.in : g.out).push_back(follow(word(list + i * ps)));
          break;
        }
        case 20: {
          const u64 p = word(head + ps), n = word(head + 2 * ps);
          if (n > 2000 || !I.contains(p, (size_t)n * 8)) break;
          for (u64 i = 0; i < n; i++) g.methods.push_back(goName(types_ + get<u32>(p + i * 8)));
          break;
        }
        case 25: {
          const u64 p = word(head + ps), n = word(head + 2 * ps);
          if (n > 4000 || !I.contains(p, (size_t)n * 3 * ps)) break;
          for (u64 i = 0; i < n; i++) {
            BuildInfo::GoField q;
            const u64 e = p + i * 3 * ps;
            q.name = goName(word(e)), q.type = follow(word(e + ps));
            u64 off = word(e + 2 * ps);
            if (!G.rel()) q.embedded = off & 1, off >>= 1;  // 1.18'e kadar en alt bit "gömülü" demekti
            else if (off >= g.size && g.size) off >>= 1;
            if (q.name.empty() || off > g.size) break;
            if (G.rel()) q.embedded = get<u8>(word(e)) & 8;
            q.off = (u32)off, g.fields.push_back(std::move(q));
          }
          break;
        }
      }
      if (flag & 1) methods(g, head, follow);
      size_t used = sizeof g + g.name.size() + (g.in.size() + g.out.size() + todo.size() - queued) * sizeof(u64);
      for (auto& q : g.fields) used += sizeof q + q.name.size();
      for (auto& q : g.methods) used += sizeof q + q.size();
      if (!left_.take(used)) break;
      B.goTypes.push_back(std::move(g));
    }
    std::stable_sort(B.goMethods.begin(), B.goMethods.end(), [](auto& a, auto& b) { return std::tuple(a.va, a.word) < std::tuple(b.va, b.word); });
    B.goMethods.erase(std::unique(B.goMethods.begin(), B.goMethods.end(), [](auto& a, auto& b) { return a.va == b.va; }), B.goMethods.end());
    tables(seen);
  }

  // Tipin metotları: ad, fonksiyon tipi, arayüzden ve doğrudan çağrılan biçimlerinin adresleri
  template <class Follow>
  void methods(BuildInfo::GoType& g, u64 head, Follow&& follow) {
    u64 u = head;
    switch (g.kind) {  // türe özgü kısmın ardında durur
      case 17: u += 3 * ps; break;
      case 18: u += 2 * ps; break;
      case 19: case 22: case 23: u += ps; break;
      case 20: case 25: u += 4 * ps; break;
      case 21: u += B.goMinor >= 24 ? 8 * ps : 4 * ps + 8; break;
      default: break;
    }
    if (const u32 k = get<u32>(u); k && k < etypes_ - types_) g.package = goName(types_ + k);
    const u32 n = get<u16>(u + 4), at = get<u32>(u + 8);
    if (!n || n > 5000 || at < 16 || at > 0x100000 || !I.contains(u + at, (size_t)n * 16) || !G.text) return;
    for (u32 i = 0; i < n; i++) {
      const u64 m = u + at + i * 16;
      const u32 nm = get<u32>(m), ty = get<u32>(m + 4), ifn = get<u32>(m + 8), tfn = get<u32>(m + 12);
      if (!nm || nm >= etypes_ - types_ || !ty || ty == ~0u || ty >= etypes_ - types_) continue;  // bağlayıcının attığı metot
      const std::string name = goName(types_ + nm);
      const u64 type = follow(types_ + ty);
      if (!left_.take(sizeof(BuildInfo::GoMethod) + name.size())) return;
      if (name.empty() || goKind(type) != 19) continue;
      for (const bool word : {false, true})
        if (const u32 f = word ? ifn : tfn; f && f != ~0u && I.isCode(G.text + f)) B.goMethods.push_back({G.text + f, g.va, type, word, name});
    }
  }

  // Arayüz tabloları: {arayüz tipi, tip, tipin özeti, metot adresleri...}
  void tables(const std::unordered_set<u64>& known) {
    if (I.relocs.empty()) return;
    for (u32 r : I.relocs) {
      const u64 at = I.base + r, a = word(at);
      if (a < types_ || a >= etypes_ || !known.count(a) || goKind(a) != 20) continue;
      const u64 t = word(at + ps);
      if (t < types_ || t >= etypes_ || !known.count(t) || get<u32>(at + 2 * ps) != get<u32>(t + 2 * ps)) continue;
      B.goTables.push_back({at, a, t});
    }
  }

  // Verideki {adres, uzunluk} çiftleri: metin sabitleri
  void stringHeaders() {
    auto look = [&](u64 cell) {
      const u64 p = word(cell), n = word(cell + ps);
      if (!n || n > 0x40000 || !I.contains(p, (size_t)n) || !left_.left) return;
      const Section* s = I.sectionAt(p);
      if (!s || s->exec() || s->write()) return;
      const bool ok = readableText(I.at(p), (size_t)n);
      if (left_.take(ok ? n : n / 64) && ok) B.texts.push_back({p, (u32)n});
    };
    if (!I.relocs.empty()) {
      for (u32 r : I.relocs)
        if (const Section* s = I.sectionAt(I.base + r); s && !s->exec()) look(I.base + r);
    } else {
      for (auto& s : I.sections)
        if (!s.exec())
          for (u64 a = I.base + s.rva, e = std::min<u64>(a + s.vsize, I.end()); a + 2 * ps <= e; a += ps)
            if (I.contains(word(a))) look(a);
    }
    std::sort(B.texts.begin(), B.texts.end());
    B.texts.erase(std::unique(B.texts.begin(), B.texts.end()), B.texts.end());
  }

  // ---------------------------------------------------------------- Rust

  void rust() {
    const std::string_view all((const char*)I.mem.data(), I.mem.size());
    std::map<std::string, int> hashes;
    for (size_t k = 0; (k = all.find("/rustc/", k)) != all.npos; k += 7) {
      const std::string_view h = all.substr(k + 7, 40);
      if (h.size() == 40 && h.find_first_not_of("0123456789abcdef") == h.npos) hashes[std::string(h)]++;
    }
    if (hashes.empty()) return;
    B.lang = BuildInfo::Rust;
    const auto best = std::max_element(hashes.begin(), hashes.end(), [](auto& a, auto& b) { return a.second < b.second; });
    B.compiler = "Rust (rustc " + best->first.substr(0, 9) + ")";
    if (const size_t k = all.find("rustc version "); k != all.npos)
      if (const size_t e = all.find_first_not_of("0123456789.", k + 14); e > k + 16 && e < k + 26) B.compiler = "Rust " + std::string(all.substr(k + 14, e - k - 14));
    stringHeaders();
    // Hata yerleri: {dosya, uzunluk, satır, sütun}
    std::set<std::string> crates;
    for (u32 r : I.relocs) {
      const u64 at = I.base + r, p = word(at), n = word(at + ps);
      const Section* s = I.sectionAt(at);
      if (n < 4 || n > 400 || !I.contains(p, (size_t)n) || !s || s->exec()) continue;
      const std::string_view f((const char*)I.at(p), (size_t)n);
      const u32 line = get<u32>(at + 2 * ps), col = get<u32>(at + 2 * ps + 4);
      if (!f.ends_with(".rs") || !line || line > 200000 || !col || col > 2000 || !readableText((const u8*)f.data(), f.size())) continue;
      std::string file(f);
      std::replace(file.begin(), file.end(), '\\', '/');
      if (const size_t g = file.find("/registry/src/"); g != file.npos) {  // .../registry/src/index.crates.io-xxxx/serde-1.0.1/src/lib.rs
        const size_t a = file.find('/', g + 14), b = a == file.npos ? a : file.find('/', a + 1);
        if (b != file.npos) {
          std::string c = file.substr(a + 1, b - a - 1);
          file = file.substr(a + 1);
          for (size_t d = 1; d + 1 < c.size(); d++)
            if (c[d] == '-' && isdigit((u8)c[d + 1])) { c[d] = ' '; break; }
          crates.insert(c);
        }
      } else if (file.starts_with("/rustc/")) {
        file = file.substr(std::min(file.size(), (size_t)48));
      }
      B.places.push_back({at, std::format("{}:{}:{}", file, line, col)});
    }
    B.packages.assign(crates.begin(), crates.end());
  }

  // ---------------------------------------------------------------- GCC

  void gcc() {
    if (!B.compiler.empty() || !I.rich.empty()) return;
    const std::string_view all((const char*)I.mem.data(), I.mem.size());
    const size_t k = all.find("GCC: (");
    if (k == all.npos) return;
    const std::string s = I.readCString(I.base + k, 200);
    const size_t p = s.rfind(") ");
    if (p == s.npos) return;
    const std::string v = s.substr(p + 2);
    B.compiler = "GCC " + v.substr(0, v.find(' ')) + " (MinGW)";
  }
};

}  // namespace

// Tablo: -1'den başlayan değer farkları ile kod uzunlukları; sıfır fark tabloyu bitirir
std::vector<BuildInfo::GoLine> BuildInfo::goValues(const Image& I, u32 table) const {
  std::vector<GoLine> out;
  if (!goPcs || !table) return out;
  u64 at = goPcs + table;
  auto next = [&](u32& v) {
    v = 0;
    for (int sh = 0; sh < 35; sh += 7) {
      u8 b = 0;
      if (!I.read(at++, b)) return false;
      v |= (u32)(b & 0x7F) << sh;
      if (!(b & 0x80)) return true;
    }
    return false;
  };
  i32 value = -1;
  u32 pc = 0, d = 0, n = 0;
  while (out.size() < 2000000 && next(d) && (d || out.empty()) && next(n)) {
    value += (d & 1) ? -(i32)(d >> 1) - 1 : (i32)(d >> 1);
    out.push_back({pc += n, value});
  }
  return out;
}

std::vector<BuildInfo::GoLine> BuildInfo::goLines(const Image& I, const Symbol& s) const {
  if (!s.record || !goPcs) return {};
  auto u = [&](u64 at) {
    u32 v = 0;
    I.read(at, v);
    return v;
  };
  const u32 n = u(s.record + goCounts);
  u8 datas = 0;
  I.read(s.record + goTail + 3, datas);
  std::vector<GoLine> lines = goValues(I, u(s.record + goCounts - 4));
  const std::vector<GoLine> in = n > 2 && n < 64 ? goValues(I, u(s.record + goTail + 4 + 8)) : std::vector<GoLine>();
  const u32 tree = datas > 3 ? u(s.record + goTail + 4 + n * 4 + 12) : ~0u;
  if (in.empty() || tree == ~0u) return lines;
  std::vector<GoLine> out;
  auto add = [&](u32 end, i32 v, bool inlined = false) {
    if (!out.empty() && out.back().value == v && out.back().inlined == inlined) out.back().end = end;
    else out.push_back({end, v, inlined});
  };
  size_t k = 0;
  for (const GoLine& r : in) {
    if (r.value < 0) {
      for (; k < lines.size() && lines[k].end <= r.end; k++) add(lines[k].end, lines[k].value);
      if (k < lines.size()) add(r.end, lines[k].value);
      continue;
    }
    u32 at = 0;
    i32 ix = r.value;
    for (int g = 0; ix >= 0 && g < 40; g++) at = u(goData + tree + (u64)ix * goInlined + (goInlined == 16 ? 8 : 16)), ix = goValue(in, at);
    add(r.end, goValue(lines, at), true);
    while (k < lines.size() && lines[k].end <= r.end) k++;
  }
  return out;
}

std::shared_ptr<const BuildInfo> readBuildInfo(const Image& I) {
  auto b = std::make_shared<BuildInfo>();
  Reader(I, *b).run();
  return b;
}

}  // namespace nester
