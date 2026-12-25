// Yapılandırılmış ağacı C metnine çevirir. Ara dilde işlemlerin boyutu ve işareti bellidir, C'de ise tiplerden çıkar;
// bu yüzden her ifadenin C değerinin ara dildeki değere hangi yorumla (işaretli / işaretsiz) eşit olduğu izlenir ve
// yalnız gerektiğinde tür dönüşümü yazılır.
#include <cmath>

#include <optional>

#include "backend.h"
#include "golang.h"

namespace nester::ir {
namespace {

// Metin parçası. Üyeleri satır içi açılmaz: her çağrı yerinde açılınca derleme çok uzuyor.
#define AYRI __declspec(noinline)
struct R {
  std::string s;
  std::vector<CodeToken> tk;
  int pr = 1;  // C önceliği: 1 birincil, 2 tekli, 3 çarpma, 4 toplama, 5 kaydırma, 6 <, 7 ==, 8 &, 9 ^, 10 |, 11 &&, 12 ||, 13 ?:, 14 atama
  int ty = Types::I4;
  u8 ok = 3;  // 1: C değeri = işaretsiz yorum, 2: = işaretli yorum, 0: yalnız alt bitler doğru
  bool lv = false;
  u32 castLen = 0;  // baştaki işaretçi dönüşümünün uzunluğu: "(char*)p" -> 7
  int castPr = 2;   // dönüşümün ardındaki ifadenin önceliği

  AYRI R() {}
  AYRI R(const R& o);
  AYRI R(R&& o) noexcept;
  AYRI R& operator=(const R& o);
  AYRI R& operator=(R&& o) noexcept;
  AYRI ~R() {}

  AYRI R& add(std::string_view t) { return s += t, *this; }
  AYRI R& add(const R& b) {
    const u32 k = (u32)s.size();
    s += b.s;
    for (CodeToken t : b.tk) t.pos += k, tk.push_back(t);
    return *this;
  }
  AYRI R& add(Tok k, std::string_view t, u64 ref = 0, int var = -1) {
    CodeToken c;
    c.pos = (u32)s.size(), c.len = (u32)t.size(), c.kind = k, c.ref = ref, c.var = var;
    s += t;
    tk.push_back(c);
    return *this;
  }
};
R::R(const R& o) = default;
R::R(R&& o) noexcept = default;
R& R::operator=(const R& o) = default;
R& R::operator=(R&& o) noexcept = default;

AYRI R mk(Tok k, std::string_view t, int ty = Types::I4, u8 ok = 3, u64 ref = 0, int var = -1) {
  R r;
  r.add(k, t, ref, var);
  r.ty = ty, r.ok = ok;
  return r;
}
AYRI R paren(R r, int max) {
  if (r.pr != 2) r.castLen = 0;
  if (r.pr <= max) return r;
  R q;
  q.add("(").add(r).add(")");
  q.ty = r.ty, q.ok = r.ok;
  return q;
}
i64 fdiv(i64 a, i64 b) { return a / b - (a % b != 0 && (a < 0) != (b < 0)); }

struct Printer {
  Func& f;
  Decompiled& out;
  const DecompileOptions& opt;
  Types T;
  const int ps;
  const bool C;  // derlenebilir çıktı
  std::vector<std::string> name;     // değişken adları
  std::vector<std::string> regName;  // yığın nesnelerinin adları
  std::map<i64, std::string> loose;  // hiçbir nesneye girmeyen yığın adresleri
  std::map<u64, std::pair<std::string, int>> globals;  // kullanılan genel adresler (derlenebilir çıktı için)
  std::map<u64, std::string> callees;
  std::map<u64, const CallInfo*> calleeSig;

  Printer(Func& fn, Decompiled& d, const DecompileOptions& o) : f(fn), out(d), opt(o), T(fn), ps(fn.ps), C(o.compilable) { T.cnames = C; }
  // Derlenebilir çıktı: yalnız adı geçen sınıflar da bildirilir
  std::set<std::string> toldOpaque;
  void tellOpaque() {
    for (auto& [n, num] : T.opaque)
      if (toldOpaque.insert(n).second) emit(0, num.empty() ? std::format("typedef struct {0} {0};", n) : std::format("typedef {} {};", num, n));
  }

  // ---------------------------------------------------------------- tipler
  int szOf(int ty) const { return T.sizeOf(ty); }
  u8 okOf(int ty) const {
    const CType& c = T[ty];
    if (c.k != CType::Int) return 1;
    return c.sg == CType::Bool ? 3 : c.sg == CType::Unsigned || c.sg == CType::WChar ? 1 : 2;
  }
  int promote(int ty) const { return T.isInt(ty) && szOf(ty) < 4 ? (int)Types::I4 : ty; }
  int usual(int a, int b) const {
    a = promote(a), b = promote(b);
    if (T.isFloat(a) || T.isFloat(b)) return T.isFloat(a) && T.isFloat(b) ? (szOf(a) >= szOf(b) ? a : b) : T.isFloat(a) ? a : b;
    if (!T.isInt(a)) return T.intType(ps, true);
    if (!T.isInt(b)) return T.intType(ps, true);
    const int z = std::max(szOf(a), szOf(b));
    const bool u = (szOf(a) == z && T.isUnsigned(a)) || (szOf(b) == z && T.isUnsigned(b));
    return T.intType(z, u);
  }
  R type(int ty, const std::string& nm = {}) const {
    // "int* ad" -> tip parçası renkli, ad değişken
    std::string s = T.text(ty, nm);
    R r;
    const size_t k = nm.empty() ? s.npos : s.rfind(nm);
    if (k == s.npos) return r.add(Tok::Type, s), r;
    r.add(Tok::Type, s.substr(0, k));
    r.add(Tok::Var, nm);
    r.add(s.substr(k + nm.size()));
    return r;
  }
  static R uncast(const R& a) {
    R r;
    r.s = a.s.substr(a.castLen);
    for (CodeToken t : a.tk)
      if (t.pos >= a.castLen) t.pos -= a.castLen, r.tk.push_back(t);
    r.pr = a.castPr;
    return r;
  }
  R cast(int ty, const R& a) const {
    if (T.isPtr(ty) && a.castLen && a.pr == 2) return cast(ty, uncast(a));  // (T*)(char*)p -> (T*)p
    R r;
    const R in = paren(a, 2);
    r.add("(").add(Tok::Type, T.text(ty)).add(")");
    if (T.isPtr(ty)) r.castLen = (u32)r.s.size(), r.castPr = in.pr;
    r.add(in);
    r.pr = 2, r.ty = ty, r.ok = okOf(ty);
    return r;
  }

  // ---------------------------------------------------------------- sabitler
  static bool hexy(u64 v) {
    if (v < 1024) return false;
    if ((v & (v - 1)) == 0 || (v & (v + 1)) == 0) return true;
    if ((v & 0xFF) == 0 && v >= 0x1000 && v % 1000) return true;
    return v >= 1000000 && v % 1000;
  }
  // want: 0 serbest, 1 işaretsiz, 2 işaretli
  R num(u64 raw, int size, int want, bool hex = false) const {
    if (!C && !hex && size == 4 && (raw >> 31 & 1))
      if (const std::string s = nester::resultName((u32)raw); !s.empty()) return mk(Tok::Keyword, s, Types::I4, 3, raw & maskOf(4), 4);
    R r = plainNum(raw, size, want, hex);
    r.tk[0].ref = raw & maskOf(size), r.tk[0].var = size;  // gösterim sonradan değiştirilebilir
    return r;
  }
  R plainNum(u64 raw, int size, int want, bool hex) const {
    const i64 s = signExt(raw, size);
    const u64 u = raw & maskOf(size);
    if (want == 0) want = s < 0 && (s > -65536 && !hex) ? 2 : 1;
    if (want == 2) {
      if (s >= 0) {
        R r = mk(Tok::Number, (hex && s > 9) || hexy((u64)s) ? std::format("0x{:X}", s) : std::to_string(s));
        r.ty = s > INT32_MAX ? Types::I8 : Types::I4, r.ok = 3;
        return r;
      }
      if (s == INT64_MIN || (s == INT32_MIN && size == 4)) return mk(Tok::Number, size == 8 ? "INT64_MIN" : "INT_MIN", size == 8 ? Types::I8 : Types::I4, 2);
      const u64 a = (u64)-s;
      R r = mk(Tok::Number, hexy(a) ? std::format("-0x{:X}", a) : std::to_string(s), a > INT32_MAX ? Types::I8 : Types::I4, 2);
      if (a > INT32_MAX && a <= UINT32_MAX) r.s += "ll", r.tk[0].len += 2;  // eki olmasa eksi işareti 32 bitlik işaretsiz sayıya uygulanır
      r.pr = 2;
      return r;
    }
    const bool h = (hex && u > 9) || hexy(u) || u > INT32_MAX;
    R r = mk(Tok::Number, h ? std::format("0x{:X}", u) : std::to_string(u));
    r.ty = u <= INT32_MAX ? Types::I4 : u <= UINT32_MAX ? Types::U4 : u <= INT64_MAX ? Types::I8 : Types::U8;
    if (u > INT64_MAX) r.s += "ull", r.tk[0].len += 3;
    r.ok = s >= 0 ? 3 : 1;
    return r;
  }
  static std::string floatText(double v, bool f4) {
    if (std::isnan(v)) return "NAN";
    if (std::isinf(v)) return v < 0 ? "-INFINITY" : "INFINITY";
    std::string s = f4 ? std::format("{}", (float)v) : std::format("{}", v);
    if (s.find_first_of(".en") == s.npos) s += ".0";
    if (f4) s += "f";
    return s;
  }
  R fnum(u64 raw, int size) const {
    double v;
    if (size == 4) {
      float x;
      const u32 u = (u32)raw;
      memcpy(&x, &u, 4);
      v = x;
    } else {
      memcpy(&v, &raw, 8);
    }
    R r = mk(Tok::Number, floatText(v, size == 4), size == 4 ? Types::F4 : Types::F8);
    if (r.s[0] == '-') r.pr = 2;
    return r;
  }
  static std::string charText(u32 v, bool wide) {
    std::string s = wide ? "L'" : "'";
    switch (v) {
      case 0: s += "\\0"; break;
      case '\n': s += "\\n"; break;
      case '\r': s += "\\r"; break;
      case '\t': s += "\\t"; break;
      case '\\': s += "\\\\"; break;
      case '\'': s += "\\'"; break;
      default: s += (char)v;
    }
    return s + "'";
  }
  static bool printable(u64 v) { return (v >= 0x20 && v < 0x7F) || v == '\n' || v == '\r' || v == '\t' || v == 0; }

  // ---------------------------------------------------------------- adresler ve adlar
  std::string funcName(u64 va) {
    const Function* g = f.P.functionAt(va);
    std::string s = g ? f.P.functionName(*g) : f.P.symbol(va);
    if (s.empty()) s = std::format("sub_{:X}", va);
    if (C) {
      s = std::format("fn_{:X}", va);
      callees[va] = s;
    }
    return s;
  }
  std::string globalName(u64 va) {
    std::string s = C ? std::string() : f.P.symbol(va);
    return s.empty() ? std::format("g_{:X}", va) : s;
  }
  bool isAddress(u64 v, int size) const {
    if (size != ps || !f.I.contains(v) || v < f.I.base + 0x1000 || !f.I.sectionAt(v)) return false;
    return f.x64 || f.P.stringAt(v) || f.P.functionIndex(v) >= 0 || !f.I.isCode(v) || f.P.dataInCode(v);
  }
  // Görüntü içindeki bir adresin değeri: metin, fonksiyon ya da genel nesne
  R address(u64 va) {
    if (f.P.functionIndex(va) >= 0) return mk(Tok::Func, funcName(va), Types::FuncP, 1, va);
    const u64 b = T.globalBase(va);
    const int g = T.globalType(b);
    const StringItem* s = f.P.stringAt(va);
    if (s && s->text.size() < 4000 && (g < 0 || T[g].k == CType::Array || T.isInt(g)))
      return mk(Tok::String, (s->wide ? "L\"" : "\"") + cEscape(s->text) + "\"", s->wide ? Types::WCharP : Types::CharP, 1, va);
    if (g >= 0 && T[g].k == CType::Array && b == va) {
      R r = global(b, g);
      r.ty = T.ptrTo(T[g].to), r.ok = 1;
      return r;
    }
    if (g >= 0 && b != va && !C) {  // tipi bilinen nesnenin içi: &genel[1], &genel.ad
      Place p;
      p.r = global(b, g), p.ty = g;
      if (descend(p, (i64)(va - b), {}, 0)) {
        const CType& c = T[p.ty];
        R q;
        if (c.k == CType::Array) return q = p.r, q.ty = T.ptrTo(c.to), q.ok = 1, q.lv = false, q;
        q.add("&").add(paren(p.r, 1));
        return q.pr = 2, q.ty = T.ptrTo(p.ty), q.ok = 1, q;
      }
    }
    R r;
    r.add("&").add(global(va, g >= 0 && b == va ? g : (int)Types::U1));
    r.pr = 2, r.ty = g >= 0 && b == va ? T.ptrTo(g) : (int)Types::VoidP, r.ok = 1;
    return r;
  }
  // Salt okunur bellekteki kısa metin (metin listesine girmeyecek kadar kısa olabilir: L".", "r")
  std::optional<R> textAt(E e, bool big) const {
    if (C || !e->isC() || e->size != ps || f.P.stringAt(e->val)) return {};
    const Section* s = f.I.sectionAt(e->val);
    if (!s || s->write() || (s->exec() && !f.P.dataInCode(e->val))) return {};
    std::string t;
    for (u64 i = 0; i < 400; i++) {
      const u8* p = f.I.at(e->val + i * (big ? 2 : 1), big ? 2 : 1);
      if (!p) return {};
      const u32 ch = big ? p[0] | p[1] << 8 : p[0];
      if (!ch) return mk(Tok::String, (big ? "L\"" : "\"") + cEscape(t) + "\"", big ? Types::WCharP : Types::CharP, 1, e->val);
      if (ch > 0x7E || (ch < 0x20 && ch != '\t' && ch != '\n' && ch != '\r')) return {};
      t += (char)ch;
    }
    return {};
  }
  R global(u64 va, int ty) {
    const std::string n = globalName(va);
    auto [it, fr] = globals.try_emplace(va, n, ty);
    if (!fr && szOf(it->second.second) < szOf(ty)) it->second.second = ty;
    R r = mk(Tok::Global, n, ty, okOf(ty), va);
    r.lv = true;
    return r;
  }

  // Yol: bir nesneden (ya da işaretçiden) başlayıp uzaklık ve indekslerle iç nesneye iner.
  struct Place {
    R r;
    int ty = 0;
    bool ptr = false;    // r, ty'ye işaretçi değeri
    bool arrow = false;  // r işaretçi, henüz "->" yazılmadı
    R base, ix;          // son adım "base[ix]" ise parçaları
    bool last = false, plain = false;
  };
  R indexText(std::vector<std::pair<E, i64>> v, i64 es, i64 q) {
    R r;
    bool first = true;
    std::stable_partition(v.begin(), v.end(), [&](auto& p) { return p.second / es >= 0; });
    for (auto& [e, k] : v) {
      const i64 m = k / es;
      R x = value(e, e->size == ps ? 0 : 1);
      if (T.isPtr(x.ty)) x = cast(T.intType(ps, true), x);
      if (m != 1 && m != -1) {
        R y = paren(x, 3);
        y.add(" * ").add(num((u64)(m < 0 ? -m : m), 8, 0));
        y.pr = 3, y.ty = x.ty, x = y;
      }
      if (first && m < 0) {
        R y;
        y.add("-").add(paren(x, 2));
        y.pr = 2, y.ty = x.ty, x = y;
      }
      if (first) r = x;
      else r = paren(r, 4), r.add(m < 0 ? " - " : " + ").add(paren(x, m < 0 ? 3 : 4)), r.pr = 4;
      first = false;
    }
    if (first) return num((u64)q, 8, 2);
    if (q) r = paren(r, 4), r.add(q < 0 ? " - " : " + ").add(num((u64)(q < 0 ? -q : q), 8, 1)), r.pr = 4;
    return r;
  }
  void appendIndex(R& r, const std::vector<std::pair<E, i64>>& v) {
    auto emitTerm = [&](const std::pair<E, i64>& p) {
      const i64 m = p.second;
      R x = value(p.first, p.first->size == ps ? 0 : 1);
      if (T.isPtr(x.ty)) x = cast(T.intType(ps, true), x);
      if (m != 1 && m != -1) {
        R y = paren(x, 3);
        y.add(" * ").add(num((u64)(m < 0 ? -m : m), 8, 0));
        y.pr = 3, y.ty = x.ty, x = y;
      }
      r = paren(r, 4), r.add(m < 0 ? " - " : " + ").add(paren(x, m < 0 ? 3 : 4)), r.pr = 4;
    };
    for (auto& p : v)
      if (p.second >= 0) emitTerm(p);
    for (auto& p : v)
      if (p.second < 0) emitTerm(p);
  }
  const SField* fieldAt(int st, i64 off, int size) const {
    const StructDef& d = T.structs[(size_t)st];
    const SField* r = nullptr;
    for (const SField& q : d.f)
      if (off >= q.off && off < q.off + std::max(q.size, 1)) {
        if (q.off == off && q.size == size) return &q;
        if (!r || q.size > r->size) r = &q;
      }
    return r;
  }
  // size 0: adres isteniyor
  // part: alan istenenden büyükse alanda durur, kalan uzaklığı buraya yazar
  bool descend(Place& p, i64 off, std::vector<std::pair<E, i64>> idx, int size, i64* part = nullptr) {
    for (int guard = 0; guard < 12; guard++) {
      const CType c = T[p.ty];
      if (p.ptr) {
        const i64 es = c.k == CType::Void || c.k == CType::Func ? 0 : szOf(p.ty);
        std::vector<std::pair<E, i64>> outer, rest;
        for (auto& x : idx) (es > 0 && x.second % es == 0 ? outer : rest).push_back(x);
        i64 q = 0;
        if (es > 0) q = fdiv(off, es), off -= q * es;
        if (q && c.k == CType::Struct && T.structs[(size_t)c.st].sdk && T.structs[(size_t)c.st].name.starts_with("IMAGE_") && T.structs[(size_t)c.st].name.find("_HEADER") != std::string::npos && !T.structs[(size_t)c.st].name.starts_with("IMAGE_SECTION")) return false;  // başlığın ötesi başka veridir
        if (es == 0 && (off || !idx.empty() || size) && c.k != CType::Struct) return false;
        if (!rest.empty() && c.k != CType::Struct && c.k != CType::Array) return false;
        if (outer.empty() && q == 0) {
          p.arrow = true;
        } else {
          p.base = paren(p.r, 1), p.ix = indexText(outer, es, q), p.last = true, p.plain = c.k != CType::Struct && c.k != CType::Array;
          p.r = p.base;
          p.r.add("[").add(p.ix).add("]");
        }
        p.ptr = false, idx = rest;
        continue;
      }
      if (size == 0 && off == 0 && idx.empty()) return true;
      switch (c.k) {
        case CType::Array: {
          const i64 es = szOf(c.to);
          if (es <= 0) return false;
          std::vector<std::pair<E, i64>> outer, rest;
          for (auto& x : idx) (x.second % es == 0 ? outer : rest).push_back(x);
          const i64 q = fdiv(off, es);
          if (p.arrow) star(p);
          p.base = p.r, p.ix = indexText(outer, es, q), p.last = true, p.plain = T[c.to].k != CType::Struct && T[c.to].k != CType::Array;
          p.r = paren(p.base, 1);
          p.r.add("[").add(p.ix).add("]");
          off -= q * es, idx = rest, p.ty = c.to;
          break;
        }
        case CType::Struct: {
          const SField* q = fieldAt(c.st, off, size);
          if (!q) return false;
          T.structs[(size_t)c.st].used = true;
          const std::string& sn = T.structs[(size_t)c.st].name;
          const size_t link = sn.find('@');
          if (T.structs[(size_t)c.st].sdk) fieldKey = sn.substr(0, link) + "." + q->name, fieldSt = c.st;
          if (link != sn.npos && p.arrow) {
            if (q->name == sn.substr(link + 1)) {  // bağın kendisi: p->Flink
              off -= q->off, p.ty = q->type, p.last = false;
              break;
            }
            R w;
            w.add(Tok::Func, "CONTAINING_RECORD").add("(").add(p.r).add(", ").add(Tok::Type, sn.substr(0, link)).add(", ").add(Tok::Field, sn.substr(link + 1)).add(")");
            w.pr = 1, p.r = w;
          }
          p.r = paren(p.r, 1);
          p.r.add(p.arrow ? "->" : ".").add(Tok::Field, C ? sanitize(q->name) : q->name);
          p.arrow = false, p.last = false;
          p.r.pr = 1;
          off -= q->off, p.ty = q->type;
          break;
        }
        default:
          if (part && idx.empty() && size > 0 && off >= 0 && off + size <= c.size && (c.k == CType::Int || (c.k == CType::Ptr && !off))) *part = off;
          else if (off || !idx.empty() || c.size != size) return false;
          if (p.arrow) star(p);
          return true;
      }
    }
    return false;
  }
  static void star(Place& p) {
    R q;
    q.add("*").add(paren(p.r, 2));
    q.pr = 2, q.ty = p.r.ty;
    p.r = q, p.arrow = false;
  }
  bool start(const AddrParts& a, Place& p, i64& off) {
    switch (a.kind) {
      case AddrParts::Stack: {
        int k = a.reg;
        if (k < 0) {  // "buf - 4 + i * 4" gibi: en yakın sonraki nesne
          for (size_t i = 0; i < f.frame.size() && k < 0; i++)
            if (f.frame[i].first > a.off && f.frame[i].first - a.off <= 64 && !a.idx.empty()) k = (int)i;
          if (k < 0) return false;
        }
        p.r = mk(Tok::Var, regName[(size_t)k], T.frame[(size_t)k], 1, 0, -2 - k), p.ty = T.frame[(size_t)k];
        off = a.off - f.frame[(size_t)k].first;
        return true;
      }
      case AddrParts::Global: {
        const u64 b = T.globalBase((u64)a.off);
        const int g = T.globalType(b);
        if (g < 0) return false;
        p.r = global(b, g), p.ty = g, off = a.off - (i64)b;
        return true;
      }
      case AddrParts::Ptr: {
        p.r = ex(a.base);
        if (!T.isPtr(p.r.ty)) return false;
        p.ty = T[p.r.ty].to, p.ptr = true, off = a.off;
        return true;
      }
      default: return false;
    }
  }
  // Bayt cinsinden ham adres: "(char*)p + 8 + i * 4"
  R rawAddr(const AddrParts& a, E whole) {
    R r;
    i64 off = a.off;
    auto idx = a.idx;
    switch (a.kind) {
      case AddrParts::Stack: {
        const int k = a.reg;
        if (k >= 0) {
          const bool arr = T[T.frame[(size_t)k]].k == CType::Array;
          R v = mk(Tok::Var, regName[(size_t)k], T.frame[(size_t)k], 1, 0, -2 - k);
          R w;
          if (!arr) w.add("&").add(v), w.pr = 2;
          else w = v;
          const bool bytes = arr && szOf(T[T.frame[(size_t)k]].to) == 1;
          r = bytes ? w : cast(Types::CharP, w);
          off -= f.frame[(size_t)k].first;
        } else {
          auto it = loose.find(a.off);
          if (it == loose.end()) it = loose.emplace(a.off, std::format("stk_{:X}", (u64)std::abs(a.off))).first;
          r = mk(Tok::Var, it->second, Types::CharP, 1), off = 0;
        }
        break;
      }
      case AddrParts::Global: {
        const u64 va = (u64)a.off;
        off = 0;
        if (f.P.functionIndex(va) >= 0) { r = cast(Types::CharP, address(va)); break; }
        R w;
        w.add("&").add(global(va, std::max(T.globalType(va), (int)Types::U1)));
        w.pr = 2;
        if (T.globalType(va) >= 0 && T[T.globalType(va)].k == CType::Array) w = global(va, T.globalType(va));
        r = cast(Types::CharP, w);
        break;
      }
      case AddrParts::Ptr: {
        r = ex(a.base);
        if (T.isPtr(r.ty) && !(szOf(T[r.ty].to) == 1 && T.isInt(T[r.ty].to))) r = cast(Types::CharP, r);
        break;
      }
      default: return intv(whole, 0);
    }
    if (!idx.empty()) appendIndex(r, idx);
    if (off) r = paren(r, 4), r.add(off < 0 ? " - " : " + ").add(num((u64)(off < 0 ? -off : off), 8, 1)), r.pr = 4;
    r.ok = 1;
    return r;
  }
  int accessType(int size, bool flt) const { return size >= 16 ? T.vecType(size, 'i') : flt && size >= 4 ? (size == 4 ? Types::F4 : Types::F8) : T.intType(size, true); }

  std::string fieldKey;  // son ulaşılan Windows yapısı alanı: "STARTUPINFOW.dwFlags"
  int fieldSt = -1;      // o alanın yapısı

  // Bellekteki değer (sol taraf olarak da kullanılabilir)
  // Alanın yalnız bir parçasını okuyan yükleme: r alanın tamamı, part okunan yerin uzaklığı
  bool partial(E e, R& r, i64& part) {
    if (!e->is(Op::Load) || e->size > 8) return false;
    AddrParts a = T.split(e->k[0]);
    Place q;
    i64 off = 0;
    part = -1;
    if (!start(a, q, off) || !descend(q, off, a.idx, e->size, &part) || part < 0 || szOf(q.ty) <= e->size) return false;
    r = q.r;
    r.ty = q.ty, r.ok = okOf(q.ty), r.lv = false, r.castLen = 0;
    if (T.isPtr(r.ty)) r = cast(T.intType(ps, true), r);
    return true;
  }
  R place(E a, int size, bool flt) {
    fieldKey.clear(), fieldSt = -1;
    AddrParts parts = T.split(a);
    Place p;
    i64 off = 0;
    if (start(parts, p, off)) {
      Place q = p;
      if (descend(q, off, parts.idx, size)) {
        q.r.ty = q.ty, q.r.ok = okOf(q.ty), q.r.lv = true;
        return q.r;
      }
      // Alanın bir parçası: *(uint8_t*)&p->alan
    } else if (parts.kind == AddrParts::Global && parts.idx.empty()) {
      const int ty = accessType(size, flt);
      return global((u64)parts.off, ty);
    }
    const int ty = accessType(size, flt);
    R r;
    r.add("*").add(cast(T.ptrTo(ty), rawAddr(parts, a)));
    r.pr = 2, r.ty = ty, r.ok = okOf(ty), r.lv = true;
    return r;
  }
  bool addressLike(E e, AddrParts& a) {
    if (e->size != ps || !(e->is(Op::Add) || e->is(Op::Sub) || e->is(Op::Stack))) return false;
    a = T.split(e);
    if (a.kind == AddrParts::Stack || a.kind == AddrParts::Global) return true;
    if (a.kind != AddrParts::Ptr) return false;
    return exprIsPtr(a.base);
  }
  bool exprIsPtr(E e) {
    if (e->size != ps) return false;
    if (e->is(Op::Var)) return T.isPtr(T.var[(size_t)e->var]);
    if (e->is(Op::Load) || e->is(Op::Call) || e->is(Op::Select)) return T.isPtr(ex(e).ty);
    if (e->is(Op::Intrin)) return !strcmp(e->name, "__end");
    AddrParts a;
    return addressLike(e, a);
  }
  // İşaretçi değeri
  R pointer(E e, const AddrParts& a) {
    Place p;
    i64 off = 0;
    if (start(a, p, off) && descend(p, off, a.idx, 0)) {
      R r;
      if (p.arrow) {
        r = p.r;
      } else if (T[p.ty].k == CType::Array) {
        r = p.r, r.ty = T.ptrTo(T[p.ty].to);
      } else if (p.last && p.plain) {
        r = paren(p.base, 4);
        const bool neg = p.ix.s[0] == '-' && p.ix.pr <= 2;
        if (neg) p.ix.s.erase(0, 1), shift(p.ix, -1);
        r.add(neg ? " - " : " + ").add(paren(p.ix, neg ? 3 : 4));
        r.pr = 4, r.ty = T.ptrTo(p.ty);
      } else {
        r.add("&").add(paren(p.r, 2));
        r.pr = 2, r.ty = T.ptrTo(p.ty);
      }
      r.ok = 1, r.lv = false;
      return r;
    }
    if (a.kind == AddrParts::Global && a.idx.empty()) return address((u64)a.off);
    R r = rawAddr(a, e);
    if (T.isInt(r.ty)) return r;
    r.ty = Types::CharP;
    return r;
  }
  static void shift(R& r, int d) {
    std::vector<CodeToken> k;
    for (CodeToken t : r.tk) {
      if (t.pos == 0 && d < 0) t.len = (u32)((int)t.len + d);
      else t.pos = (u32)((int)t.pos + d);
      if (t.len) k.push_back(t);
    }
    r.tk = std::move(k);
  }

  // ---------------------------------------------------------------- ifadeler
  // Tamsayı değeri. mode 0: alt bitler yeter, 1: işaretsiz değer, 2: işaretli değer
  R intv(E e, int mode) {
    if (e->isC() && !isAddress(e->val, e->size)) return num(e->val, e->size, mode);
    R r = mode == 0 ? low(e) : ex(e);
    if (T.isPtr(r.ty) || T[r.ty].k == CType::Array) r = cast(T.intType(ps, true), r);
    if (T.isFloat(r.ty)) r = bitcast(r, T.intType(e->size, mode != 2));
    if (T.isVec(r.ty)) r = vecToInt(r, e->size);
    if (mode == 1 && !(r.ok & 1)) r = cast(T.intType(e->size, true), r);
    if (mode == 2 && !(r.ok & 2)) r = cast(T.intType(e->size, false), r);
    return r;
  }
  // Tam değer (hangi yorumla olursa olsun) - mode 0 iken üst bitler çöp olamaz
  R value(E e, int mode) {
    R r = intv(e, mode);
    if (!r.ok) r = cast(T.intType(e->size, true), r);
    return r;
  }
  // Yalnız alt bitler gerekiyorsa daraltma dönüşümü yazılmaz
  R low(E e) {
    if (e->is(Op::Extract) && e->aux == 0 && e->size < 4 && e->k[0]->size <= 8) {
      R r = low(e->k[0]);
      if (T.isInt(r.ty)) return r.ok = 0, r;
    }
    return ex(e);
  }
  R bitcast(const R& a, int ty) {
    R r;
    if (a.lv) {
      r.add("*(").add(Tok::Type, T.text(T.ptrTo(ty))).add(")&").add(paren(a, 2));
      r.pr = 2, r.lv = true;
    } else {
      const char* n = T.isFloat(ty) ? (szOf(ty) == 4 ? "asFloat" : "asDouble") : szOf(ty) == 4 ? "asInt32" : "asInt64";
      r.add(Tok::Func, n).add("(").add(a).add(")");
      if (!T.isFloat(ty)) ty = T.intType(szOf(ty), true);
    }
    r.ty = ty, r.ok = okOf(ty);
    return r;
  }
  R fl(E e) {  // ondalık değer
    if (e->isC() && e->size <= 8) return fnum(e->val, e->size);
    if (e->is(Op::Load)) {
      R r = place(e->k[0], e->size, true);
      return T.isFloat(r.ty) ? r : bitcast(r, e->size == 4 ? Types::F4 : Types::F8);
    }
    if (e->is(Op::Extract) && e->k[0]->size >= 16 && e->aux == 0 && e->size >= 4) {
      R v = vec(e->k[0], e->size == 4 ? 's' : 'd');
      return call1(e->size == 4 ? "_mm_cvtss_f32" : "_mm_cvtsd_f64", v, e->size == 4 ? Types::F4 : Types::F8);
    }
    R r = e->is(Op::Select) ? select(e, true) : ex(e);
    if (T.isFloat(r.ty) && szOf(r.ty) == e->size) return r;
    if (T.isPtr(r.ty)) r = cast(T.intType(ps, true), r);
    return bitcast(r, e->size == 4 ? Types::F4 : Types::F8);
  }
  R call1(const char* fn, const R& a, int ty) {
    R r;
    r.add(Tok::Func, fn).add("(").add(a).add(")");
    r.ty = ty, r.ok = okOf(ty);
    return r;
  }
  R widen(R r, int size) {  // 8 baytlık işlemde en az bir işlenen 8 baytlık olmalı
    if (size < 8 || szOf(promote(r.ty)) >= 8) return r;
    return cast(r.ok == 2 || (r.ok == 3 && !T.isUnsigned(promote(r.ty))) ? Types::I8 : Types::U8, r);
  }
  static int precOf(Op o) {
    switch (o) {
      case Op::Mul: case Op::UDiv: case Op::SDiv: case Op::UMod: case Op::SMod: case Op::FMul: case Op::FDiv: return 3;
      case Op::Add: case Op::Sub: case Op::FAdd: case Op::FSub: return 4;
      case Op::Shl: case Op::Shr: case Op::Sar: return 5;
      case Op::And: return 8;
      case Op::Xor: return 9;
      case Op::Or: return 10;
      default: return 1;
    }
  }
  static const char* textOf(Op o) {
    switch (o) {
      case Op::Mul: case Op::FMul: return "*";
      case Op::UDiv: case Op::SDiv: case Op::FDiv: return "/";
      case Op::UMod: case Op::SMod: return "%";
      case Op::Add: case Op::FAdd: return "+";
      case Op::Sub: case Op::FSub: return "-";
      case Op::Shl: return "<<";
      case Op::Shr: case Op::Sar: return ">>";
      case Op::And: return "&";
      case Op::Xor: return "^";
      case Op::Or: return "|";
      default: return "?";
    }
  }
  // Okunurluk için: & | ^ << ile karışan işlemler ayraca alınır
  R side(const R& r, Op o, bool right) const {
    const int p = precOf(o);
    int max = right ? p - 1 : p;
    if (p >= 5) max = std::min(max, r.pr == p && !right && p >= 8 ? p : 3);
    return paren(r, max);
  }
  R binary(Op o, const R& a, const R& b, int size) {
    R r = side(a, o, false);
    // a + (b + c) ayraçsız yazılır; ama parçalardan biri dar ise ayraç kalır: yoksa b ile c tek tek genişler, taşma ve işaret değişir
    const bool flat = (o == Op::Add || o == Op::Mul || o == Op::And || o == Op::Or || o == Op::Xor) && b.pr == precOf(o) && szOf(promote(a.ty)) == szOf(promote(b.ty));
    r.add(" ").add(textOf(o)).add(" ").add(side(b, o, !flat));
    r.pr = precOf(o);
    r.lv = false, r.castLen = 0;
    if (o == Op::Shl || o == Op::Shr || o == Op::Sar) r.ty = promote(a.ty);
    else r.ty = usual(a.ty, b.ty);
    r.ok = szOf(r.ty) == size ? okOf(r.ty) : 0;
    return r;
  }
  bool elemStep(E e, int k, R& r) {  // (p - q) / sizeof
    if (!e->is(Op::Sub) || e->size != ps || !exprIsPtr(e->k[0]) || !exprIsPtr(e->k[1])) return false;
    R a = ex(e->k[0]), b = ex(e->k[1]);
    if (!T.isPtr(a.ty) || !T.isPtr(b.ty) || szOf(T[a.ty].to) != k || szOf(T[b.ty].to) != k) return false;
    r = paren(a, 4);
    r.add(" - ").add(paren(b, 3));
    r.pr = 4, r.ty = T.intType(ps, false), r.ok = 2, r.lv = false;
    return true;
  }

  // Sayısal sabit, diğer işlenenin tipine göre yazılır
  R operand(E e, const R& other, int mode) {
    if (!e->isC() || isAddress(e->val, e->size)) return intv(e, mode);
    const CType& c = T[other.ty];
    if (c.k == CType::Int && e->size <= 2 && (c.sg == CType::Char || c.sg == CType::WChar) && e->size == c.size && printable(e->val))
      return mk(Tok::String, charText((u32)e->val, c.sg == CType::WChar), Types::I4, 3);
    if (mode == 0 && c.k == CType::Int && !T.isUnsigned(other.ty)) return num(e->val, e->size, 2);
    return num(e->val, e->size, mode);
  }

  // -1 ve HKEY_... gibi işaretçi görünümlü sabitler
  R fakePtr(u64 v, int size, int ty) {
    const i64 x = signExt(v, size);
    const std::string& n = T[ty].name;
    if (x == -1 && (n == "HANDLE" || n.empty())) return mk(Tok::Keyword, "INVALID_HANDLE_VALUE", ty, 1);
    if ((i32)x < 0 && (x == (i32)x || size == 4) && (u32)x - 0x80000000u < 6 && (n.empty() || n == "HKEY")) {
      static const char* const k[] = {"HKEY_CLASSES_ROOT", "HKEY_CURRENT_USER", "HKEY_LOCAL_MACHINE", "HKEY_USERS", "HKEY_PERFORMANCE_DATA", "HKEY_CURRENT_CONFIG"};
      return mk(Tok::Keyword, k[(u32)x - 0x80000000u], ty, 1);
    }
    return cast(ty, x < 0 && x > -4096 ? num(v, size, 2) : num(v, size, 0, v > 9));
  }
  R compare(E e) {
    E x = e->k[0], y = e->k[1];
    Op o = e->op;
    if (o == Op::FEq || o == Op::FNe || o == Op::FLt || o == Op::FLe) {
      R a = fl(x), b = fl(y);
      const char* t = o == Op::FEq ? " == " : o == Op::FNe ? " != " : o == Op::FLt ? " < " : " <= ";
      R r = paren(a, o == Op::FEq || o == Op::FNe ? 6 : 5);
      r.add(t).add(paren(b, o == Op::FEq || o == Op::FNe ? 6 : 5));
      return done(r, o == Op::FEq || o == Op::FNe ? 7 : 6);
    }
    const char* t = "";
    if (x->isC() && !y->isC()) {  // 5 < a  ->  a > 5
      std::swap(x, y);
      t = o == Op::Eq ? " == " : o == Op::Ne ? " != " : o == Op::ULt || o == Op::SLt ? " > " : " >= ";
    } else {
      t = o == Op::Eq ? " == " : o == Op::Ne ? " != " : o == Op::ULt || o == Op::SLt ? " < " : " <= ";
    }
    const int size = x->size;
    R a, b;
    if (size >= 16) {
      R q = call1("_mm_movemask_epi8", callv("_mm_cmpeq_epi8", {vec(x, 'i'), vec(y, 'i')}, Types::V16), Types::I4);
      q.add(o == Op::Ne ? " != " : " == ").add(num(0xFFFF, 4, 1));
      return done(q, 7);
    }
    const bool eq = o == Op::Eq || o == Op::Ne;
    if (eq)
      if (auto n = namedFor(x, y)) {
        R r = paren(x->is(Op::Call) ? ex(x) : intv(x, 0), 6);
        r.add(t).add(paren(*n, 6));
        return done(r, 7);
      }
    R rx = ex(x), ry = y->isC() ? R{} : ex(y);
    const bool px = T.isPtr(rx.ty), py = !y->isC() && T.isPtr(ry.ty);
    if (px && (py || (y->isC() && (y->val == 0 || isAddress(y->val, y->size) || (eq && signExt(y->val, size) == -1))))) {
      a = rx, b = y->isC() ? (!y->val ? mk(Tok::Keyword, "NULL", Types::VoidP, 1) : isAddress(y->val, y->size) ? address(y->val) : fakePtr(y->val, size, rx.ty)) : ry;
      if (!eq && y->isC() && !y->val) {
        if (o == Op::SLt || o == Op::SLe) a = cast(T.intType(size, false), a);
        b = mk(Tok::Number, "0");
      }
    } else if (eq) {
      a = intv(x, 0);
      if (size < 4 || !a.ok) {
        a = value(x, 0);
        b = y->isC() ? operand(y, a, a.ok & 1 ? 1 : 2) : value(y, 0);
        if (!(a.ok & b.ok)) {
          if (!(a.ok & 1)) a = cast(T.intType(size, true), a);
          if (!(b.ok & 1)) b = y->isC() ? num(y->val, size, 1) : cast(T.intType(size, true), b);
        }
      } else {
        b = operand(y, a, 0);
        if (size == 8 && szOf(promote(a.ty)) < 8 && szOf(promote(b.ty)) < 8 && !(a.ok & b.ok)) a = widen(a, 8);
      }
    } else {
      const int m = o == Op::ULt || o == Op::ULe ? 1 : 2;
      a = intv(x, m);
      b = operand(y, a, m);
      if (m == 2 && T.isUnsigned(usual(a.ty, b.ty))) {  // işaretsize dönüşüm karşılaştırmayı bozar
        if (T.isUnsigned(promote(a.ty)) && a.ok != 3 + (b.ok == 3 ? 0 : 1)) a = cast(T.intType(szOf(a.ty), false), a);
        if (T.isUnsigned(promote(b.ty)) && !y->isC()) b = cast(T.intType(szOf(b.ty), false), b);
      }
    }
    R r = paren(a, eq ? 6 : 5);
    r.add(t).add(paren(b, eq ? 6 : 5));
    return done(r, eq ? 7 : 6);
  }
  R done(R r, int pr, int ty = Types::I4, u8 ok = 3) const {
    r.pr = pr, r.ty = ty, r.ok = ok, r.lv = false, r.castLen = 0;
    return r;
  }
  R notOf(const R& a) const {
    R r;
    r.add("!").add(paren(a, 2));
    return done(r, 2);
  }
  // Koşul olarak: if (p), while (*s), if (!ok)
  R cond(E e) {
    switch (e->op) {
      case Op::Ne: case Op::Eq:
        if (e->k[1]->isC(0) && e->k[0]->size <= 8 && !namedFor(e->k[0], e->k[1])) {
          R a = ex(e->k[0]);
          const CType& c = T[a.ty];
          const bool shortForm = c.k == CType::Ptr || (c.k == CType::Int && (c.sg == CType::Bool || c.sg == CType::Char || c.sg == CType::WChar) && a.ok) || (e->k[0]->is(Op::And) && a.ok && c.k == CType::Int) || (e->k[0]->is(Op::Call) && c.name != "HRESULT" && c.name != "LSTATUS" && c.name != "NTSTATUS") ||
                                 c.name == "BOOL" || isBool(e->k[0]);
          if (shortForm) return e->is(Op::Ne) ? a : notOf(a);
        }
        return compare(e);
      case Op::LNot: return notOf(cond(e->k[0]));
      case Op::LAnd: case Op::LOr: {
        const int p = e->is(Op::LAnd) ? 11 : 12;
        auto mixed = [&](const R& q) { return (p == 12 && q.pr == 11) || (q.pr >= 8 && q.pr <= 10); };
        R r = paren(cond(e->k[0]), p);
        if (mixed(r)) r = paren(r, 1);
        R b = paren(cond(e->k[1]), p);
        if (mixed(b)) b = paren(b, 1);
        r.add(p == 11 ? " && " : " || ").add(b);
        return done(r, p);
      }
      case Op::ZExt: return isBool(e->k[0]) || e->k[0]->size == 1 ? cond(e->k[0]) : ex(e);
      default: {
        R r = ex(e);
        if (!r.ok && T.isInt(r.ty)) r = cast(T.intType(e->size, true), r);
        return r;
      }
    }
  }
  R select(E e, bool flt) {
    // !(v & 1) ? a : b  ->  v & 1 ? b : a
    if (E c0 = e->k[0]; c0->is(Op::LNot) || (c0->is(Op::Eq) && c0->k[1]->isC(0) && c0->k[0]->is(Op::And) && c0->k[0]->size <= 8)) {
      E q = f.raw(e->op, e->size, 3);
      q->k[0] = c0->is(Op::LNot) ? c0->k[0] : f.bin(Op::Ne, 1, c0->k[0], c0->k[1]), q->k[1] = e->k[2], q->k[2] = e->k[1];
      return select(q, flt);
    }
    R c = paren(cond(e->k[0]), 12);
    if (c.pr >= 8 && c.pr <= 10) c = paren(c, 1);
    R a, b;
    if (flt) {
      a = fl(e->k[1]), b = fl(e->k[2]);
    } else if (e->size >= 16) {
      a = vec(e->k[1], 'i'), b = vec(e->k[2], 'i');
    } else {
      E x = e->k[1], y = e->k[2];
      R rx = x->isC() ? R{} : ex(x), ry = y->isC() ? R{} : ex(y);
      const bool px = (!x->isC() && T.isPtr(rx.ty)) || (x->isC() && isAddress(x->val, x->size)), py = (!y->isC() && T.isPtr(ry.ty)) || (y->isC() && isAddress(y->val, y->size));
      if ((!x->isC() && T.isFloat(rx.ty)) || (!y->isC() && T.isFloat(ry.ty))) return select(e, true);
      if (px || py) {
        auto one = [&](E q, bool p, const R& r, int want) { return p ? (q->isC() ? address(q->val) : r) : q->isC(0) ? mk(Tok::Keyword, "NULL", want, 1) : cast(want, intv(q, 0)); };
        const int want = px ? (x->isC() ? address(x->val).ty : rx.ty) : (y->isC() ? address(y->val).ty : ry.ty);
        a = one(x, px, rx, want), b = one(y, py, ry, want);
        R r = c;
        r.add(" ? ").add(paren(a, 12)).add(" : ").add(paren(b, 13));
        return done(r, 13, want, 1);
      }
      a = value(x, 0);
      b = operand(y, a, 0);
      if (!b.ok) b = value(y, 0);
      if (x->isC() && !y->isC()) a = operand(x, b, 0);
      if (e->size < 4 && !(a.ok & b.ok)) {
        a = x->isC() ? num(x->val, x->size, 1) : intv(x, 1), b = y->isC() ? num(y->val, y->size, 1) : intv(y, 1);
      }
      if (e->size == 8 && szOf(usual(a.ty, b.ty)) < 8 && !(a.ok & b.ok)) a = widen(a, 8);
    }
    R r = c;
    r.add(" ? ").add(paren(a, 12)).add(" : ").add(paren(b, 13));
    const int ty = flt ? a.ty : e->size >= 16 ? a.ty : usual(a.ty, b.ty);
    u8 ok = 1;
    if (T.isInt(ty)) ok = szOf(ty) == e->size ? okOf(ty) : (u8)(a.ok & b.ok);
    return done(r, 13, ty, ok);
  }

  // ---------------------------------------------------------------- 128 / 256 bit
  R callv(const std::string& fn, const std::vector<R>& a, int ty) {
    R r;
    r.add(Tok::Func, fn).add("(");
    for (size_t i = 0; i < a.size(); i++) {
      if (i) r.add(", ");
      r.add(a[i]);
    }
    r.add(")");
    r.ty = ty, r.ok = okOf(ty);
    return r;
  }
  R vecCast(const R& a, char k) {
    const CType& c = T[a.ty];
    if (c.k != CType::Vec) return a;
    const char from = c.sg == 1 ? 's' : c.sg == 2 ? 'd' : 'i';
    if (from == k) return a;
    const std::string w = c.size == 32 ? "_mm256_cast" : "_mm_cast";
    const std::string in = c.size == 32 ? "si256" : "si128";
    auto nm = [&](char x) { return x == 's' ? std::string("ps") : x == 'd' ? std::string("pd") : in; };
    return callv(w + nm(from) + "_" + nm(k), {a}, T.vecType(c.size, k));
  }
  R vec(E e, char k) {
    const int z = e->size;
    const std::string p = z == 32 ? "_mm256_" : "_mm_", si = z == 32 ? "si256" : "si128";
    const int I = T.vecType(z, 'i');
    if (e->isC()) {
      if (!e->val && !e->hi) return callv(p + (k == 's' ? "setzero_ps" : k == 'd' ? "setzero_pd" : "setzero_" + si), {}, T.vecType(z, k));
      auto lit = [&](u64 v) { return mk(Tok::Number, std::format("0x{:X}{}", v, v > INT64_MAX ? "ull" : ""), Types::I8); };
      if (z == 16) {  // yinelenen ya da küçük parçalar: _mm_set1_ps(1.0f), _mm_setr_epi32(0, 1, 2, 3)
        const u32 w[4] = {(u32)e->val, (u32)(e->val >> 32), (u32)e->hi, (u32)(e->hi >> 32)};
        const bool all8 = e->val == e->hi, all4 = all8 && w[0] == w[1];
        if (k == 's' && all4) return callv("_mm_set1_ps", {fnum(w[0], 4)}, T.vecType(16, 's'));
        if (k == 's' && !C) return callv("_mm_setr_ps", {fnum(w[0], 4), fnum(w[1], 4), fnum(w[2], 4), fnum(w[3], 4)}, T.vecType(16, 's'));
        if (k == 'd' && all8) return callv("_mm_set1_pd", {fnum(e->val, 8)}, T.vecType(16, 'd'));
        if (k == 'd' && !C) return callv("_mm_setr_pd", {fnum(e->val, 8), fnum(e->hi, 8)}, T.vecType(16, 'd'));
        if (k == 'i') {
          const bool all2 = all4 && (w[0] & 0xFFFF) == w[0] >> 16, all1 = all2 && (w[0] & 0xFF) == (w[0] >> 8 & 0xFF);
          if (all1 && w[0] != ~0u) return callv("_mm_set1_epi8", {num(w[0] & 0xFF, 1, 0)}, I);
          if (all2 && w[0] != ~0u) return callv("_mm_set1_epi16", {num(w[0] & 0xFFFF, 2, 0)}, I);
          if (all4) return callv("_mm_set1_epi32", {num(w[0], 4, 0)}, I);
          auto small = [](u32 v) { return (i32)v > -0x10000 && (i32)v < 0x10000; };
          if (small(w[0]) && small(w[1]) && small(w[2]) && small(w[3]) && !(all8 && !w[1])) return callv("_mm_setr_epi32", {num(w[0], 4, 0), num(w[1], 4, 0), num(w[2], 4, 0), num(w[3], 4, 0)}, I);
          if (all8) return callv("_mm_set1_epi64x", {num(e->val, 8, 0)}, I);
        }
      }
      if (z == 32) return vecCast(callv("_mm256_set_epi64x", {lit(0), lit(0), lit(e->hi), lit(e->val)}, I), k);
      return vecCast(callv("_mm_set_epi64x", {lit(e->hi), lit(e->val)}, I), k);
    }
    R r;
    switch (e->op) {
      case Op::And: case Op::Or: case Op::Xor: {
        const char m = k == 'i' && !(isVecKind(e->k[0], 's') || isVecKind(e->k[1], 's')) ? 'i' : k == 'i' ? 's' : k;
        const std::string suf = m == 's' ? "ps" : m == 'd' ? "pd" : si;
        E a = e->k[0], b = e->k[1];
        if (e->is(Op::And) && b->is(Op::Not)) std::swap(a, b);
        if (e->is(Op::And) && a->is(Op::Not)) r = callv(p + "andnot_" + suf, {vec(a->k[0], m), vec(b, m)}, T.vecType(z, m));
        else r = callv(p + (e->is(Op::And) ? "and_" : e->is(Op::Or) ? "or_" : "xor_") + suf, {vec(a, m), vec(b, m)}, T.vecType(z, m));
        break;
      }
      case Op::Not: r = callv(p + "xor_" + si, {vec(e->k[0], 'i'), callv(p + "set1_epi32", {num(maskOf(4), 4, 2)}, I)}, I); break;
      case Op::ZExt: {
        E a = e->k[0];
        if (a->size == 16) { r = callv("_mm256_zextsi128_si256", {vec(a, 'i')}, I); break; }
        if (a->size == 8 && a->is(Op::Extract) && !a->aux && a->k[0]->size == 16) {  // movq xmm, xmm
          r = callv("_mm_move_epi64", {vec(a->k[0], 'i')}, Types::V16);
          if (z == 32) r = callv("_mm256_zextsi128_si256", {r}, I);
          break;
        }
        R x = ex(a);
        if (T.isFloat(x.ty)) r = callv(szOf(x.ty) == 4 ? "_mm_set_ss" : "_mm_set_sd", {x}, T.vecType(16, szOf(x.ty) == 4 ? 's' : 'd'));
        else r = callv(a->size == 8 ? "_mm_cvtsi64_si128" : "_mm_cvtsi32_si128", {intv(a, a->size < 4 ? 1 : 0)}, Types::V16);
        if (z == 32) r = callv("_mm256_zextsi128_si256", {vecCast(r, 'i')}, I);
        break;
      }
      case Op::Concat:
        if (z == 32) r = callv("_mm256_set_m128i", {vec(e->k[0], 'i'), vec(e->k[1], 'i')}, I);
        else r = callv("_mm_set_epi64x", {intv(e->k[0], 0), intv(e->k[1], 0)}, I);
        break;
      case Op::Insert: {
        E b = e->k[0], v = e->k[1];
        if (v->size == 16) { r = callv("_mm256_inserti128_si256", {vec(b, 'i'), vec(v, 'i'), num(e->aux / 16, 4, 1)}, I); break; }
        R x = ex(v);
        if (T.isFloat(x.ty) && e->aux == 0 && z == 16) {
          const bool s = v->size == 4;
          r = callv(s ? "_mm_move_ss" : "_mm_move_sd", {vec(b, s ? 's' : 'd'), callv(s ? "_mm_set_ss" : "_mm_set_sd", {x}, T.vecType(16, s ? 's' : 'd'))}, T.vecType(16, s ? 's' : 'd'));
          break;
        }
        const char* n = v->size == 8 ? "insert_epi64" : v->size == 4 ? "insert_epi32" : v->size == 2 ? "insert_epi16" : "insert_epi8";
        r = callv(p + n, {vec(b, 'i'), intv(v, 0), num((u64)(e->aux / v->size), 4, 1)}, I);
        break;
      }
      case Op::Extract: {  // 256 -> 128, 512 -> 256 / 128
        const int w = e->k[0]->size, i = e->aux / z;
        if (z >= 16 && w > z) {
          const char* low = w == 32 ? "_mm256_castsi256_si128" : z == 32 ? "_mm512_castsi512_si256" : "_mm512_castsi512_si128";
          const char* part = w == 32 ? "_mm256_extracti128_si256" : z == 32 ? "_mm512_extracti64x4_epi64" : "_mm512_extracti32x4_epi32";
          R v = vec(e->k[0], 'i');
          r = i ? callv(part, {v, num((u64)i, 4, 1)}, I) : callv(low, {v}, I);
          break;
        }
        r = z >= 16 ? callv("__part", {vec(e->k[0], 'i'), num((u64)e->aux, 4, 1)}, I) : ex(e);
        break;
      }
      case Op::Load: {
        AddrParts a = T.split(e->k[0]);
        Place q;
        i64 off = 0;
        if (a.kind == AddrParts::Stack && start(a, q, off) && descend(q, off, a.idx, z)) {
          r = q.r, r.ty = q.ty, r.lv = true;
          break;
        }
        R ad = pointerTo(e->k[0]);
        if (k == 's' || k == 'd') {
          r = callv(p + (k == 's' ? "loadu_ps" : "loadu_pd"), {castPtr(ad, k == 's' ? Types::F4 : Types::F8)}, T.vecType(z, k));
        } else {
          r = callv(p + "loadu_" + si, {castPtr(ad, I)}, I);
        }
        break;
      }
      case Op::Select: r = select(e, false); break;
      case Op::Undef: r = callv(p + "undefined_" + si, {}, I); break;
      default: r = ex(e);
    }
    return vecCast(r, k);
  }
  bool isVecKind(E e, char k) {
    if (e->is(Op::Var)) return T[T.var[(size_t)e->var]].sg == (k == 's' ? 1 : 2);
    if (e->is(Op::Call)) return e->call->sig.retType == (k == 's' ? "__m128" : "__m128d");
    if (e->is(Op::Select)) return isVecKind(e->k[1], k) || isVecKind(e->k[2], k);
    if (e->is(Op::Intrin)) return vecKind(e->name, true) == k;
    return false;
  }
  R castPtr(const R& p, int to) {
    if (T.isPtr(p.ty) && T.same(T[p.ty].to, to)) return p;
    return cast(T.ptrTo(to), p);
  }
  R pointerTo(E a) {  // adresin işaretçi değeri
    AddrParts p;
    if (addressLike(a, p)) return pointer(a, p);
    return ex(a);
  }
  // Vektör değerinin alt parçası tamsayı olarak
  R vecToInt(const R& v, int size) {
    if (size == 8) return callv("_mm_cvtsi128_si64", {vecCast(v, 'i')}, Types::I8);
    return callv("_mm_cvtsi128_si32", {vecCast(v, 'i')}, Types::I4);
  }
  static char vecKind(std::string_view n, bool result) {
    const size_t us = n.rfind('_');
    std::string_view last = n.substr(us + 1);
    auto of = [](std::string_view s) { return s.starts_with("ps") || s == "ss" ? 's' : s.starts_with("pd") || s == "sd" ? 'd' : 'i'; };
    const size_t c = n.find("cvt");
    if (c == n.npos) return of(last);
    if (result) return of(last);
    std::string_view a = n.substr(c + 3, us - c - 3);  // cvtepi32_ps -> epi32
    if (a.starts_with("t")) a = a.substr(1);
    return of(a);
  }

  // ---------------------------------------------------------------- çağrılar
  R argument(E e, int ty) {
    R r = as(e, ty);
    return r.pr > 13 ? paren(r, 13) : r;
  }
  std::string apiName(i32 import) const {
    const Import& i = f.I.imports[(size_t)import];
    std::string s = demangle(i.name);
    if (i.byOrdinal && (i.name.empty() || i.name[0] == '#')) {
      std::string d = i.dll.substr(0, i.dll.rfind('.'));
      s = d + "_" + (i.name.size() > 1 ? i.name.substr(1) : "0");
    }
    return s;
  }
  // ---------------------------------------------------------------- adlı sabitler
  std::unordered_map<int, std::pair<std::string, int>> kindOf;  // değişken -> (API, parametre sırası; -1 dönüş değeri)
  std::string calleeName(const CallInfo& ci) const { return ci.import >= 0 ? apiName(ci.import) : ci.func ? f.P.symbol(ci.func) : ""; }
  static E bare(E e) {
    while ((e->is(Op::Extract) && !e->aux) || e->is(Op::ZExt) || e->is(Op::SExt)) e = e->k[0];
    return e;
  }
  void findKinds() {
    if (C) return;
    auto look = [&](E x) {
      walk(x, [&](E e) {
        if (!e->is(Op::Call)) return;
        const std::string n = calleeName(*e->call);
        if (n.empty()) return;
        for (u32 i = e->call->indirect; i < e->n; i++) {
          E a = bare(e->k[i]);
          if (a->is(Op::Var) && constantKind(n, (int)(i - e->call->indirect))) kindOf.try_emplace(a->var, n, (int)(i - e->call->indirect));
        }
      });
    };
    for (auto& b : f.bl) {
      for (Stmt* s : b.st) {
        if (s->dead) continue;
        look(s->e), look(s->addr);
        if (s->dst >= 0 && s->e->is(Op::Call))
          if (const std::string n = calleeName(*s->e->call); !n.empty() && constantKind(n, -1)) kindOf.try_emplace(s->dst, n, -1);
      }
      look(b.cond);
    }
    if (scopeTypes() || scopeDebug())
      for (size_t v = 0; v < T.var.size(); v++)
        if (isEnum(T.var[v])) kindOf[(int)v] = {T[T.var[v]].name, kEnumParam};
  }
  static bool isEnum(const std::string& type) { return findEnum(type) != nullptr; }
  bool isEnum(int ty) const { return !C && ty >= 0 && T[ty].k == CType::Int && isEnum(T[ty].name); }
  std::optional<R> named(E e, const std::string& api, int param) {
    if (C || api.empty()) return {};
    if (e->isC()) {
      const std::string s = constantName(api, param, e->val);
      if (s.empty()) return {};
      R r;
      for (size_t i = 0; i < s.size();) {
        const size_t p = s.find(" | ", i), n = p == s.npos ? s.size() : p;
        r.add(isdigit((unsigned char)s[i]) ? Tok::Number : Tok::Keyword, s.substr(i, n - i));
        if (p != s.npos) r.add(" | ");
        i = p == s.npos ? s.size() : p + 3;
      }
      if (r.tk.size() == 1) r.tk[0].ref = e->val, r.tk[0].var = e->size;
      return done(r, s.find(" | ") == s.npos ? 1 : 10, T.intType(e->size, true));
    }
    if (e->is(Op::Select) && (e->k[1]->isC() || e->k[2]->isC())) {
      auto a = named(e->k[1], api, param), b = named(e->k[2], api, param);
      if (!a && !b) return {};
      if (!a) a = intv(e->k[1], 0);
      if (!b) b = intv(e->k[2], 0);
      R r = paren(cond(e->k[0]), 12);
      r.add(" ? ").add(paren(*a, 13)).add(" : ").add(paren(*b, 13));
      return done(r, 13, T.intType(e->size, true));
    }
    if (e->is(Op::Or) && e->k[1]->isC() && constantKind(api, param) != 'e') {
      auto b = named(e->k[1], api, param);
      if (!b) return {};
      R r = paren(intv(e->k[0], 0), 10);
      r.add(" | ").add(*b);
      return done(r, 10, T.intType(e->size, true));
    }
    return {};
  }
  // x == 183 -> x == ERROR_ALREADY_EXISTS
  std::optional<R> namedFor(E x, E c) {
    if (C || !c->isC()) return {};
    x = bare(x);
    std::pair<std::string, int> k;
    if (x->is(Op::Var)) {
      auto it = kindOf.find(x->var);
      if (it == kindOf.end()) return {};
      k = it->second;
    } else if (x->is(Op::Call)) {
      k = {calleeName(*x->call), -1};
    } else if (x->is(Op::Load) && x->size <= 8) {
      place(x->k[0], x->size, false);
      if (fieldKey.empty()) return {};
      k = {fieldKey, 0};
    } else {
      return {};
    }
    if (constantKind(k.first, k.second) != 'e' && k.second != kEnumParam) return {};
    return named(c, k.first, k.second);
  }

  // attr & 2 -> attr & FILE_ATTRIBUTE_HIDDEN
  std::optional<R> flagFor(E x, E c) {
    if (C || !c->isC()) return {};
    x = bare(x);
    std::pair<std::string, int> k;
    if (x->is(Op::Var)) {
      auto it = kindOf.find(x->var);
      if (it == kindOf.end()) return {};
      k = it->second;
      if (k.second == -1 && constantKind(k.first, -2)) k.second = -2;
    } else if (x->is(Op::Call)) {
      k = {calleeName(*x->call), -2};
    } else if (x->is(Op::Load) && x->size <= 8) {
      place(x->k[0], x->size, false);
      if (fieldKey.empty()) return {};
      k = {fieldKey, 0};
    } else {
      return {};
    }
    return constantKind(k.first, k.second) == 'f' ? named(c, k.first, k.second) : std::nullopt;
  }
  R sizeofText(size_t region, bool count = false) const {
    R r;
    r.add(count ? Tok::Func : Tok::Keyword, count ? "_countof" : "sizeof").add("(").add(Tok::Var, regName[region], 0, -2 - (int)region).add(")");
    r.pr = 1, r.ty = T.intType(ps, true), r.ok = 3;
    return r;
  }
  // "off" yığın yerinde başlayan nesne
  int regionStart(i64 off) const {
    const int r = T.region(off);
    return r >= 0 && f.frame[(size_t)r].first == off ? r : -1;
  }

  std::map<u64, CallUse> callUses;
  R call(E e) {
    const CallInfo& ci = *e->call;
    const std::string api = C ? "" : calleeName(ci);
    const u32 base = ci.indirect;
    R r;
    if (ci.import >= 0) {
      r.add(Tok::Func, apiName(ci.import), f.I.imports[(size_t)ci.import].iat);
      r.tk.back().at = ci.at;
    } else if (ci.func && !ci.name.empty() && !f.I.contains(ci.func, 1)) {  // görüntü dışındaki API
      r.add(Tok::Func, ci.name, ci.func);
      r.tk.back().at = ci.at;
    } else if (ci.func) {
      const std::string n = funcName(ci.func);
      calleeSig[ci.func] = &ci;
      r.add(Tok::Func, n, ci.func);
      r.tk.back().at = ci.at;
    } else if (base) {
      R t = ex(e->k[0]);
      if (C) {  // hedefin tipi yazılmalı
        R q;
        q.add("((").add(Tok::Type, protoText(ci, "*", e)).add(")").add(paren(T.isPtr(t.ty) ? t : cast(Types::VoidP, t), 2)).add(")");
        r = q;
      } else if (T.isPtr(t.ty) || t.pr == 1) {
        r = paren(t, 1);
        r.lv = false;
      } else {
        r.add("(").add(t).add(")");
      }
      if (!r.tk.empty() && !r.tk[0].at) r.tk[0].at = ci.at;
    } else {
      r.add(Tok::Func, "bilinmeyen_hedef");
      r.tk.back().at = ci.at;
    }
    const std::string callName = r.s;
    r.add("(");
    std::map<u32, R> lens;  // boy parametreleri: sizeof(buf)
    if (!C)
      for (u32 i = base; i < e->n && i - base < ci.sig.params.size(); i++) {
        const ParamInfo& p = ci.sig.params[i - base];
        const u32 at = base + (u32)std::max<int>(p.lenArg, 0);
        if (!p.lenMul || p.lenArg < 0 || p.lenPtr || at >= e->n || !e->k[i]->is(Op::Stack) || !e->k[at]->isC()) continue;
        const int k = regionStart((i64)e->k[i]->val);
        if (k < 0 || (i64)(e->k[at]->val * p.lenMul) != szOf(T.frame[(size_t)k])) continue;
        const CType& t = T[T.frame[(size_t)k]];
        if (p.lenMul == 1) lens.insert_or_assign(at, sizeofText((size_t)k));
        else if (t.k == CType::Array && szOf(t.to) == (int)p.lenMul) lens.insert_or_assign(at, sizeofText((size_t)k, true));
      }
    CallUse use;
    use.at = ci.at, use.func = ci.func, use.import = ci.import, use.tail = ci.tail, use.name = api.empty() ? callName : api;
    size_t mark = 0;
    auto note = [&](u32 i) {
      if (C) return;
      CallUse::Arg a;
      a.text = r.s.substr(mark);
      E x = e->k[i];
      while (x->is(Op::ZExt) || x->is(Op::SExt)) x = x->k[0];
      if (x->isC()) a.value = x->val, a.known = true;
      use.args.push_back(std::move(a));
    };
    for (u32 i = base; i < e->n; i++) {
      if (i > base) note(i - 1), r.add(", ");
      mark = r.s.size();
      if (C && i == base + 1 && thisCall(ci.sig)) r.add("0, ");
      if (auto it = lens.find(i); it != lens.end()) { r.add(it->second); continue; }
      const ParamInfo* p = i - base < ci.sig.params.size() ? &ci.sig.params[i - base] : nullptr;
      int ty = -1;
      if (p && !p->code.empty() && ApiParam::sizeOfCode(p->code, f.x64) == e->k[i]->size) ty = p->code[0] == 'p' && p->code.size() > 1 && p->code[1] == 'z' ? (int)Types::VoidP : T.fromCode(p->code, p->code[0] == 'z' ? p->type : "");
      else if (p && p->isFloat) ty = e->k[i]->size == 4 ? Types::F4 : Types::F8;
      std::optional<R> own;
      if (!C && p && isEnum(p->type)) own = named(e->k[i], p->type, kEnumParam);
      const bool skipOpt = (api == "setsockopt" || api == "getsockopt") && (i - base) == 2 && base + 1 < e->n && !(e->k[base + 1]->isC() && e->k[base + 1]->val == 0xFFFF);
      if (own) r.add(paren(*own, 13));
      else if (auto n = skipOpt ? std::nullopt : named(e->k[i], api, (int)(i - base))) r.add(paren(*n, 13));
      else if (!C && p && p->code == "b4" && e->k[i]->isC() && e->k[i]->val <= 1) r.add(Tok::Keyword, e->k[i]->val ? "TRUE" : "FALSE");
      else r.add(argument(e->k[i], ty));
    }
    if (!C) {
      if (e->n > base) note(e->n - 1);
      callUses[ci.at] = std::move(use);  // aynı çağrı birden çok kez yazılabilir: sonuncusu geçerli
    }
    if (C && e->n == base + 1 && thisCall(ci.sig)) r.add(", 0");
    r.add(")");
    r.pr = 1, r.lv = false;
    if (e->size) {
      if (!ci.sig.retCode.empty() && ApiParam::sizeOfCode(ci.sig.retCode, f.x64) == e->size) r.ty = T.fromCode(ci.sig.retCode, ci.sig.retType);
      else if (ci.sig.retFloat && e->size <= 8) r.ty = e->size == 4 ? Types::F4 : Types::F8;
      else r.ty = e->size >= 16 ? T.vecType(e->size, 'i') : T.intType(e->size, e->size < 4);
    } else {
      r.ty = Types::VoidT;
    }
    r.ok = okOf(r.ty);
    return r;
  }
  std::string protoText(const CallInfo& ci, const std::string& nm, E e) const {
    const Signature& g = ci.sig;
    auto t = [&](int size, bool flt) { return T.text(size >= 16 ? T.vecType(size, 'i') : flt ? (size == 4 ? Types::F4 : Types::F8) : T.intType(size, true)); };
    std::string s = e->size ? t(e->size, g.retFloat) : "void";
    static const std::map<char, const char*> cv = {{'s', "__stdcall "}, {'t', "__fastcall "}, {'f', "__fastcall "}, {'c', "__cdecl "}};
    s += " (";
    if (auto it = cv.find(g.conv); it != cv.end() && !f.x64) s += it->second;
    s += nm + ")(";
    const u32 base = ci.indirect;
    for (u32 i = base; i < e->n; i++) {
      const bool fp = i - base < g.params.size() && g.params[i - base].isFloat;
      s += (i > base ? ", " : "") + t(std::max<int>(e->k[i]->size, 1), fp);
      if (i == base && thisCall(g)) s += ", int";
    }
    if (e->n == base) s += "void";
    return s + ")";
  }

  R intrin(E e) {
    const std::string_view n = e->name;
    const int z = e->size;
    if (n.starts_with("__asm:")) {
      R r;
      r.add(Tok::Keyword, "__asm").add(" { ").add(Tok::Text, n.substr(6)).add(" }");
      r.ty = Types::VoidT;
      return r;
    }
    if (n == "__asm_out") return mk(Tok::Func, "__asm_out()", T.intType(std::min(z, 8), true), 1);
    if (!C && T.teb >= 0 && e->n && e->k[0]->isC() && n.starts_with(f.x64 ? "__readgs" : "__readfs")) {  // iş parçacığı ve süreç blokları
      const i64 off = (i64)e->k[0]->val;
      if (z == ps && off == (f.x64 ? 0x60 : 0x30)) return mk(Tok::Func, "NtCurrentPeb()", T.ptrTo(T.peb), 1);
      if (z == ps && off == (f.x64 ? 0x30 : 0x18)) return mk(Tok::Func, "NtCurrentTeb()", T.ptrTo(T.teb), 1);
      Place p;
      p.r = mk(Tok::Func, "NtCurrentTeb()", T.ptrTo(T.teb), 1), p.ty = T.teb, p.ptr = true;
      if (descend(p, off, {}, z)) {
        p.r.ty = p.ty, p.r.ok = okOf(p.ty);
        return p.r;
      }
    }
    if (n.starts_with("__str_") || n.starts_with("__wstr_")) {  // std::string üyeleri
      const bool w = n[2] == 'w', data = n.ends_with("_data");
      AddrParts a = T.split(e->k[0]);
      Place p;
      i64 off = 0;
      R r;
      if (start(a, p, off) && descend(p, off, a.idx, 0) && T[p.ty].k == CType::Struct && T.structs[(size_t)T[p.ty].st].name.rfind("std::", 0) == 0) {
        r = paren(p.r, 1);
        r.add(p.arrow ? "->" : ".");
      } else {
        R x = ex(e->k[0]), q;
        q.add("(").add(Tok::Type, w ? "std::wstring" : "std::string").add("*)").add(paren(x, 2));
        q.pr = 2;
        r = paren(q, 1);
        r.add("->");
      }
      if (e->n == 2) {  // atama
        if (r.s.ends_with("->")) r = R{}, r.add("*").add(paren(as(e->k[0], T.ptrTo(T.fromCode("z1", w ? "std::wstring" : "std::string"))), 2));
        else r.s.pop_back();
        r.add(" = ").add(ex(e->k[1]));
        return done(r, 14, Types::VoidT, 1);
      }
      r.add(Tok::Func, data ? "c_str()" : w ? "~wstring()" : "~string()");
      return done(r, 1, data ? (w ? (int)Types::WCharP : (int)Types::CharP) : (int)Types::VoidT, 1);
    }
    if (n == "__lit" || n == "__wlit") {
      const auto& t = f.lits[(size_t)e->k[0]->val];
      return mk(Tok::String, (t.second ? "L\"" : "\"") + cEscape(t.first) + "\"", t.second ? Types::WCharP : Types::CharP, 1);
    }
    if (n == "strlen" || n == "wcslen" || n == "strcpy" || n == "wcscpy" || n == "strcmp" || n == "wcscmp") {
      const bool w = n[0] == 'w';
      std::vector<R> a;
      for (u32 i = 0; i < e->n; i++) a.push_back(e->k[i]->isC() ? as(e->k[i], w ? Types::WCharP : Types::CharP) : castPtr(ex(e->k[i]), w ? Types::WCharT : Types::CharT));
      R r = callv(std::string(n), a, n.ends_with("cmp") ? T.intType(4, false) : z ? T.intType(ps, true) : (int)Types::VoidT);
      return r;
    }
    if (n.starts_with("_mm")) {
      std::vector<R> a;
      const char k = vecKind(n, false);
      for (u32 i = 0; i < e->n; i++) {
        E x = e->k[i];
        const bool set1 = n.find("set1_") != n.npos;
        if (x->size >= 16) a.push_back(vec(x, k));
        else if (set1 && k != 'i') a.push_back(fl(x));
        else a.push_back(intv(x, 0));
      }
      const bool cmp = n.find("_cmp_p") != n.npos;
      if (cmp && a.size() == 3) a[2] = mk(Tok::Number, std::to_string(e->k[2]->val & 31));
      const int ty = z >= 16 ? T.vecType(z, vecKind(n, true)) : T.intType(z ? z : 4, n.find("crc32") != n.npos);
      R r = callv(std::string(n), a, z ? ty : (int)Types::VoidT);
      if (z && z < 16 && n.find("movemask") != n.npos) r.ok = 3;
      return r;
    }
    static const std::map<std::string_view, std::string_view> fl4 = {{"llrintf", "llrintf"}, {"floorf", "floorf"}, {"ceilf", "ceilf"}, {"truncf", "truncf"}, {"rintf", "rintf"}, {"fmaf", "fmaf"}};
    if (n == "__dtoul") return cast(T.intType(8, true), fl(e->k[0]));
    if (fl4.count(n) || mathIntrin(n) || n == "llrint") {
      std::vector<R> a;
      for (u32 i = 0; i < e->n; i++) a.push_back(n == "ldexp" && i == 1 ? intv(e->k[i], 2) : fl(e->k[i]));
      const bool in = n.starts_with("llrint");
      return callv(std::string(n), a, in ? Types::I8 : z == 4 ? Types::F4 : Types::F8);
    }
    if (n == "memcpy" || n == "memcmp") {
      R r = callv(std::string(n), {argument(e->k[0], Types::VoidP), argument(e->k[1], Types::VoidP), intv(e->k[2], 1)}, z ? Types::I4 : Types::VoidT);
      return r;
    }
    if (n.starts_with("__stos")) {
      const int k = n.back() == 'b' ? 1 : n.back() == 'w' ? 2 : n.back() == 'd' ? 4 : 8;
      if (e->k[1]->isC(0) || k == 1) {
        R c = intv(e->k[2], 1);
        if (const int q = !C && e->k[0]->is(Op::Stack) && e->k[2]->isC() ? regionStart((i64)e->k[0]->val) : -1; q >= 0 && szOf(T.frame[(size_t)q]) == (i64)e->k[2]->val * k) {
          c = sizeofText((size_t)q);
        } else if (k > 1) {
          if (e->k[2]->isC()) c = num(e->k[2]->val * (u64)k, ps, 1);
          else c = paren(c, 3), c.add(std::format(" * {}", k)), c.pr = 3;
        }
        return callv("memset", {argument(e->k[0], Types::VoidP), intv(e->k[1], 0), c}, Types::VoidT);
      }
      const int el = T.intType(k, true);
      return callv(std::string(n), {argument(e->k[0], T.ptrTo(el)), intv(e->k[1], 0), intv(e->k[2], 1)}, Types::VoidT);
    }
    if (n == "__unordered") {
      R a = fl(e->k[0]), r = callv("isnan", {a}, Types::I4);
      if (!sameExpr(e->k[0], e->k[1])) r.add(" || ").add(callv("isnan", {fl(e->k[1])}, Types::I4)), r.pr = 12;
      r.ok = 3;
      return r;
    }
    if (n == "__end") {  // dizinin bitişi: arr + sayı
      R b = ex(e->k[0]);
      const i64 off = (i64)e->k[1]->val, es = T.isPtr(b.ty) ? szOf(T[b.ty].to) : 0;
      if (es <= 0 || off % es) b = cast(Types::CharP, b);
      const int ty = b.ty;
      b = paren(b, 4);
      b.add(" + ").add(num((u64)(es > 0 && off % es == 0 ? off / es : off), 8, 1));
      return done(b, 4, ty, 1);
    }
    std::vector<R> a;
    const bool lock = n.starts_with("_Interlocked") || n.starts_with("_interlocked");
    for (u32 i = 0; i < e->n; i++) {
      if (lock && i == 0) a.push_back(argument(e->k[0], T.ptrTo(T.intType(n.starts_with("_interlockedbit") ? (n.ends_with("64") ? 8 : 4) : z, false))));
      else if (e->k[i]->size >= 16) a.push_back(vec(e->k[i], 'i'));
      else a.push_back(exprIsPtr(e->k[i]) ? pointerTo(e->k[i]) : intv(e->k[i], 0));
    }
    int ty = z >= 16 ? T.vecType(z, 'i') : !z ? (int)Types::VoidT : T.intType(z, !lock);
    if (n == "__va_start") ty = Types::CharP;
    R r = callv(C && n.ends_with("_overflow") ? std::format("{}{}", n, e->k[0]->size * 8) : std::string(n), a, ty);
    if (n == "__va_start") r = mk(Tok::Var, "args", Types::CharP, 1), usesVa = true;
    if (n.starts_with("_interlockedbit") || n.ends_with("_overflow") || n == "__parity") r.ok = 3;
    return r;
  }
  bool usesVa = false;

  // ---------------------------------------------------------------- genel ifade
  // Bir satır yazılırken aynı alt ifade defalarca sorulur (işaretçi mi, hangi alan, değeri ne). Sonuç en dıştaki ifade
  // bitene kadar saklanır: yoksa süre iç içe geçen her düzeyde katlanır, karıştırılmış kodda yazma bitmez.
  struct Known {
    R r;
    std::string key;  // yazarken ulaşılan alan (fieldKey); st -2: hiçbir alana bakılmadı
    int st = -2;
  };
  std::unordered_map<E, Known> known;
  int nesting = 0;
  R ex(E e) {
    if (e->is(Op::Const) || e->is(Op::Var)) return expr(e);
    if (const auto it = known.find(e); it != known.end()) {
      if (it->second.st != -2) fieldKey = it->second.key, fieldSt = it->second.st;
      return it->second.r;
    }
    struct Level {
      Printer& p;
      Level(Printer& q) : p(q) { p.nesting++; }
      ~Level() { if (!--p.nesting) p.known.clear(); }
    } level(*this);
    std::string key = std::move(fieldKey);
    const int st = fieldSt;
    fieldKey.clear(), fieldSt = -2;
    Known k{expr(e)};
    if (fieldSt == -2) fieldKey = std::move(key), fieldSt = st;
    else k.key = fieldKey, k.st = fieldSt;
    if (nesting > 1) known.emplace(e, k);
    return std::move(k.r);
  }
  R expr(E e) {
    const int z = e->size;
    switch (e->op) {
      case Op::Const:
        if (z >= 16) return vec(e, 'i');
        if (isAddress(e->val, z)) return address(e->val);
        return num(e->val, z, 0);
      case Op::Var: {
        const int ty = T.var[(size_t)e->var];
        R r = mk(Tok::Var, name[(size_t)e->var], ty, nonneg[(size_t)e->var] ? (u8)3 : okOf(ty), 0, e->var);
        r.lv = true;
        return r;
      }
      case Op::Undef: {
        if (z >= 16) return vec(e, 'i');
        R r = mk(Tok::Number, "0");
        r.add(" ").add(Tok::Comment, "/* belirsiz */");
        return r;
      }
      case Op::Stack: {
        AddrParts a = T.split(e);
        return pointer(e, a);
      }
      case Op::Load: {
        if (e->k[0]->isC())
          if (int i = f.P.importIndex(e->k[0]->val); i >= 0) return mk(Tok::Func, apiName(i), Types::FuncP, 1, e->k[0]->val);
        if (z >= 16) return vec(e, 'i');
        R r;
        i64 part = 0;
        if (partial(e, r, part)) {  // 8 baytlık alanın alt yarısı: (uint32_t)p->alan
          if (part) {
            const int w = szOf(r.ty);
            if (!T.isUnsigned(r.ty)) r = cast(T.intType(w, true), r);
            r = paren(r, 5);
            r.add(" >> ").add(num((u64)part * 8, 4, 1));
            r = done(r, 5, T.intType(w, true), 1);
          }
          return cast(T.intType(z, true), r);
        }
        return place(e->k[0], z, false);
      }
      case Op::Neg: case Op::Not: {
        if (z >= 16) return vec(e, 'i');
        R a = intv(e->k[0], 0);
        if (z == 8) a = widen(a, 8);
        R r;
        r.add(e->is(Op::Neg) ? "-" : "~").add(paren(a, a.s[0] == '-' ? 1 : 2));
        r.pr = 2, r.ty = promote(a.ty), r.ok = szOf(r.ty) == z ? okOf(r.ty) : 0;
        return r;
      }
      case Op::LNot: return notOf(cond(e->k[0]));
      case Op::ZExt: {
        if (z >= 16) return vec(e, 'i');
        R r = intv(e->k[0], 1);
        r.ok = 3;
        return r;
      }
      case Op::SExt: {
        R r = intv(e->k[0], 2);
        r.ok = r.ok == 3 ? 3 : 2;
        return r;
      }
      case Op::Extract: return extract(e);
      case Op::Bswap: return callv(z == 8 ? "_byteswap_uint64" : z == 4 ? "_byteswap_ulong" : "_byteswap_ushort", {intv(e->k[0], 0)}, T.intType(z, true));
      case Op::FNeg: {
        R r;
        r.add("-").add(paren(fl(e->k[0]), 1));
        return done(r, 2, z == 4 ? Types::F4 : Types::F8, 1);
      }
      case Op::FAbs: return callv(z == 4 ? "fabsf" : "fabs", {fl(e->k[0])}, z == 4 ? Types::F4 : Types::F8);
      case Op::FSqrt: return callv(z == 4 ? "sqrtf" : "sqrt", {fl(e->k[0])}, z == 4 ? Types::F4 : Types::F8);
      case Op::I2F: case Op::U2F: return cast(z == 4 ? Types::F4 : Types::F8, intv(e->k[0], e->is(Op::I2F) ? 2 : 1));
      case Op::F2I: return cast(T.intType(z, false), fl(e->k[0]));
      case Op::F2F: return cast(z == 4 ? Types::F4 : Types::F8, fl(e->k[0]));
      case Op::Add: case Op::Sub: return sum(e);
      case Op::Mul: case Op::And: case Op::Or: case Op::Xor: {
        if (z >= 16) return vec(e, 'i');
        const bool bits = !e->is(Op::Mul);
        E x = e->k[0], y = e->k[1];
        const bool k = y->isC() && !isAddress(y->val, y->size);
        if (e->is(Op::And) && k && x->is(Op::Extract) && !x->aux && x->k[0]->size <= 8) x = x->k[0];  // maske zaten daraltır
        R a;
        i64 part = 0;
        if (!e->is(Op::And) || !k || !partial(x, a, part) || part || !T.isInt(a.ty)) a = intv(x, 0);
        R b = k ? num(y->val, z, bits ? 1 : 0, bits) : intv(y, 0);
        if (e->is(Op::And) && k)
          if (auto q = flagFor(x, y)) q->ok = b.ok, q->ty = b.ty, b = *q;
        if (z == 8 && szOf(usual(a.ty, b.ty)) < 8) {
          if (e->is(Op::And) && k && b.ok == 3 && a.ok) {}  // dar maske
          else if (bits && (a.ok & b.ok)) {}                // ikisi de tam değer
          else a = widen(a, 8);
        }
        R r = binary(e->op, a, b, z);
        if (bits) {
          u8 ok = e->is(Op::And) && k ? (u8)(b.ok == 3 ? 3 : 1) : (u8)(a.ok & b.ok);
          if (szOf(r.ty) != z) r.ok = ok;
          else if (e->is(Op::And) && k && b.ok == 3) r.ok = 3;
        }
        return r;
      }
      case Op::MulHU: case Op::MulHS: {
        const bool u = e->is(Op::MulHU);
        if (z == 8) return callv(u ? "__umulh" : "__mulh", {intv(e->k[0], u ? 1 : 2), intv(e->k[1], u ? 1 : 2)}, T.intType(8, u));
        R a = cast(T.intType(8, u), intv(e->k[0], u ? 1 : 2));
        R r = paren(a, 3);
        r.add(" * ").add(paren(intv(e->k[1], u ? 1 : 2), 2));
        R q;
        q.add("(").add(r).add(std::format(") >> {}", z * 8));
        q.pr = 5;
        return cast(T.intType(z, u), q);
      }
      case Op::UDiv: case Op::UMod: {
        R a = intv(e->k[0], 1), b = operand(e->k[1], a, 1);
        R r = binary(e->op, a, b, z);
        r.ok = 1 | (szOf(r.ty) == z ? 0 : 2);
        if (!T.isUnsigned(r.ty)) r.ok = 3;
        return r;
      }
      case Op::SDiv: case Op::SMod: {
        R q;
        if (e->is(Op::SDiv) && e->k[1]->isC() && e->k[1]->val < 4096 && elemStep(e->k[0], (int)e->k[1]->val, q)) return q;
        R a = intv(e->k[0], 2), b = operand(e->k[1], a, 2);
        if (T.isUnsigned(usual(a.ty, b.ty))) {
          if (T.isUnsigned(promote(a.ty))) a = cast(T.intType(szOf(a.ty), false), a);
          if (T.isUnsigned(promote(b.ty))) b = cast(T.intType(szOf(b.ty), false), b);
        }
        R r = binary(e->op, a, b, z);
        r.ok = 2;
        return r;
      }
      case Op::Shl: {
        R a = widen(intv(e->k[0], 0), z);
        return binary(Op::Shl, a, intv(e->k[1], 1), z);
      }
      case Op::Shr: {
        R a = intv(e->k[0], 1);
        if (T.isInt(a.ty) && z == 8 && szOf(promote(a.ty)) < 8 && !(e->k[1]->isC() && e->k[1]->val < 32)) a = widen(a, 8);
        if (z == 4 && !T.isUnsigned(promote(a.ty)) && a.ok != 3) a = cast(Types::U4, a);
        R r = binary(Op::Shr, a, intv(e->k[1], 1), z);
        r.ok = e->k[1]->isC() && e->k[1]->val ? 3 : 1;
        return r;
      }
      case Op::Sar: {
        R q;
        if (e->k[1]->isC() && e->k[1]->val < 12 && elemStep(e->k[0], 1 << e->k[1]->val, q)) return q;
        R a = intv(e->k[0], 2);
        if (T.isUnsigned(promote(a.ty)) && a.ok != 3) a = cast(T.intType(std::max(z, 4), false), a);
        if (z == 8 && szOf(promote(a.ty)) < 8 && !(e->k[1]->isC() && e->k[1]->val < 32)) a = widen(a, 8);
        R r = binary(Op::Sar, a, intv(e->k[1], 1), z);
        r.ok = 2;
        return r;
      }
      case Op::Rol: case Op::Ror: {
        const std::string n = std::string(e->is(Op::Rol) ? "_rotl" : "_rotr") + (z == 8 ? "64" : z == 2 ? "16" : z == 1 ? "8" : "");
        return callv(n, {intv(e->k[0], 0), intv(e->k[1], 1)}, T.intType(z, true));
      }
      case Op::Concat: {
        if (z >= 16) return vec(e, 'i');
        R hi = intv(e->k[0], 0), lo = intv(e->k[1], 1);
        if (z == 8) hi = cast(Types::U8, hi);
        R r = binary(Op::Shl, hi, num((u64)z * 4, 4, 1), z);
        r = binary(Op::Or, r, lo, z);
        r.ok = z == 8 ? 1 : z == 4 ? 2 : (hi.ok & 1 ? 1 : 0);
        return r;
      }
      case Op::Insert: {
        if (z >= 16) return vec(e, 'i');
        const int off = e->aux * 8, vs = e->k[1]->size;
        const u64 m = maskOf(z) & ~(maskOf(vs) << off);
        R a = intv(e->k[0], 0);
        if (z == 8) a = widen(a, 8);
        a = binary(Op::And, a, num(m, z, 1, true), z);
        R b = intv(e->k[1], 1);
        if (off) {
          if (z == 8) b = widen(b, 8);
          b = binary(Op::Shl, b, num((u64)off, 4, 1), z);
        }
        R r = binary(Op::Or, a, b, z);
        if (szOf(r.ty) != z) r.ok = 1;
        return r;
      }
      case Op::Eq: case Op::Ne: case Op::ULt: case Op::ULe: case Op::SLt: case Op::SLe: case Op::FEq: case Op::FNe: case Op::FLt: case Op::FLe: return compare(e);
      case Op::LAnd: case Op::LOr: return cond(e);
      case Op::FAdd: case Op::FSub: case Op::FMul: case Op::FDiv: {
        R a = fl(e->k[0]), b = fl(e->k[1]);
        const bool neg = e->is(Op::FAdd) && e->k[1]->isC() && !b.s.empty() && b.s[0] == '-';
        if (neg) b = fnum(e->k[1]->val ^ (z == 4 ? 0x80000000ull : 1ull << 63), z);  // a + -1.0 -> a - 1.0
        R r = paren(a, precOf(e->op));
        r.add(" ").add(neg ? "-" : textOf(e->op)).add(" ").add(paren(b, precOf(e->op) - 1));
        return done(r, precOf(e->op), z == 4 ? Types::F4 : Types::F8, 1);
      }
      case Op::Select: return select(e, false);
      case Op::Call: return call(e);
      case Op::Intrin: return intrin(e);
      case Op::Result: return mk(Tok::Func, std::format("__sonuc{}()", e->aux + 2), e->call->sig.more[e->aux].isFloat ? (z == 4 ? Types::F4 : Types::F8) : T.intType(z, false), 1);
      case Op::Tuple: {
        R r;
        r.add("{");
        for (u32 i = 0; i < e->n; i++) {
          const int ty = !i ? T.ret : i <= T.more.size() ? T.more[i - 1] : -1;
          r.add(i ? ", " : "").add(ty >= 0 ? as(e->k[i], ty) : ex(e->k[i]));
        }
        return std::move(r.add("}"));
      }
      case Op::Flags: case Op::Cond: {
        R r;
        r.add(Tok::Func, e->is(Op::Cond) ? std::format("__cond{:X}", e->aux) : std::format("__flags{}", e->aux)).add("(");
        for (u32 i = 0; i < e->n; i++) {
          if (i) r.add(", ");
          r.add(ex(e->k[i]));
        }
        r.add(")");
        out.asmLines++;
        return r;
      }
      default: return mk(Tok::Text, "?");
    }
  }
  std::set<std::string> wide;  // kullanılan 128 bitlik bölmeler
  R extract(E e) {
    const int z = e->size, off = e->aux;
    E a = e->k[0];
    if (a->size == 16 && z == 8 && !off && (a->is(Op::UDiv) || a->is(Op::UMod) || a->is(Op::SDiv) || a->is(Op::SMod)) && a->k[0]->is(Op::Concat)) {  // 128 / 64 bölme
      const bool sg = a->is(Op::SDiv) || a->is(Op::SMod), div = a->is(Op::SDiv) || a->is(Op::UDiv);
      E d = a->k[1];
      if (d->isC() || (d->is(sg ? Op::SExt : Op::ZExt) && d->k[0]->size == 8)) {
        const int I = T.intType(8, !sg);
        const std::string n = std::format("{}{}128", sg ? "" : "u", div ? "div" : "mod");
        wide.insert(n);
        return callv(n, {intv(a->k[0]->k[0], sg ? 2 : 1), intv(a->k[0]->k[1], 1), d->isC() ? num(d->val, 8, sg ? 2 : 1) : intv(d->k[0], sg ? 2 : 1)}, I);
      }
    }
    if (a->size >= 16) {
      if (z >= 16) return vec(e, 'i');
      if (a->is(Op::Var) || !f.x64) {
        R v = vec(a, 'i');
        if (a->is(Op::Var)) v = ex(a);
        if (v.lv && (off || !f.x64)) {
          const int el = T.intType(z, true);
          R r;
          r.add("((").add(Tok::Type, T.text(T.ptrTo(el))).add(")&").add(paren(v, 2)).add(std::format(")[{}]", off / z));
          r.ty = el, r.ok = 1, r.lv = true;
          return r;
        }
      }
      R v = vec(a, 'i');
      if (!off && z == 8) return callv("_mm_cvtsi128_si64", {v}, Types::I8);
      if (!off && z == 4) return callv("_mm_cvtsi128_si32", {v}, Types::I4);
      const char* n = z == 8 ? "_mm_extract_epi64" : z == 4 ? "_mm_extract_epi32" : z == 2 ? "_mm_extract_epi16" : "_mm_extract_epi8";
      R r = callv(n, {v, num((u64)(off / z), 4, 1)}, z == 8 ? Types::I8 : Types::I4);
      r.ok = z < 4 ? 1 : 2;
      return r;
    }
    R r = intv(a, 0);
    const bool u = z < 4 || T.isUnsigned(r.ty);
    if (off) {
      if (a->size == 8) r = widen(r, 8);
      r = binary(Op::Shr, r, num((u64)off * 8, 4, 1), a->size);
    }
    return cast(T.intType(z, u), r);
  }
  // "p - q + n": iki işaretçinin bayt farkı
  bool pointerDiff(E e, R& r) {
    std::vector<std::pair<E, i64>> tm;
    i64 c = 0;
    flattenAddr(e, 1, tm, c);
    if (ps == 4) c = (i32)c;
    int p = -1, q = -1;
    for (size_t i = 0; i < tm.size(); i++) {
      if (tm[i].second == 1 && p < 0 && exprIsPtr(tm[i].first)) p = (int)i;
      else if (tm[i].second == -1 && q < 0 && exprIsPtr(tm[i].first)) q = (int)i;
    }
    if (p < 0 || q < 0) return false;
    R a = ex(tm[(size_t)p].first), b = ex(tm[(size_t)q].first);
    if (!T.isPtr(a.ty) || !T.isPtr(b.ty)) return false;
    auto bytes = [&](const R& x) { return szOf(T[x.ty].to) == 1 && T.isInt(T[x.ty].to); };
    if (!bytes(a) || !bytes(b)) a = cast(Types::CharP, a), b = cast(Types::CharP, b);
    r = paren(a, 4);
    r.add(" - ").add(paren(b, 3));
    std::vector<std::pair<E, i64>> rest;
    for (size_t i = 0; i < tm.size(); i++)
      if ((int)i != p && (int)i != q) rest.push_back(tm[i]);
    if (!rest.empty()) appendIndex(r, rest);
    if (c) r.add(c < 0 ? " - " : " + ").add(num((u64)(c < 0 ? -c : c), 8, 1));
    r = done(r, 4, T.intType(ps, false), 2);
    return true;
  }
  R sum(E e) {
    const int z = e->size;
    if (z >= 16) return vec(e, 'i');
    AddrParts ap;
    if (z == ps) {
      R df;
      if (pointerDiff(e, df)) return df;
      if (addressLike(e, ap)) return pointer(e, ap);
    }
    if (E q = e->k[1]; e->is(Op::Add) && (q->is(Op::Add) || q->is(Op::Sub)) && q->size == z) {  // a + (-1 - b) -> a - 1 - b
      E lead = q->k[0];
      while ((lead->is(Op::Add) || lead->is(Op::Sub)) && lead->size == z) lead = lead->k[0];
      if (lead->is(Op::Neg) || (lead->isC() && signExt(lead->val, z) < 0 && !isAddress(lead->val, z))) return sum(f.bin(q->op, z, f.bin(Op::Add, z, e->k[0], q->k[0]), q->k[1]));
    }
    R a = intv(e->k[0], 0);
    E y = e->k[1];
    bool minus = e->is(Op::Sub);
    R b;
    if (y->isC() && !isAddress(y->val, z)) {
      i64 s = signExt(y->val, z);
      if (s < 0 && s != INT64_MIN && !minus) minus = true, s = -s;
      b = num((u64)s, z, s < 0 ? 2 : 1);
    } else if (!minus && y->is(Op::Neg)) {
      minus = true;
      b = intv(y->k[0], 0);
    } else {
      b = intv(y, 0);
    }
    if (e->k[0]->isC() && minus && !isAddress(e->k[0]->val, z)) a = num(e->k[0]->val, z, 0);
    if (z == 8 && szOf(usual(a.ty, b.ty)) < 8) {
      if (e->k[0]->isC()) b = widen(b, 8);
      else a = widen(a, 8);
    }
    return binary(minus ? Op::Sub : Op::Add, a, b, z);
  }

  // İfadeyi verilen tipte bir yere konacak biçimde yazar (ty < 0: bilinmiyor)
  R as(E e, int ty) {
    if (ty < 0) {
      if (e->size >= 16) return vec(e, 'i');
      R r = ex(e);
      if (T.isInt(r.ty) && !r.ok) r = cast(T.intType(e->size, true), r);
      return r;
    }
    const CType d = T[ty];
    if (d.k == CType::Float && e->size == d.size) return fl(e);
    if (d.k == CType::Vec) return vec(e, d.sg == 1 ? 's' : d.sg == 2 ? 'd' : 'i');
    if (isEnum(ty) && e->size <= 8)
      if (auto n = named(e, d.name, kEnumParam)) return *n;
    if (e->isC() && e->size <= 8) {
      if (d.k == CType::Ptr) {
        if (!e->val) return mk(Tok::Keyword, "NULL", ty, 1);
        if (!isAddress(e->val, e->size)) return fakePtr(e->val, e->size, ty);
        if (const CType& q = T[d.to]; q.k == CType::Int && (q.sg == CType::Char || q.sg == CType::WChar))
          if (auto t = textAt(e, q.sg == CType::WChar)) return *t;
        R r = address(e->val);
        if (T.isPtr(r.ty) && d.to != Types::VoidT && T[r.ty].to != Types::VoidT && !T.same(T[r.ty].to, d.to) && !(szOf(d.to) == 1 && szOf(T[r.ty].to) == 1)) r = cast(ty, r);
        return r;
      }
      if (d.k == CType::Int) {
        if (isAddress(e->val, e->size)) return cast(ty, address(e->val));
        if (d.sg == CType::Bool && d.name.empty() && !C && e->val <= 1) return mk(Tok::Keyword, e->val ? "true" : "false", ty);
        if ((d.sg == CType::Char || d.sg == CType::WChar) && d.size == e->size && printable(e->val)) {
          R q = mk(Tok::String, charText((u32)e->val, d.sg == CType::WChar), Types::I4, 3, e->val, e->size);
          return q;
        }
        const bool neg = signExt(e->val, e->size) < 0;
        return num(e->val, e->size, T.isUnsigned(ty) ? (neg && e->size >= 4 && e->val == maskOf(e->size) ? 0 : 1) : 2);
      }
    }
    if (d.k == CType::Int && d.size == e->size && e->size == 4 && e->is(Op::Extract) && !e->aux && e->k[0]->size == 8)  // (int)strlen(s)
      if (R q = intv(e->k[0], 0); T.isInt(q.ty)) return cast(ty, q);
    if (R q; d.k == CType::Int && d.size == e->size && e->size == 4 && e->is(Op::Load)) {  // (int)msg.wParam
      i64 part = 0;
      if (partial(e, q, part) && !part && T.isInt(q.ty)) return cast(ty, q);
    }
    R r = d.k == CType::Int && e->size < 4 ? low(e) : ex(e);
    if (d.k == CType::Ptr) {
      if (T.isPtr(r.ty)) {
        const int a = T[r.ty].to;
        if (a == Types::VoidT || d.to == Types::VoidT || a == Types::FuncT || d.to == Types::FuncT || T.same(a, d.to) || (szOf(a) == 1 && szOf(d.to) == 1 && T.isInt(a) && T.isInt(d.to))) return r;
        return cast(ty, r);
      }
      if (T.isFloat(r.ty)) r = bitcast(r, T.intType(ps, true));
      return cast(ty, r);
    }
    if (d.k == CType::Int) {
      if (T.isPtr(r.ty)) return cast(ty, r);
      if (T.isFloat(r.ty)) return bitcast(r, T.intType(e->size, T.isUnsigned(ty)));
      if (T.isVec(r.ty)) return vecToInt(r, e->size);
      if (e->size == 8 && r.ok == 0) r = cast(T.intType(8, true), r);
      // Daha geniş C tipinde değer: gizli daraltma yalnız 1-2 baytta
      if (szOf(r.ty) > e->size && e->size >= 4) r = cast(ty, r);
    }
    return r;
  }

  // ---------------------------------------------------------------- deyimler
  struct Line {
    R r;
    u64 va;
    int ind;
  };
  void emit(int ind, const R& r, u64 va) {
    CodeLine l;
    l.text = std::string((size_t)ind * 2, ' ') + r.s;
    l.tokens = r.tk;
    for (auto& t : l.tokens) t.pos += (u32)ind * 2;
    l.va = va;
    out.lines.push_back(std::move(l));
  }
  void emit(int ind, const std::string& s, u64 va = 0) {
    R r;
    r.add(s);
    emit(ind, r, va);
  }

  static bool compoundOp(Op o) {
    switch (o) {
      case Op::Add: case Op::Sub: case Op::Mul: case Op::And: case Op::Or: case Op::Xor: case Op::Shl: case Op::Shr: case Op::Sar: case Op::UDiv: case Op::SDiv: case Op::UMod: case Op::SMod:
      case Op::FAdd: case Op::FSub: case Op::FMul: case Op::FDiv: return true;
      default: return false;
    }
  }
  static bool commutes(Op o) { return o == Op::Add || o == Op::Mul || o == Op::And || o == Op::Or || o == Op::Xor || o == Op::FAdd || o == Op::FMul; }
  // "lv = lv op x" -> "lv op= x"; self: ifadenin hedefle aynı olup olmadığı
  template <class Fn>
  bool compound(const R& lv, E e, Fn self, R& r) {
    if (!compoundOp(e->op) || e->size > 8) return false;
    E x = e->k[0], y = e->k[1];
    if (!self(x)) {
      if (!commutes(e->op) || !self(y)) return false;
      std::swap(x, y);
    }
    const CType& c = T[lv.ty];
    const bool flt = e->is(Op::FAdd) || e->is(Op::FSub) || e->is(Op::FMul) || e->is(Op::FDiv);
    if (flt) {
      if (c.k != CType::Float) return false;
      r = paren(lv, 2);
      r.add(" ").add(textOf(e->op)).add("= ").add(fl(y));
      return r.pr = 14, true;
    }
    Op o = e->op;
    if (c.k == CType::Ptr) {
      if (o != Op::Add && o != Op::Sub) return false;
      const i64 es = szOf(c.to);
      if (es <= 0 || c.to == Types::VoidT) return false;
      std::vector<std::pair<E, i64>> tm;
      i64 k = 0;
      flattenAddr(y, o == Op::Sub ? -1 : 1, tm, k);
      if (ps == 4) k = (i32)k;
      if (k % es) return false;
      for (auto& t : tm)
        if (t.second % es || exprIsPtr(t.first)) return false;
      if (tm.empty() && (k == es || k == -es)) {
        r = paren(lv, 1);
        r.add(k > 0 ? "++" : "--");
        return r.pr = 1, true;
      }
      const bool neg = tm.empty() ? k < 0 : tm[0].second < 0;
      if (neg) {
        k = -k;
        for (auto& t : tm) t.second = -t.second;
      }
      r = paren(lv, 2);
      r.add(neg ? " -= " : " += ").add(indexText(tm, es, k / es));
      return r.pr = 14, true;
    }
    if (c.k != CType::Int || c.sg == CType::Bool) return false;
    int mode = 0;
    if (o == Op::Shr || o == Op::UDiv || o == Op::UMod) {
      if (!T.isUnsigned(lv.ty)) return false;
      mode = 1;
    }
    if (o == Op::Sar || o == Op::SDiv || o == Op::SMod) {
      if (T.isUnsigned(lv.ty)) return false;
      mode = 2;
    }
    if (o == Op::Shl) mode = 1;
    if (o == Op::Sar) mode = 1;
    R b;
    const bool bits = o == Op::And || o == Op::Or || o == Op::Xor;
    if (y->isC() && !isAddress(y->val, y->size)) {
      i64 s = signExt(y->val, y->size);
      if (o == Op::Add && s < 0 && s > INT32_MIN) o = Op::Sub, s = -s;
      if ((o == Op::Add || o == Op::Sub) && s == 1) {
        r = paren(lv, 1);
        r.add(o == Op::Add ? "++" : "--");
        return r.pr = 1, true;
      }
      b = bits ? num(y->val, y->size, 1, true) : num((u64)s, y->size, mode == 1 ? 1 : s < 0 ? 2 : 1);
    } else {
      b = intv(y, mode);
      if (mode == 2 && T.isUnsigned(usual(lv.ty, b.ty))) b = cast(T.intType(std::max(4, szOf(b.ty)), false), b);
    }
    r = paren(lv, 2);
    r.add(" ").add(textOf(o)).add("= ").add(b);
    return r.pr = 14, true;
  }

  R assign(const Stmt* s, bool decl) {
    const int d = s->dst;
    const int ty = T.var[(size_t)d];
    R lv = mk(Tok::Var, name[(size_t)d], ty, okOf(ty), 0, d);
    R r;
    if (!decl && compound(lv, s->e, [&](E x) { return x->is(Op::Var) && x->var == d; }, r)) return r;
    r = R{};
    if (decl) r = type(ty, name[(size_t)d]), r.tk.back().var = d, fixVar(r, d);
    else r = lv;
    std::optional<R> nm;
    if (auto it = kindOf.find(d); it != kindOf.end() && s->e->size <= 8) nm = named(s->e, it->second.first, it->second.second);
    r.add(" = ").add(nm ? *nm : as(s->e, ty));
    r.pr = 14;
    return r;
  }
  static void fixVar(R& r, int v) {
    for (auto& t : r.tk)
      if (t.kind == Tok::Var) t.var = v;
  }
  bool isGuid(int ty) const {
    const CType& c = T[ty];
    if (c.k != CType::Struct || c.size != 16) return false;
    const StructDef& d = T.structs[(size_t)c.st];
    return d.sdk && d.f.size() == 4 && d.f[0].name == "Data1" && d.f[3].name == "Data4";
  }
  // Adres bir GUID'i gösteriyorsa onun yazılışı: "clsid", "*riid", "p->iid", "arr[1]"
  bool guidAt(E addr, R& r) {
    AddrParts a = T.split(addr);
    Place q;
    i64 off = 0;
    if (!start(a, q, off) || !descend(q, off, a.idx, 0)) return false;
    for (int i = 0; i < 4 && !isGuid(q.ty); i++) {  // dizinin ya da yapının başındaki GUID
      const CType c = T[q.ty];
      if (c.k == CType::Array) {
        if (q.arrow) star(q);
        q.r = paren(q.r, 1), q.r.add("[0]"), q.ty = c.to;
      } else if (c.k == CType::Struct) {
        const SField* m = fieldAt(c.st, 0, 16);
        if (!m || m->off || m->size < 16) return false;
        T.structs[(size_t)c.st].used = true;
        q.r = paren(q.r, 1), q.r.add(q.arrow ? "->" : ".").add(Tok::Field, m->name), q.arrow = false, q.ty = m->type;
      } else {
        return false;
      }
      q.r.pr = 1;
    }
    if (!isGuid(q.ty)) return false;
    if (q.arrow) star(q);
    return r = q.r, true;
  }
  R guid(E e) {
    u8 b[16];
    std::memcpy(b, &e->val, 8), std::memcpy(b + 8, &e->hi, 8);
    R r;
    r.pr = 1;
    if (const std::string& n = guidName(b); !n.empty()) return r.add(Tok::Keyword, n), r;
    auto hex = [](u32 v) { return v ? std::format("0x{:X}", v) : std::string("0"); };
    r.add("{" + hex((u32)e->val) + ", " + hex((u16)(e->val >> 32)) + ", " + hex((u16)(e->val >> 48)) + ", {");
    for (int i = 8; i < 16; i++) r.add((i > 8 ? ", " : "") + hex(b[i]));
    return r.add("}}"), r;
  }
  R storeTo(E addr, E e) {
    const int z = e->size;
    if (z >= 16) {
      AddrParts a = T.split(addr);
      Place q;
      i64 off = 0;
      if (R r, v; !C && z == 16 && ((e->isC() && (e->val || e->hi)) || e->is(Op::Load)) && guidAt(addr, r) && (e->isC() || guidAt(e->k[0], v))) {  // *pClassID = CLSID_...
        r.add(" = ").add(e->isC() ? guid(e) : v);
        return r.pr = 14, r;
      }
      if (const u64 g[2] = {e->val, e->hi}; !C && z == 16 && e->isC() && !guidName((const u8*)g).empty()) {  // yerin tipi başka: *(GUID*)p = IID_...
        R r;
        r.add("*(").add(Tok::Type, "GUID").add("*)").add(paren(pointerTo(addr), 2)).add(" = ").add(guid(e));
        return r.pr = 14, r;
      }
      if (a.kind == AddrParts::Stack && start(a, q, off) && descend(q, off, a.idx, z)) {
        R r = q.r;
        const CType& c = T[q.ty];
        r.add(" = ").add(vec(e, c.sg == 1 ? 's' : c.sg == 2 ? 'd' : 'i'));
        return r;
      }
      R p = pointerTo(addr);
      if (!T.isPtr(p.ty)) p = cast(Types::VoidP, p);
      if (e->isC() && !e->val && !e->hi) return callv("memset", {p, num(0, 4, 1), num((u64)z, 4, 1)}, Types::VoidT);
      if (e->is(Op::Load)) {
        R q2 = pointerTo(e->k[0]);
        if (!T.isPtr(q2.ty)) q2 = cast(Types::VoidP, q2);
        return callv("memcpy", {p, q2, num((u64)z, 4, 1)}, Types::VoidT);
      }
      const char k = isVecKind(e, 's') ? 's' : isVecKind(e, 'd') ? 'd' : 'i';
      const std::string pre = z == 32 ? "_mm256_" : "_mm_";
      if (k == 'i') return callv(pre + "storeu_" + (z == 32 ? "si256" : "si128"), {castPtr(p, T.vecType(z, 'i')), vec(e, 'i')}, Types::VoidT);
      return callv(pre + (k == 's' ? "storeu_ps" : "storeu_pd"), {castPtr(p, k == 's' ? Types::F4 : Types::F8), vec(e, k)}, Types::VoidT);
    }
    R lv = place(addr, z, isFloatE(e));
    R r;
    // wc.cbSize = sizeof(wc)
    if (!C && !fieldKey.empty() && fieldSt >= 0 && e->isC() && e->val >= 8 && z <= 8) {
      static const std::unordered_set<std::string> sizes = {"cb", "cbSize", "dwSize", "nLength", "lStructSize", "dwOSVersionInfoSize", "Length", "SizeOfStruct", "cbStruct", "uSize", "biSize", "dwStructSize", "nSize", "dwLength", "cbStructure", "uiSize", "length", "Size", "cbWndExtra"};
      const int k = addr->is(Op::Stack) ? T.regionOf(addr, 0) : -1;
      const StructDef& d = T.structs[(size_t)fieldSt];
      if (sizes.count(fieldKey.substr(fieldKey.rfind('.') + 1))) {
        std::optional<R> v;
        if (k >= 0 && (i64)e->val == szOf(T.frame[(size_t)k])) v = sizeofText((size_t)k);
        else if ((i64)e->val == d.size) v.emplace(), v->add(Tok::Keyword, "sizeof").add("(").add(Tok::Type, d.name).add(")");
        if (v) {
          r = lv;
          r.add(" = ").add(*v);
          return r.pr = 14, r;
        }
      }
    }
    if (!C && !fieldKey.empty())
      if (auto nm = named(e, std::string(fieldKey), 0)) {
        r = lv;
        r.add(" = ").add(*nm);
        return r.pr = 14, r;
      }
    if (compound(lv, e, [&](E x) { return x->is(Op::Load) && x->size == z && sameExpr(x->k[0], addr); }, r)) return r;
    r = lv;
    r.add(" = ").add(as(e, lv.ty));
    r.pr = 14;
    return r;
  }
  bool isFloatE(E e) const {
    switch (e->op) {
      case Op::FAdd: case Op::FSub: case Op::FMul: case Op::FDiv: case Op::FNeg: case Op::FAbs: case Op::FSqrt: case Op::I2F: case Op::U2F: case Op::F2F: return true;
      case Op::Var: return T.isFloat(T.var[(size_t)e->var]);
      case Op::Call: return e->call->sig.retFloat;
      case Op::Select: return isFloatE(e->k[1]) || isFloatE(e->k[2]);
      default: return false;
    }
  }
  // Birden çok sonuç döndüren çağrı (Go): sonuçları alan deyimler çağrının deyimine bağlanır
  std::unordered_map<const Stmt*, std::vector<const Stmt*>> results;
  std::vector<u8> readVar;
  static E callIn(const Stmt* s) {
    E e = s->k == Stmt::Set ? s->e : nullptr;
    while (e && (e->is(Op::ZExt) || e->is(Op::SExt) || e->is(Op::Extract))) e = e->k[0];
    return e && e->is(Op::Call) && !e->call->sig.more.empty() ? e : nullptr;
  }
  void joinResults(Seq& s) {
    for (size_t i = 0; i < s.size(); i++) {
      Node* n = s[i];
      joinResults(n->a), joinResults(n->b);
      for (auto& c : n->cases) joinResults(c.body);
      E c = n->k == Node::Code ? callIn(n->st) : nullptr;
      if (!c) continue;
      size_t j = i + 1;
      auto& r = results[n->st];
      for (; j < s.size() && s[j]->k == Node::Code && s[j]->st->k == Stmt::Set && s[j]->st->e->is(Op::Result) && s[j]->st->e->call == c->call; j++) r.push_back(s[j]->st);
      s.erase(s.begin() + (ptrdiff_t)i + 1, s.begin() + (ptrdiff_t)j);
      // "[a, b] = f(); return {a, b};" -> "return f();"
      if (i + 1 >= s.size() || s[i + 1]->k != Node::Return || !s[i + 1]->cond || !s[i + 1]->cond->is(Op::Tuple)) continue;
      E t = s[i + 1]->cond;
      bool same = t->n == c->call->sig.more.size() + 1 && t->k[0]->is(Op::Var) && t->k[0]->var == n->st->dst && r.size() + 1 == t->n;
      for (u32 k = 1; k < t->n && same; k++) same = r[k - 1]->e->aux == k - 1 && t->k[k]->is(Op::Var) && t->k[k]->var == r[k - 1]->dst;
      if (!same) continue;
      s[i + 1]->cond = n->st->e, s[i + 1]->va = n->va ? n->va : s[i + 1]->va;
      results.erase(n->st);
      s.erase(s.begin() + (ptrdiff_t)i);
    }
  }
  void findReads(const Seq& s) {
    auto look = [&](E e) {
      walk(e, [&](E x) {
        if (x->is(Op::Var)) readVar[(size_t)x->var] = 1;
      });
    };
    for (const Node* n : s) {
      for (const Stmt* t : {(const Stmt*)n->st, (const Stmt*)n->init})
        if (t) look(t->e), look(t->addr);
      look(n->cond), findReads(n->a), findReads(n->b);
      for (auto& c : n->cases) findReads(c.body);
    }
  }
  // Sonucu adsız bırakılan ilk değer: yalnız öbür sonuçlar kullanılıyor
  bool unnamedFirst(const Stmt* s) const { return !readVar[(size_t)s->dst] && results.count(s); }
  R multi(const Stmt* s, bool decl) {
    E c = callIn(s);
    const auto& by = results[s];
    R r;
    auto one = [&](int d, bool dc) {
      if (!dc) return (void)r.add(Tok::Var, name[(size_t)d], 0, d);
      R t = type(T.var[(size_t)d], name[(size_t)d]);
      fixVar(t, d);
      r.add(t);
    };
    r.add("[");
    if (unnamedFirst(s)) r.add("_");
    else one(s->dst, decl);
    size_t top = c->call->sig.guessed ? 0 : c->call->sig.more.size();
    for (const Stmt* q : by) top = std::max<size_t>(top, q->e->aux + 1u);
    for (size_t i = 0; i < top; i++) {
      r.add(", ");
      const auto it = std::find_if(by.begin(), by.end(), [&](const Stmt* q) { return q->e->aux == i; });
      if (it == by.end()) r.add("_");
      else one((*it)->dst, declAt.count(*it) != 0);
    }
    r.add("] = ").add(ex(c));
    r.pr = 14;
    return r;
  }
  R stmt(const Stmt* s, bool decl) {
    switch (s->k) {
      case Stmt::Set:
        if (s->dst < 0) return ex(s->e);
        if (auto it = results.find(s); it != results.end() && (!it->second.empty() || !s->e->is(Op::Call) || !s->e->call->sig.guessed)) return multi(s, decl);
        return assign(s, decl);
      case Stmt::Store: return storeTo(s->addr, s->e);
      default: return ex(s->e);
    }
  }

  // ---------------------------------------------------------------- bildirimler
  struct Where {
    const Seq* s = nullptr;
    size_t lo = 0, hi = 0;
  };
  std::vector<Where> where;
  std::unordered_map<const Seq*, std::pair<const Seq*, size_t>> up;
  std::unordered_map<const Seq*, int> depth;
  std::vector<int> firstSeen;
  std::vector<u8> inlineDecl;                 // ilk ataması bildirimle birlikte yazılacak
  std::unordered_set<const Stmt*> declAt;     // bildirimin yazılacağı deyim
  std::vector<int> topDecl;
  std::vector<int> seenOrder;

  void occur(int v, const Seq* s, size_t i) {
    Where& w = where[(size_t)v];
    if (!w.s) {
      w = {s, i, i};
      seenOrder.push_back(v);
      return;
    }
    const Seq *a = w.s, *b = s;
    size_t lo = w.lo, hi = w.hi, bi = i, bj = i;
    while (a != b) {
      if (depth[a] >= depth[b]) {
        auto& p = up[a];
        a = p.first, lo = hi = p.second;
      } else {
        auto& p = up[b];
        b = p.first, bi = bj = p.second;
      }
    }
    w = {a, std::min(lo, bi), std::max(hi, bj)};
  }
  void occurE(E e, const Seq* s, size_t i) {
    walk(e, [&](E x) {
      if (x->is(Op::Var)) occur(x->var, s, i);
    });
  }
  void scan(const Seq& s) {
    for (size_t i = 0; i < s.size(); i++) {
      const Node* n = s[i];
      auto st = [&](const Stmt* t, const Seq* q, size_t k) {
        if (!t) return;
        if (t->dst >= 0 && !unnamedFirst(t)) occur(t->dst, q, k);
        if (t->dst2 >= 0) occur(t->dst2, q, k);
        if (auto it = results.find(t); it != results.end())
          for (const Stmt* z : it->second) occur(z->dst, q, k);
        occurE(t->e, q, k);
        if (t->addr) occurE(t->addr, q, k);
      };
      st(n->st, &s, i);
      st(n->init, &s, i);
      if (n->cond && n->form != 'd') occurE(n->cond, &s, i);
      auto child = [&](const Seq& c) {
        if (c.empty()) return;
        up[&c] = {&s, i};
        depth[&c] = depth[&s] + 1;
        scan(c);
      };
      child(n->a);
      if (n->k == Node::Loop) {
        for (const Node* t : n->b) st(t->st, &s, i);
      } else {
        child(n->b);
      }
      if (n->cond && n->form == 'd') occurE(n->cond, &s, i);
      for (auto& c : n->cases) child(c.body);
    }
  }
  static bool uses(E e, int v) {
    bool h = false;
    walk(e, [&](E x) { h |= x->is(Op::Var) && x->var == v; });
    return h;
  }
  void placeDecls(const Seq& root) {
    where.assign(f.vars.size(), {});
    inlineDecl.assign(f.vars.size(), 0);
    depth[&root] = 0;
    scan(root);
    std::unordered_set<int> params(f.paramVars.begin(), f.paramVars.end());
    for (int v : seenOrder) {
      if (params.count(v)) continue;
      const Where& w = where[(size_t)v];
      const Node* n = (*w.s)[w.lo];
      const Stmt* t = nullptr;
      if (n->k == Node::Code) t = n->st;
      else if (n->k == Node::Loop && n->form == 'f' && n->init && w.lo == w.hi) t = n->init;
      if (t && t->k == Stmt::Set && t->dst == v && t->dst2 < 0 && !uses(t->e, v) && !declAt.count(t)) {
        declAt.insert(t);
        inlineDecl[(size_t)v] = 1;
      } else {
        const Stmt* own = nullptr;
        if (auto it = t ? results.find(t) : results.end(); it != results.end() && t->dst != v && !uses(t->e, v))
          for (const Stmt* z : it->second)
            if (z->dst == v) own = z;
        if (own && declAt.insert(own).second) inlineDecl[(size_t)v] = 1;
        else topDecl.push_back(v);
      }
    }
  }

  // Hiçbir atamada eksiye düşmeyen işaretli değişkenler (0'dan artan sayaçlar): işaretsiz de okunsa değer aynıdır
  std::vector<u8> nonneg;
  void findNonneg() {
    std::vector<std::vector<E>> defs(f.vars.size());
    nonneg.assign(f.vars.size(), 0);
    std::vector<u8> bad(f.vars.size(), 0);
    for (auto& b : f.bl)
      for (Stmt* s : b.st) {
        if (s->dead) continue;
        if (s->dst >= 0) defs[(size_t)s->dst].push_back(s->e);
        if (s->dst2 >= 0) bad[(size_t)s->dst2] = 1;
      }
    for (int v : f.paramVars) bad[(size_t)v] = 1;
    for (size_t v = 0; v < defs.size(); v++) nonneg[v] = !bad[v] && !defs[v].empty() && T.isInt(T.var[v]) && !T.isUnsigned(T.var[v]) && f.vars[v].size >= 4;
    std::function<bool(E, int)> pos = [&](E e, int self) -> bool {
      switch (e->op) {
        case Op::Const: return signExt(e->val, e->size) >= 0;
        case Op::Var: return nonneg[(size_t)e->var] != 0;
        case Op::ZExt: return true;
        case Op::Add: return e->k[1]->isC() && signExt(e->k[1]->val, e->size) >= 0 && e->k[0]->is(Op::Var) && nonneg[(size_t)e->k[0]->var];  // taşma tanımsız sayılır
        case Op::And: return pos(e->k[0], self) || pos(e->k[1], self);
        case Op::Shr: return e->k[1]->isC() && e->k[1]->val;
        case Op::UMod: case Op::UDiv: return e->k[1]->isC() && e->k[1]->val > 1 && (e->is(Op::UDiv) || signExt(e->k[1]->val, e->size) > 0);
        case Op::Eq: case Op::Ne: return true;
        default: return false;
      }
    };
    for (bool ch = true; ch;) {
      ch = false;
      for (size_t v = 0; v < defs.size(); v++) {
        if (!nonneg[v]) continue;
        for (E e : defs[v])
          if (!pos(e, (int)v)) { nonneg[v] = 0, ch = true; break; }
      }
    }
  }

  // ---------------------------------------------------------------- adlar
  std::unordered_set<std::string> taken;
  std::string unique(std::string s) {
    static const std::unordered_set<std::string> kw = {"int", "char", "short", "long", "float", "double", "void", "if", "else", "for", "while", "do", "switch", "case", "default", "return", "break", "continue", "goto",
                                                       "struct", "union", "enum", "static", "const", "signed", "unsigned", "sizeof", "typedef", "extern", "register", "volatile", "auto", "inline", "restrict", "bool",
                                                       "class", "new", "delete", "template", "operator", "namespace", "NULL", "far", "near", "string", "interface"};
    if (kw.count(s)) s += "_";
    if (taken.insert(s).second) return s;
    for (int i = 2;; i++)
      if (std::string t = std::format("{}{}", s, i); taken.insert(t).second) return t;
  }
  static std::string tidyName(std::string s, bool strip) {
    while (!s.empty() && s[0] == '_') s.erase(0, 1);
    if (strip) {  // adresi verilen değişken: lpNumberOfBytesWritten -> numberOfBytesWritten
      if (s.size() > 3 && s.compare(0, 2, "lp") == 0 && isupper((unsigned char)s[2])) s.erase(0, 2);
      else if (s.size() > 2 && s[0] == 'p' && (isupper((unsigned char)s[1]) || s[1] == 'h')) s.erase(0, 1);
    }
    if (s.size() < 2) return s == "s" || s == "n" || s == "c" ? s : "";
    size_t k = 0;
    while (k < s.size() && isupper((unsigned char)s[k])) k++;
    if (k == s.size()) {
      for (char& c : s) c = (char)tolower((unsigned char)c);
    } else if (k) {
      const size_t e = k > 1 ? k - 1 : 1;
      for (size_t i = 0; i < e; i++) s[i] = (char)tolower((unsigned char)s[i]);
    }
    for (char c : s)
      if (!isalnum((unsigned char)c) && c != '_') return "";
    return s;
  }
  static std::string resultName(const std::string& api, const std::string& type) {
    static const std::map<std::string, const char*> m = {{"malloc", "mem"}, {"calloc", "mem"}, {"realloc", "mem"}, {"VirtualAlloc", "mem"}, {"VirtualAllocEx", "remoteMem"}, {"HeapAlloc", "mem"}, {"LocalAlloc", "mem"},
                                                         {"GlobalAlloc", "mem"}, {"strlen", "len"}, {"wcslen", "len"}, {"lstrlenA", "len"}, {"lstrlenW", "len"}, {"GetProcessHeap", "hHeap"}, {"GetLastError", "err"},
                                                         {"GetTickCount", "tick"}, {"GetTickCount64", "tick"}, {"socket", "sock"}, {"strcmp", "cmp"}, {"memcmp", "cmp"}, {"strchr", "found"}, {"strstr", "found"}, {"rand", "rnd"},
                                                         {"CreateFileW", "hFile"}, {"CreateFileA", "hFile"}, {"CreateToolhelp32Snapshot", "hSnapshot"}, {"CreateWindowExW", "hWnd"}, {"CreateWindowExA", "hWnd"}, {"FindWindowW", "hWnd"}, {"FindWindowA", "hWnd"}, {"CreateThread", "hThread"}, {"CreateRemoteThread", "hThread"}, {"OpenProcess", "hProcess"}, {"LoadLibraryA", "hModule"},
                                                         {"LoadLibraryW", "hModule"}, {"LoadLibraryExW", "hModule"}, {"LoadLibraryExA", "hModule"}, {"GetModuleHandleA", "hModule"}, {"GetModuleHandleW", "hModule"},
                                                         {"FindFirstFileW", "hFind"}, {"FindFirstFileA", "hFind"}, {"fopen", "file"}, {"operator new", "obj"}, {"send", "sent"}, {"recv", "received"}};
    if (auto it = m.find(api); it != m.end()) return it->second;
    std::string s = api;
    if (s.size() > 4 && (s.back() == 'A' || s.back() == 'W') && islower((unsigned char)s[s.size() - 2])) s.pop_back();
    for (const char* p : {"Get", "Create", "Open", "Query", "Find", "Load"})
      if (s.rfind(p, 0) == 0 && s.size() > strlen(p) + 2 && isupper((unsigned char)s[strlen(p)])) {
        s = s.substr(strlen(p));
        if (!type.empty() && type[0] == 'H' && type != "HRESULT") return "h" + s;
        return tidyName(s, false);
      }
    return "";
  }
  // Windows yapılarına programcıların alışılmış kısa adları
  static std::string shortName(std::string s) {
    if (s.size() > 3 && (s.back() == 'A' || s.back() == 'W') && (isupper((unsigned char)s[s.size() - 2]) || isdigit((unsigned char)s[s.size() - 2]))) s.pop_back();
    static const std::unordered_map<std::string, const char*> m = {
        {"WNDCLASS", "wc"}, {"WNDCLASSEX", "wc"}, {"MSG", "msg"}, {"RECT", "rect"}, {"POINT", "pt"}, {"SIZE", "size"}, {"PAINTSTRUCT", "ps"}, {"STARTUPINFO", "si"}, {"STARTUPINFOEX", "si"}, {"PROCESS_INFORMATION", "pi"},
        {"WSADATA", "wsaData"}, {"WSAData", "wsaData"}, {"SOCKADDR_IN", "addr"}, {"SOCKADDR_IN6", "addr6"}, {"SOCKADDR", "addr"}, {"sockaddr", "addr"}, {"addrinfo", "hints"}, {"ADDRINFO", "hints"}, {"SYSTEMTIME", "st"},
        {"FILETIME", "ft"}, {"WIN32_FIND_DATA", "findData"}, {"MEMORY_BASIC_INFORMATION", "mbi"}, {"CONTEXT", "ctx"}, {"PROCESSENTRY32", "pe32"}, {"MODULEENTRY32", "me32"}, {"THREADENTRY32", "te32"}, {"OSVERSIONINFO", "osvi"},
        {"OSVERSIONINFOEX", "osvi"}, {"SYSTEM_INFO", "sysInfo"}, {"LARGE_INTEGER", "li"}, {"ULARGE_INTEGER", "uli"}, {"GUID", "guid"}, {"CRITICAL_SECTION", "cs"}, {"SECURITY_ATTRIBUTES", "sa"}, {"TOKEN_PRIVILEGES", "tp"},
        {"LUID", "luid"}, {"OVERLAPPED", "ov"}, {"BITMAPINFO", "bmi"}, {"BITMAPINFOHEADER", "bih"}, {"BITMAPFILEHEADER", "bfh"}, {"INPUT", "input"}, {"LOGFONT", "lf"}, {"SERVICE_STATUS", "status"}, {"UNICODE_STRING", "ustr"},
        {"OBJECT_ATTRIBUTES", "oa"}, {"IO_STATUS_BLOCK", "iosb"}, {"CLIENT_ID", "cid"}, {"PROCESS_BASIC_INFORMATION", "pbi"}, {"SHELLEXECUTEINFO", "sei"}, {"MEMORYSTATUSEX", "mem"}, {"DATA_BLOB", "blob"}};
    auto it = m.find(s);
    return it == m.end() ? "" : it->second;
  }
  static std::string ownName(const std::string& st) { return scopeTypes() && scopeTypes()->structure(st) ? tidyName(st, false) : ""; }  // Hesap -> hesap
  std::string pointerName(int ty) const {
    if (!T.isPtr(ty) || T[T[ty].to].k != CType::Struct || !T.structs[(size_t)T[T[ty].to].st].sdk) return "";
    if (const std::string s = ownName(T.structs[(size_t)T[T[ty].to].st].name); !s.empty()) return s;
    static const std::unordered_map<std::string, const char*> m = {
        {"PEB", "peb"}, {"TEB", "teb"}, {"PEB_LDR_DATA", "ldr"}, {"LDR_DATA_TABLE_ENTRY", "entry"}, {"LDR_DATA_TABLE_ENTRY@InMemoryOrderLinks", "link"}, {"LDR_DATA_TABLE_ENTRY@InInitializationOrderLinks", "link"},
        {"RTL_USER_PROCESS_PARAMETERS", "params"}, {"IMAGE_DOS_HEADER", "dosHeader"}, {"IMAGE_NT_HEADERS32", "ntHeaders"}, {"IMAGE_NT_HEADERS64", "ntHeaders"}, {"IMAGE_NT_HEADERS", "ntHeaders"}, {"IMAGE_SECTION_HEADER", "section"},
        {"IMAGE_EXPORT_DIRECTORY", "exports"}, {"IMAGE_IMPORT_DESCRIPTOR", "imports"}, {"EXCEPTION_RECORD", "record"}, {"CONTEXT", "ctx"}, {"LIST_ENTRY", "link"}};
    auto it = m.find(T.structs[(size_t)T[T[ty].to].st].name);
    return it == m.end() ? "" : it->second;
  }
  static bool unnamed(const std::string& s) { return s.size() > 1 && s[0] == 'a' && std::all_of(s.begin() + 1, s.end(), [](char c) { return isdigit((unsigned char)c); }); }
  // Go: birkaç yazmaca bölünmüş parametre. Metin: a1, a1_len; dilim: a1, a1_len, a1_cap; arayüz: a1_tab, a1
  std::string goParam(size_t i) const {
    const ParamInfo& p = f.sig.params[i];
    const bool self = f.sig.params[0].name == "this" && f.sig.params[0].no == 1;
    const std::string s = std::format("a{}", p.no - (self ? 1 : 0));
    if (p.parts < 2) return p.parts || i + 1 >= f.sig.params.size() || f.sig.params[i + 1].no != p.no || (i && f.sig.params[i - 1].no == p.no) ? "" : s;
    const size_t head = i - p.part;
    auto isPtr = [&](size_t k) { return k < f.paramVars.size() && T.isPtr(T.var[(size_t)f.paramVars[k]]); };
    if (p.parts == 2 && isPtr(head + 1)) return p.part ? s : s + "_tab";
    if (p.parts > 3 || (p.parts == 3 && (isPtr(head + 1) || isPtr(head + 2)))) return std::format("{}_{}", s, p.part + 1);
    return p.part == 0 ? s : p.part == 1 ? s + "_len" : s + "_cap";
  }
  void nameAll(const Seq& root) {
    name.assign(f.vars.size(), "");
    regName.assign(f.frame.size(), "");
    // Kullanıcının verdiği adlar önce: ötekiler onlara göre numaralanır
    if (!f.ov->locals.empty()) {
      for (size_t v = 0; v < f.vars.size(); v++)
        if (const auto* l = userLocal(f, (int)v); l && !l->name.empty()) name[v] = unique(l->name);
      for (size_t i = 0; i < f.frame.size(); i++)
        if (const auto* l = userRegion(f, i); l && !l->name.empty()) regName[i] = unique(l->name);
    }
    std::vector<std::string> want(f.vars.size()), wantR(f.frame.size());
    std::function<void(E)> look = [&](E e) {
      if (!e) return;
      if (e->is(Op::Call)) {
        const u32 base = e->call->indirect;
        for (u32 i = base; i < e->n && i - base < e->call->sig.params.size(); i++) {
          const std::string& pn = e->call->sig.params[i - base].name;
          if (pn.empty() || unnamed(pn)) continue;
          E a = e->k[i];
          while (a->is(Op::ZExt) || a->is(Op::SExt) || (a->is(Op::Extract) && !a->aux)) a = a->k[0];
          if (a->is(Op::Var) && want[(size_t)a->var].empty()) want[(size_t)a->var] = tidyName(pn, false);
          if (a->is(Op::Stack)) {
            const int k = T.regionOf(a, 0);
            if (k >= 0 && (i64)a->val == f.frame[(size_t)k].first && wantR[(size_t)k].empty()) wantR[(size_t)k] = tidyName(pn, true);
          }
        }
      }
      for (u32 i = 0; i < e->n; i++) look(e->k[i]);
    };
    std::vector<int> counters;
    std::function<void(const Seq&, int)> go = [&](const Seq& s, int nest) {
      for (const Node* n : s) {
        for (const Stmt* t : {(const Stmt*)n->st, (const Stmt*)n->init}) {
          if (!t) continue;
          look(t->e), look(t->addr);
          if (t->k == Stmt::Set && t->dst >= 0 && want[(size_t)t->dst].empty()) {
            E c = t->e;
            while (c->is(Op::ZExt) || c->is(Op::SExt)) c = c->k[0];
            if (c->is(Op::Call) && !(c->call->name.empty() && c->call->sig.known)) want[(size_t)t->dst] = resultName(c->call->name.empty() ? f.P.symbol(c->call->func) : c->call->name, c->call->sig.retType);
          }
        }
        look(n->cond);
        if (n->k == Node::Loop && n->form == 'f')
          for (const Node* t : n->b)
            if (t->st->dst >= 0 && T.isInt(T.var[(size_t)t->st->dst]) && std::find(counters.begin(), counters.end(), t->st->dst) == counters.end()) counters.push_back(t->st->dst);
        go(n->a, nest + 1), go(n->b, nest + (n->k != Node::Loop));
        for (auto& c : n->cases) go(c.body, nest + 1);
      }
    };
    go(root, 0);
    for (auto* w : {&want, &wantR})
      for (std::string& s : *w)
        if (s == "this") s.clear();
    // Parametreler
    const bool member = f.C && f.C->ownerOf(f.F.va) >= 0;
    for (size_t i = 0; i < f.paramVars.size(); i++) {
      const int v = f.paramVars[i];
      const ParamInfo& p = f.sig.params[i];
      std::string s = p.name.empty() ? "" : f.sig.user || f.F.go ? p.name : tidyName(p.name, false);
      if (s.empty() && i == 0 && member && p.kind == ParamInfo::Gpr && p.where == 1) s = "this";
      if (s.empty() && !want[(size_t)v].empty()) s = want[(size_t)v];
      if (s.empty() && p.no) s = goParam(i);
      if (s.empty() || unnamed(s))
        if (const std::string q = pointerName(T.var[(size_t)v]); !q.empty()) s = q;
      if (s.empty()) s = std::format("a{}", i + 1);
      if (name[(size_t)v].empty()) name[(size_t)v] = unique(s);
    }
    static const char* const ctr[] = {"i", "j", "k", "m", "n"};
    size_t ci = 0;
    std::unordered_set<int> cs(counters.begin(), counters.end());
    int no = 0;
    for (int v : seenOrder) {
      if (!name[(size_t)v].empty()) continue;
      std::string s = want[(size_t)v];
      if (cs.count(v) && ci < 5 && s.empty()) {
        while (ci < 5 && taken.count(ctr[ci])) ci++;
        if (ci < 5) s = ctr[ci++];
      }
      if (s.empty() && !cs.count(v)) s = pointerName(T.var[(size_t)v]);
      if (s.empty()) {
        do s = std::format("v{}", ++no);
        while (taken.count(s));
      }
      name[(size_t)v] = unique(s);
    }
    for (size_t i = 0; i < f.frame.size(); i++) {
      if (!regName[i].empty()) continue;
      std::string s = wantR[i];
      const CType& c = T[T.frame[i]];
      if (c.k == CType::Struct && T.structs[(size_t)c.st].sdk)
        if (const std::string q = ownName(T.structs[(size_t)c.st].name), z = q.empty() ? shortName(T.structs[(size_t)c.st].name) : q; !z.empty()) s = z;
      if (s.empty()) s = c.k == CType::Array && szOf(c.to) <= 2 ? "buf" : c.k == CType::Array ? "arr" : c.k == CType::Struct ? (T.structs[(size_t)c.st].name.rfind("std::", 0) == 0 ? "str" : "obj") : "tmp";
      regName[i] = unique(s);
    }
  }

  // ---------------------------------------------------------------- akış
  void body(const Seq& s, int ind) {
    for (size_t i = 0; i < s.size(); i++) node(s[i], ind);
  }
  static bool simple(const Seq& s) { return s.size() == 1 && (s[0]->k == Node::Return || s[0]->k == Node::Break || s[0]->k == Node::Continue || s[0]->k == Node::Goto || s[0]->k == Node::Code); }
  R simpleText(const Node* n) {
    R r;
    switch (n->k) {
      case Node::Code: r = stmt(n->st, declAt.count(n->st) != 0); break;
      case Node::Break: r.add(Tok::Keyword, "break"); break;
      case Node::Continue: r.add(Tok::Keyword, "continue"); break;
      case Node::Goto: r.add(Tok::Keyword, "goto").add(" ").add(Tok::Label, labelName(n->label)); break;
      case Node::Return:
        r.add(Tok::Keyword, "return");
        if (n->cond) r.add(" ").add(n->cond->is(Op::Tuple) ? ex(n->cond) : as(n->cond, T.ret));
        break;
      default: break;
    }
    r.add(";");
    return r;
  }
  std::string labelName(int b) const { return std::format("L_{:X}", f.bl[(size_t)b].va); }
  R head(const char* kw, const R& c) {
    R r;
    r.add(Tok::Keyword, kw).add(" (").add(c).add(")");
    return r;
  }
  void block(R h, const Seq& s, int ind, u64 va, const char* tail = nullptr) {
    h.add(" {");
    emit(ind, h, va);
    body(s, ind + 1);
    if (tail) emit(ind, tail);
  }
  void ifNode(const Node* n, int ind, const char* pre) {
    R h;
    h.add(pre).add(head("if", cond(n->cond)));
    if (*pre) {
      h = R{};
      h.add("} ").add(Tok::Keyword, "else").add(" ").add(head("if", cond(n->cond)));
    }
    if (!*pre && n->b.empty() && simple(n->a) && !(n->a[0]->k == Node::Code && declAt.count(n->a[0]->st))) {
      R t = simpleText(n->a[0]);
      if (h.s.size() + t.s.size() + (size_t)ind * 2 < 110) {
        h.add(" ").add(t);
        return emit(ind, h, n->va);
      }
    }
    block(h, n->a, ind, n->va);
    if (n->b.empty()) return emit(ind, "}");
    if (n->b.size() == 1 && n->b[0]->k == Node::If) return ifNode(n->b[0], ind, "else ");
    R e;
    e.add("} ").add(Tok::Keyword, "else").add(" {");
    emit(ind, e, 0);
    body(n->b, ind + 1);
    emit(ind, "}");
  }
  void node(const Node* n, int ind) {
    switch (n->k) {
      case Node::Code: {
        const Stmt* s = n->st;
        const bool isDecl = declAt.count(s) != 0;
        if (!isDecl && s->k == Stmt::Set && s->dst >= 0 && s->dst2 < 0 && s->e->is(Op::Var) && name[(size_t)s->dst] == name[(size_t)s->e->var]) return;
        R r = stmt(s, isDecl);
        if (s->k == Stmt::Set && s->dst2 >= 0) {  // ondalık dönüş de tutuluyor
          r.add("; ").add(Tok::Var, name[(size_t)s->dst2], 0, s->dst2).add(" = __xmm0()");
          out.warnings.push_back(std::format("{:X}: çağrının dönüş türü kesin değil", s->va));
        }
        r.add(";");
        return emit(ind, r, s->va);
      }
      case Node::If: return ifNode(n, ind, "");
      case Node::Loop: {
        R h;
        if (n->form == 'd') {
          h.add(Tok::Keyword, "do").add(" {");
          emit(ind, h, n->va);
          body(n->a, ind + 1);
          R t;
          t.add("} ").add(head("while", cond(n->cond))).add(";");
          return emit(ind, t, n->cond ? n->va : 0);
        }
        if (n->form == 'f') {
          h.add(Tok::Keyword, "for").add(" (");
          if (n->init) h.add(stmt(n->init, declAt.count(n->init) != 0));
          h.add(";");
          if (n->cond) h.add(" ").add(cond(n->cond));
          h.add(";");
          for (size_t i = 0; i < n->b.size(); i++) {
            if (n->b[i]->k != Node::Code) continue;
            h.add(i ? ", " : " ").add(stmt(n->b[i]->st, false));
          }
          h.add(")");
        } else {
          h = head("while", n->form == 'w' ? cond(n->cond) : mk(Tok::Number, "1"));
        }
        if (n->a.empty()) return h.add(" {}"), emit(ind, h, n->va);
        return block(h, n->a, ind, n->va, "}");
      }
      case Node::Switch: {
        R c = value(n->cond, 0);
        emit(ind, head("switch", c).add(" {"), n->va);
        const int cty = c.ty;
        for (size_t i = 0; i < n->cases.size(); i++) {
          const Node::Case& k = n->cases[i];
          R l;
          bool first = true;
          for (i64 v : k.values) {
            if (!first) l.add(" ");
            const CType& q = T[cty];
            const bool ch = q.k == CType::Int && (q.sg == CType::Char || q.sg == CType::WChar) && printable((u64)v);
            std::optional<R> nm;
            if (n->cond && n->cond->size <= 8) nm = namedFor(n->cond, f.c((u64)v, 8));
            l.add(Tok::Keyword, "case").add(" ").add(nm ? *nm : ch ? mk(Tok::String, charText((u32)v, q.sg == CType::WChar)) : num((u64)v, 8, 2)).add(":");
            first = false;
            if (l.s.size() > 100) emit(ind + 1, l, 0), l = R{}, first = true;
          }
          if (k.dflt) l.add(first ? "" : " ").add(Tok::Keyword, "default").add(":");
          const bool decl = std::any_of(k.body.begin(), k.body.end(), [&](const Node* q) { return q->k == Node::Code && declAt.count(q->st); });
          if (decl) l.add(" {");
          if (k.body.size() == 1 && simple(k.body) && !decl) {
            R t = simpleText(k.body[0]);
            if (l.s.size() + t.s.size() < 90) {
              l.add(" ").add(t);
              emit(ind + 1, l, k.body[0]->va);
              if (k.body[0]->k == Node::Code && i + 1 < n->cases.size()) fall(ind + 2);
              continue;
            }
          }
          emit(ind + 1, l, 0);
          body(k.body, ind + 2);
          if (decl) emit(ind + 1, "}");
          if (!terminal(k.body) && i + 1 < n->cases.size()) fall(ind + 2);
          if (k.body.empty() && i + 1 == n->cases.size()) emit(ind + 2, ";");
        }
        return emit(ind, "}");
      }
      case Node::Label: {
        R r;
        r.add(Tok::Label, labelName(n->label)).add(":;");
        return emit(std::max(0, ind - 1), r, n->va);
      }
      case Node::Stop:
        if (stopNeedsText(n)) {
          R r;
          r.add(Tok::Func, "__assume").add("(").add(Tok::Number, "0").add(");");
          emit(ind, r, n->va);
        }
        return;
      default: return emit(ind, simpleText(n), n->va);
    }
  }
  void fall(int ind) {
    R r;
    r.add(Tok::Comment, "// sonraki duruma devam eder");
    emit(ind, r, 0);
  }
  static bool terminal(const Seq& s) {
    if (s.empty()) return false;
    const Node* n = s.back();
    switch (n->k) {
      case Node::Break: case Node::Continue: case Node::Goto: case Node::Return: case Node::Stop: return true;
      case Node::If: return !n->b.empty() && terminal(n->a) && terminal(n->b);
      case Node::Loop: return n->form == 'i';
      default: return false;
    }
  }
  bool stopNeedsText(const Node*) const { return C; }

  // ---------------------------------------------------------------- başlık
  bool thisCall(const Signature& g) const { return !f.x64 && g.conv == 't'; }
  R signature() {
    R r;
    std::string ret = f.sig.retSize ? T.text(T.ret) : "void";
    if (!T.more.empty()) {
      for (int q : T.more) ret += ", " + T.text(q);
      ret = "tuple<" + ret + ">";
    }
    const size_t fp = T.more.empty() ? ret.find("(*)") : std::string::npos;
    if (fp != std::string::npos) r.add(Tok::Type, ret.substr(0, fp + 2));
    else r.add(Tok::Type, ret).add(" ");
    static const std::map<char, const char*> cv = {{'s', "__stdcall"}, {'t', "__thiscall"}, {'f', "__fastcall"}};
    if (!f.x64)
      if (auto it = cv.find(f.sig.conv); it != cv.end()) r.add(Tok::Keyword, C && f.sig.conv == 't' ? "__fastcall" : it->second).add(" ");
    std::string n = f.P.functionName(f.F);
    if (C) n = std::format("fn_{:X}", f.F.va);
    r.add(Tok::Func, n, f.F.va).add("(");
    for (size_t i = 0; i < f.paramVars.size(); i++) {
      if (i) r.add(", ");
      const int v = f.paramVars[i];
      R p = type(T.var[(size_t)v], name[(size_t)v]);
      fixVar(p, v);
      r.add(p);
      if (C && !i && thisCall(f.sig)) r.add(", int bos_edx");
      if (f.sig.conv == 'u' && f.sig.params[i].kind != ParamInfo::Stack) {
        static const char* const g8[] = {"rax", "rcx", "rdx", "rbx", "rsp", "rbp", "rsi", "rdi", "r8", "r9", "r10", "r11", "r12", "r13", "r14", "r15"};
        static const char* const g4[] = {"eax", "ecx", "edx", "ebx", "esp", "ebp", "esi", "edi"};
        const ParamInfo& q = f.sig.params[i];
        r.add(" ").add(Tok::Comment, q.kind == ParamInfo::Xmm ? std::format("/* xmm{} */", q.where) : std::format("/* {} */", f.x64 ? g8[q.where & 15] : g4[q.where & 7]));
      }
    }
    if (f.sig.varargs) r.add(f.paramVars.empty() ? "..." : ", ...");
    if (f.paramVars.empty() && !f.sig.varargs) r.add(Tok::Type, C ? "void" : "");
    r.add(")");
    if (fp != std::string::npos) r.add(Tok::Type, ret.substr(fp + 2));
    return r;
  }
  // "double (*faiz)(Hesap*)"
  R pointerTo(const Signature& g, const std::string& nm) {
    auto ty = [&](const std::string& code, const std::string& t, int size, bool fl) {
      if (!code.empty()) return T.text(T.fromCode(code, t));
      return T.text(!size ? (int)Types::VoidT : fl ? (size == 4 ? (int)Types::F4 : (int)Types::F8) : T.intType(size, false));
    };
    R r;
    r.add(Tok::Type, ty(g.retCode, g.retType, g.retSize, g.retFloat)).add(" (*").add(Tok::Var, nm).add(")(");
    for (size_t i = 0; i < g.params.size(); i++)
      if (i == 1 && g.params.size() == 2 && nm == "destructor") r.add(", ").add(Tok::Type, "unsigned int");  // MSVC'nin silme bayrağı
      else r.add(i ? ", " : "").add(Tok::Type, ty(g.params[i].code, g.params[i].type, g.params[i].size, g.params[i].isFloat));
    return std::move(r.add(")"));
  }

  // C derleyicisinin bu tipe vereceği hiza (alanlar hizasız düşüyorsa yapı sıkıştırılmış yazılır)
  std::vector<int> packOf;  // yapı -> #pragma pack değeri (0: doğal), -1: bakılmadı
  int alignOf(int ty, int lv = 0) {
    if (ty < 0 || lv > 8) return 1;
    const CType& c = T[ty];
    switch (c.k) {
      case CType::Array: return alignOf(c.to, lv + 1);
      case CType::Ptr: case CType::Func: return f.ps;
      case CType::Vec: return c.size;
      case CType::Struct: {
        const StructDef& d = T.structs[(size_t)c.st];
        if (d.sdk || d.f.empty()) return 1;
        int a = 1;
        for (auto& q : d.f) a = std::max(a, alignOf(q.type, lv + 1));
        const int p = packing((size_t)c.st, lv + 1);
        return p ? std::min(a, p) : a;
      }
      default: return c.size == 2 || c.size == 4 || c.size == 8 ? c.size : 1;
    }
  }
  int packing(size_t i, int lv = 0) {
    if (packOf.size() < T.structs.size()) packOf.resize(T.structs.size(), -1);
    if (packOf[i] >= 0 || lv > 8) return std::max(packOf[i], 0);
    packOf[i] = 0;
    const StructDef& d = T.structs[i];
    int most = 1, p = 16;
    std::vector<int> al;
    for (auto& q : d.f) al.push_back(alignOf(q.type, lv + 1)), most = std::max(most, al.back());
    auto fits = [&](int cap) {
      for (size_t k = 0; k < d.f.size(); k++)
        if (d.f[k].off % std::min(al[k], cap)) return false;
      return d.size <= 0 || d.size % std::min(most, cap) == 0;
    };
    if (d.sdk || fits(64)) return 0;
    while (p > 1 && !fits(p)) p /= 2;
    return packOf[i] = p;
  }

  // Yapının tek başına derlenebilir bildirimi: bilinmeyen yerler dolgu alanı olur
  std::string declaration(const StructDef& d, int pack) const {
    std::string s = pack ? std::format("#pragma pack(push, {})\n", pack) : "";
    s += "struct " + d.name + " {\n";
    i64 at = 0;
    for (size_t k = 0; k < d.f.size();) {
      i64 end = d.f[k].off + d.f[k].size;
      size_t m = k + 1;
      while (m < d.f.size() && d.f[m].off < end) end = std::max(end, d.f[m].off + d.f[m].size), m++;
      if (d.f[k].off > at) s += std::format("  uint8_t pad_{:X}[{}];\n", at, d.f[k].off - at);
      if (m == k + 1) {
        s += "  " + T.text(d.f[k].type, d.f[k].name) + ";\n";
      } else {
        s += "  union {\n";
        for (size_t j = k; j < m; j++) {
          const i64 in = d.f[j].off - d.f[k].off;
          s += in ? std::format("    struct {{ uint8_t pad_{:X}_{}[{}]; {}; }};\n", d.f[k].off, j, in, T.text(d.f[j].type, d.f[j].name)) : "    " + T.text(d.f[j].type, d.f[j].name) + ";\n";
        }
        s += "  };\n";
      }
      at = end, k = m;
    }
    if (d.size > at) s += std::format("  uint8_t pad_{:X}[{}];\n", at, d.size - at);
    s += "};";
    return pack ? s + "\n#pragma pack(pop)" : s;
  }

  void structs(std::vector<CodeLine>& to) {
    // Değişkenlerin tiplerinde geçenler de yazılır
    std::vector<int> work;
    auto touch = [&](int ty) {
      for (int g = 0; g < 6 && ty >= 0; g++) {
        const CType& c = T[ty];
        if (c.k == CType::Struct) {
          if (!T.structs[(size_t)c.st].used && !T.structs[(size_t)c.st].f.empty()) T.structs[(size_t)c.st].used = true;
          return;
        }
        ty = c.to;
      }
    };
    for (int v : seenOrder) touch(T.var[(size_t)v]);
    for (int v : f.paramVars) touch(T.var[(size_t)v]);
    for (int t : T.frame) touch(t);
    if (C)  // yığında duran nesnenin sınıfı, alanlarıyla başka yerde bulunduysa o bildirim yazılır
      for (int ty : T.frame) {
        while (ty >= 0 && T[ty].k == CType::Array) ty = T[ty].to;
        if (ty >= 0 && T[ty].k == CType::Struct && T.structs[(size_t)T[ty].st].f.empty())
          for (auto& d : T.structs) d.used |= !d.f.empty() && sanitize(d.name) == sanitize(T.structs[(size_t)T[ty].st].name);
      }
    for (bool ch = true; ch;) {
      ch = false;
      for (size_t i = 0; i < T.structs.size(); i++) {
        if (!T.structs[i].used) continue;
        for (size_t q = 0; q < T.structs[i].f.size(); q++) {
          const auto before = std::count_if(T.structs.begin(), T.structs.end(), [](auto& d) { return d.used; });
          touch(T.structs[i].f[q].type);
          ch |= before != std::count_if(T.structs.begin(), T.structs.end(), [](auto& d) { return d.used; });
        }
      }
    }
    // Alanları bilinmeyen ama yığında duran sınıf nesneleri: boyutu yeterlidir
    std::map<std::string, i64> opaque;
    if (C)
      for (size_t i = 0; i < T.frame.size() && i < f.frame.size(); i++) {
        int ty = T.frame[i];
        i64 n = f.frame[i].second - f.frame[i].first;
        while (ty >= 0 && T[ty].k == CType::Array) n = szOf(T[ty].to), ty = T[ty].to;
        if (ty >= 0 && T[ty].k == CType::Struct && T.structs[(size_t)T[ty].st].f.empty()) {
          const std::string nm = sanitize(T.structs[(size_t)T[ty].st].name);
          if (std::any_of(T.structs.begin(), T.structs.end(), [&](auto& d) { return !d.f.empty() && sanitize(d.name) == nm; })) continue;
          i64& m = opaque[nm];
          m = std::max(m, n);
        }
      }
    std::vector<CodeLine> save = std::move(out.lines);
    out.lines.clear();
    std::unordered_set<std::string> seen;
    std::vector<u8> doneS(T.structs.size(), 0);
    std::unordered_set<std::string> declared;
    if (C)
      for (auto& d : T.structs)
        if ((d.used || d.known) && seen.insert(sanitize(d.name)).second) emit(0, std::format("typedef struct {0} {0};", sanitize(d.name)));
    if (C) {  // yalnız adı geçenler: alanlarda, başlıkta ve değişken bildirimlerinde
      for (auto& d : T.structs)
        if (d.used)
          for (auto& q : d.f) T.text(q.type);
      for (int v : f.paramVars) T.text(T.var[(size_t)v]);
      for (int v : topDecl) T.text(T.var[(size_t)v]);
      for (int t : T.frame) T.text(t);
      T.text(T.ret);
      toldOpaque.insert(seen.begin(), seen.end()), tellOpaque();
      for (auto& n : wide) {
        const bool sg = n[0] != 'u';
        const std::string t = sg ? "int64_t" : "uint64_t", d = sg ? "_div128" : "_udiv128";
        emit(0, std::format("static {0} {1}({0} hi, uint64_t lo, {0} d) {{ {0} r{2}{3}(hi, lo, d, &r); return {4}; }}", t, n, n.ends_with("mod128") ? "; " : ", q = ", d, n.ends_with("mod128") ? "r" : "q"));
      }
    }
    for (auto& [nm, n] : opaque)
      if (declared.insert(nm).second) emit(0, std::format("struct {} {{ uint8_t b[{}]; }};", nm, std::max<i64>(n, 1)));
    std::function<void(size_t)> one = [&](size_t i) {
      if (doneS[i]) return;
      doneS[i] = 1;
      const StructDef d = T.structs[i];
      for (auto& q : d.f) {  // gömülü yapılar önce
        int ty = q.type;
        while (ty >= 0 && T[ty].k == CType::Array) ty = T[ty].to;
        if (ty >= 0 && T[ty].k == CType::Struct && T.structs[(size_t)T[ty].st].used) one((size_t)T[ty].st);
      }
      if (d.f.empty() || (d.sdk && !C) || !declared.insert(C ? sanitize(d.name) : d.name).second) return;
      const int pack = packing(i);
      if (!C) out.structs.push_back({d.name, declaration(d, pack)});
      if (pack) emit(0, std::format("#pragma pack(push, {})", pack));
      R h;
      h.add(Tok::Keyword, "struct").add(" ").add(Tok::Type, C ? sanitize(d.name) : d.name).add(" {");
      emit(0, h, 0);
      i64 at = 0;
      auto line = [&](const SField& q, int ind, i64 base) {
        std::optional<Signature> vs;
        if (q.cls >= 0 && !C && f.C) vs = f.S.virtualOf(*f.C, q.cls, q.table, q.slot);
        const std::string nm = C ? sanitize(q.name) : q.name;
        R r = vs ? pointerTo(*vs, nm) : type(q.type, nm);
        for (auto& t : r.tk)
          if (t.kind == Tok::Var) t.kind = Tok::Field;
        r.add(";");
        if (C && q.off > base) {  // union içinde baştan uzakta başlayan alan
          R w;
          w.add(Tok::Keyword, "struct").add(std::format(" {{ uint8_t pad_{:X}_{}[{}]; ", base, sanitize(q.name), q.off - base)).add(r).add(" };");
          r = w;
        }
        if (r.s.size() < 34) r.add(std::string(34 - r.s.size(), ' '));
        r.add(" ").add(Tok::Comment, std::format("// +0x{:X}", q.off));
        emit(ind, r, 0);
      };
      for (size_t k = 0; k < d.f.size();) {
        // Örtüşen alanlar tek union olur
        i64 end = d.f[k].off + d.f[k].size;
        size_t m = k + 1;
        while (m < d.f.size() && d.f[m].off < end) end = std::max(end, d.f[m].off + d.f[m].size), m++;
        if (C && d.f[k].off > at) emit(1, std::format("uint8_t pad_{:X}[{}];", at, d.f[k].off - at));
        if (m == k + 1) {
          line(d.f[k], 1, d.f[k].off);
        } else {
          R u;
          u.add(Tok::Keyword, "union").add(" {");
          emit(1, u, 0);
          for (size_t j = k; j < m; j++) line(d.f[j], 2, d.f[k].off);
          emit(1, "};");
        }
        at = end, k = m;
      }
      if (C && d.size > at) emit(1, std::format("uint8_t pad_{:X}[{}];", at, d.size - at));
      emit(0, "};");
      if (pack) emit(0, "#pragma pack(pop)");
      emit(0, "");
    };
    for (size_t i = 0; i < T.structs.size(); i++)
      if (T.structs[i].used) one(i);
    to = std::move(out.lines);
    out.lines = std::move(save);
  }

  // ---------------------------------------------------------------- bool değerler
  // Yalnız 0 ve 1 alan bir baytlık değişkenler ve bunları döndüren fonksiyonlar
  void findBools(Seq& root) {
    if (C) return;
    std::vector<u8> st(f.vars.size(), 0);  // 1 aday, 2 bool değil
    std::vector<std::pair<int, E>> defs;
    std::vector<E> rets;
    auto def = [&](const Stmt* s) {
      if (!s || s->k != Stmt::Set) return;
      if (s->dst2 >= 0) st[(size_t)s->dst2] = 2;
      if (s->dst < 0 || f.vars[(size_t)s->dst].size != 1) return;
      if (!st[(size_t)s->dst]) st[(size_t)s->dst] = 1;
      defs.push_back({s->dst, s->e});
    };
    std::function<void(const Seq&)> go = [&](const Seq& s) {
      for (const Node* n : s) {
        def(n->st), def(n->init);
        if (n->k == Node::Return && n->cond) rets.push_back(n->cond->is(Op::Tuple) ? n->cond->k[0] : n->cond);
        go(n->a), go(n->b);
        for (auto& c : n->cases) go(c.body);
      }
    };
    go(root);
    for (auto& b : f.bl)
      for (Stmt* s : b.st)
        if (!s->dead) def(s);
    for (int v : f.paramVars) st[(size_t)v] = 2;
    std::function<bool(E, int)> ok = [&](E e, int d) -> bool {
      e = bare(e);
      if (e->isC()) return e->val <= 1;
      if (isBool(e)) return true;
      if (d > 8) return false;
      switch (e->op) {
        case Op::Var: return st[(size_t)e->var] == 1 || (T[T.var[(size_t)e->var]].k == CType::Int && T[T.var[(size_t)e->var]].sg == CType::Bool);
        case Op::Select: return ok(e->k[1], d + 1) && ok(e->k[2], d + 1);
        case Op::And: case Op::Or: case Op::Xor: return ok(e->k[0], d + 1) && ok(e->k[1], d + 1);
        case Op::Call: return e->call->sig.retCode == "b1";
        default: return false;
      }
    };
    for (bool ch = true; ch;) {
      ch = false;
      for (auto& [v, e] : defs)
        if (st[(size_t)v] == 1 && !ok(e, 0)) st[(size_t)v] = 2, ch = true;
    }
    for (size_t v = 0; v < st.size(); v++)
      if (const CType& c = T[T.var[v]]; st[v] == 1 && c.k == CType::Int && c.size == 1 && c.sg != CType::Char && c.name.empty()) T.var[v] = Types::BoolT;
    // Dönüş: hepsi 0 / 1 ve en az biri tek baytlık bir sonuç
    const CType& r = T[T.ret];
    if (rets.empty() || r.k != CType::Int || !r.name.empty() || (r.size != 1 && r.size != 4) || r.sg == CType::Char) return;
    bool all = true, some = r.size == 1;
    for (E e : rets) all &= ok(e, 0), some |= (e->is(Op::ZExt) && e->k[0]->size == 1) || isBool(e);
    if (all && some) T.ret = Types::BoolT, retBool = true;
  }
  bool retBool = false;
  // if (c) return true; return false;  ->  return c;      if (c) v = true; else v = false;  ->  v = c;
  void boolNodes(Seq& s) {
    for (size_t i = 0; i < s.size(); i++) {
      Node* n = s[i];
      boolNodes(n->a), boolNodes(n->b);
      for (auto& c : n->cases) boolNodes(c.body);
      if (n->k != Node::If || n->a.size() != 1) continue;
      auto bit = [](const Node* q, Node::K k) -> int {  // return 0/1 ya da v = 0/1
        E e = q->k != k ? nullptr : k == Node::Return ? q->cond : q->st->k == Stmt::Set && q->st->dst2 < 0 ? q->st->e : nullptr;
        return e && e->isC() && e->val <= 1 ? (int)e->val : -1;
      };
      E c = n->cond;
      if (retBool && n->b.size() <= 1) {
        const Node* o = n->b.size() == 1 ? n->b[0] : i + 1 < s.size() ? s[i + 1] : nullptr;
        const int x = bit(n->a[0], Node::Return), y = o ? bit(o, Node::Return) : -1;
        if (x >= 0 && y >= 0 && x != y) {
          if (n->b.empty()) s.erase(s.begin() + (ptrdiff_t)i + 1);
          n->k = Node::Return, n->cond = x ? c : simplify(f, f.un(Op::LNot, 1, c));
          n->a.clear(), n->b.clear();
          continue;
        }
      }
      if (n->b.size() == 1) {
        const int x = bit(n->a[0], Node::Code), y = bit(n->b[0], Node::Code);
        if (x < 0 || y < 0 || x == y || n->a[0]->st->dst < 0 || n->a[0]->st->dst != n->b[0]->st->dst || T.var[(size_t)n->a[0]->st->dst] != Types::BoolT) continue;
        Stmt* t = n->a[0]->st;
        t->e = x ? c : simplify(f, f.un(Op::LNot, 1, c));
        n->k = Node::Code, n->st = t, n->cond = nullptr;
        n->a.clear(), n->b.clear();
      }
    }
  }

  void run() {
    leaveSSA(f);
    nameKeys(f);
    T.solve();
    std::vector<std::unique_ptr<Node>> pool;
    int gotos = 0;
    Seq root = structure(f, pool, gotos);
    out.gotos = gotos;
    joinResults(root);
    readVar.assign(f.vars.size(), 0);
    findReads(root);
    findBools(root);
    if (!C) boolNodes(root);
    findNonneg();
    findKinds();
    placeDecls(root);
    nameAll(root);
    // Gövde önce yazılır: kullanılan yapılar ve yığın nesneleri o sırada belli olur
    body(root, 1);
    std::vector<CodeLine> code = std::move(out.lines);
    out.lines.clear();
    std::vector<CodeLine> st;
    structs(st);
    out.lines = std::move(st);
    if (C) externs();
    emit(0, signature().add(" {"), f.F.va);
    if (f.F.go) {
      if (const std::string s = go::prototype(f.P, f.F.va); !s.empty()) emit(1, R{}.add(Tok::Comment, "// " + s), 0);
      if (f.checks) emit(1, R{}.add(Tok::Comment, std::format("// Go'nun eklediği {} sınır denetimi yazılmadı", f.checks)), 0);
    }
    if (f.sehHandler) {
      R r;
      r.add(Tok::Comment, "// istisna işleyicisi: " + f.P.label(f.sehHandler));
      emit(1, r, 0);
    }
    if (f.F.ehPad && f.F.ehKind == EhBlock::Catch) {
      std::map<int, std::string, std::greater<>> kinds;
      for (auto& b : f.P.ehOf(f.F.ehOwner))
        if (b.pad && b.kind == EhBlock::Catch && b.handler == f.F.va) kinds[b.index] = b.type;
      std::string s;
      for (auto& [k, t] : kinds) s += (s.empty() ? "" : ", ") + (kinds.size() > 1 ? std::format("{}: {}", k, t) : t);
      emit(1, R{}.add(Tok::Comment, (kinds.size() > 1 ? "// yakalanan (secici): " : "// yakalanan: ") + s), 0);
    }
    if (!C) {
      std::set<std::string> said;
      for (auto& b : f.P.ehOf(f.F.va)) {
        if (b.kind == EhBlock::Cleanup || b.kind == EhBlock::Filter) continue;
        if (b.pad && b.kind == EhBlock::Catch) {  // GCC: bir aralığın bütün catch'leri aynı yere gider
          std::string t;
          bool first = true;
          for (auto& q : f.P.ehOf(f.F.va))
            if (q.pad && q.kind == EhBlock::Catch && q.handler == b.handler) first &= !(t.empty() && &q != &b), t += (t.empty() ? "" : " | ") + q.type;
          if (first) emit(1, R{}.add(Tok::Comment, std::format("// try ({:X}-{:X}): catch ({}) -> {}", b.begin, b.end, t, f.P.label(b.handler)), b.handler), 0);
          continue;
        }
        std::string s = b.kind == EhBlock::Catch ? "// try" : "// __try";
        if (b.begin) s += std::format(" ({:X}-{:X})", b.begin, b.end);
        const std::string to = b.inside ? std::format("{:X} adresinden sürer", b.handler) : f.P.label(b.handler);
        if (b.kind == EhBlock::Catch) s += ": catch (" + b.type + ") -> " + to;
        else if (b.kind == EhBlock::Finally) s += ": her durumda " + to;
        else s += ": hata olursa " + to + (b.filter ? ", süzgeç " + f.P.label(b.filter) : "");
        if (!said.insert(s).second) continue;
        R r;
        r.add(Tok::Comment, s, b.inside ? 0 : b.handler);
        emit(1, r, 0);
      }
    }
    size_t decls = 0;
    std::vector<u8> used(f.frame.size(), 0);
    for (auto& l : code)
      for (auto& t : l.tokens)
        if (t.kind == Tok::Var && t.var <= -2) used[(size_t)(-2 - t.var)] = 1;
    for (size_t i = 0; i < f.frame.size(); i++) {
      if (!used[i]) continue;
      R r = type(T.frame[i], regName[i]);
      fixVar(r, -2 - (int)i);
      r.add(";");
      emit(1, r, 0), decls++;
    }
    for (auto& [off, n] : loose) emit(1, std::format("uint8_t {}[64];", n)), decls++;
    if (usesVa) emit(1, C ? "char* args;" : "va_list args;"), decls++;
    // Aynı tipteki değişkenler tek satırda
    std::map<std::string, std::vector<int>> by;
    std::vector<std::string> order;
    for (int v : topDecl) {
      if (f.F.ehFrame && f.vars[(size_t)v].kind == VK::Entry) {  // sahibi olan fonksiyonun değişkeni
        R r = type(T.var[(size_t)v], name[(size_t)v]);
        fixVar(r, v);
        const Var& x = f.vars[(size_t)v];
        r.add(";  ").add(Tok::Comment, x.reg >= 0 ? "// " + f.P.label(f.F.ehOwner) + " içindeki " + x86::regName(x.reg < 16 ? x86::Reg{x86::RC::Gpr, (u8)x.reg} : x86::Reg{x86::RC::Xmm, (u8)(x.reg - 16)}, x.reg < 16 ? f.ps : 16)
                                  : !f.x64 && x.slot == -0x18 && f.F.ehKind != EhBlock::Catch ? "// EXCEPTION_POINTERS*: oluşan istisna"
                                                  : std::format("// {} içindeki {} ({}{:#x})", f.P.label(f.F.ehOwner), x.slot > 0 ? "parametre" : "yerel", x.slot < 0 ? "-" : "", std::abs(x.slot)));
        emit(1, r, 0), decls++;
        continue;
      }
      const std::string t = T.text(T.var[(size_t)v]);
      if (by[t].empty()) order.push_back(t);
      by[t].push_back(v);
    }
    for (auto& t : order) {
      R r;
      const auto& vs = by[t];
      const bool ptr = t.ends_with('*') || (T[T.var[(size_t)vs[0]]].k == CType::Ptr && T[T.var[(size_t)vs[0]]].name.empty());
      for (size_t i = 0; i < vs.size(); i++) {
        if (ptr || !i) {
          if (i) r.add(";"), emit(1, r, 0), decls++, r = R{};
          r = type(T.var[(size_t)vs[i]], name[(size_t)vs[i]]);
          fixVar(r, vs[i]);
        } else {
          r.add(", ").add(Tok::Var, name[(size_t)vs[i]], 0, vs[i]);
        }
      }
      r.add(";");
      emit(1, r, 0), decls++;
    }
    if (usesVa) {
      const std::string last = f.paramVars.empty() ? "" : name[(size_t)f.paramVars.back()];
      emit(1, std::format("va_start(args, {});", last)), decls++;
    }
    if (decls) emit(0, "");
    const size_t bodyAt = out.lines.size();
    out.lines.insert(out.lines.end(), std::make_move_iterator(code.begin()), std::make_move_iterator(code.end()));
    emit(0, "}");
    if (!C) numbers(), variables();
    if (!C) remarks(bodyAt);
    for (auto& [at, u] : callUses) out.calls.push_back(std::move(u));
    for (size_t i = 0; i < T.structs.size(); i++)
      if (f.C && f.C->ownerOf(f.F.va) >= 0 && T.structs[i].name == f.C->classes[(size_t)f.C->ownerOf(f.F.va)].name)
        for (auto& q : T.structs[i].f) out.thisFields.push_back({q.off, (u8)std::min(q.size, 255), false, T.isFloat(q.type)});
  }
  // Kullanıcının seçtiği sayı biçimleri
  void numbers() {
    if (f.ov->numbers.empty()) return;
    for (CodeLine& l : out.lines) {
      int d = 0;  // satırdaki kayma
      for (CodeToken& t : l.tokens) {
        t.pos = (u32)((int)t.pos + d);
        if (t.var <= 0 || (t.kind != Tok::Number && t.kind != Tok::String && t.kind != Tok::Keyword)) continue;
        auto it = f.ov->numbers.find({l.va ? l.va : f.F.va, t.ref});
        if (it == f.ov->numbers.end()) continue;
        const std::string s = numberText(t.ref, t.var, it->second);
        if (s.empty()) continue;
        l.text.replace(t.pos, t.len, s);
        d += (int)s.size() - (int)t.len;
        t.len = (u32)s.size();
        t.kind = it->second[0] == '=' ? Tok::Keyword : it->second[0] == 'c' ? Tok::String : Tok::Number;
      }
    }
  }
  void variables() {
    std::unordered_set<int> seen;
    auto add = [&](int v, int param) {
      if (!f.key[(size_t)v].empty() && !name[(size_t)v].empty() && seen.insert(v).second) out.vars.push_back({v, f.key[(size_t)v], name[(size_t)v], T.text(T.var[(size_t)v]), param});
    };
    for (size_t i = 0; i < f.paramVars.size(); i++) add(f.paramVars[i], (int)i);
    for (int v : seenOrder) add(v, -1);
    for (size_t i = 0; i < f.frame.size(); i++)
      if (!regName[i].empty()) out.vars.push_back({-2 - (int)i, regionKey(f.frame[i].first), regName[i], T.text(T.frame[i]), -1});
  }
  // Kullanıcının yorumları ve analizin notları, ilgili komutu üreten satırın sonuna yazılır; satırı bulunamayan
  // yorumlar adresiyle birlikte gövdenin başına konur.
  void remarks(size_t bodyAt) {
    std::vector<std::pair<Program::Remark, const nester::Block*>> all;
    for (auto& b : f.F.blocks)
      for (auto& r : f.P.remarks(b.start, b.end)) all.push_back({std::move(r), &b});
    if (all.empty()) return;
    std::unordered_map<u64, size_t> call;
    std::vector<std::pair<u64, size_t>> by;
    for (size_t i = bodyAt; i < out.lines.size(); i++) {
      if (out.lines[i].va) by.push_back({out.lines[i].va, i});
      for (auto& t : out.lines[i].tokens)
        if (t.at) call.try_emplace(t.at, i);
    }
    std::sort(by.begin(), by.end());
    std::vector<CodeLine> top;
    for (auto& [r, b] : all) {
      std::string s = r.text;
      for (char& c : s)
        if ((u8)c < 0x20) c = ' ';
      size_t k = 0;
      if (auto it = call.find(r.va); it != call.end()) k = it->second;
      else if (auto at = std::upper_bound(by.begin(), by.end(), std::pair(r.va, ~(size_t)0)); at != by.begin() && std::prev(at)->first >= b->start) k = std::prev(at)->second;
      if (!k || (r.va == f.F.va && r.user)) {
        if (!r.user) continue;
        CodeLine l;
        l.text = "  // " + (r.va == f.F.va ? s : std::format("{:X}: {}", r.va, s));
        l.va = r.va;
        l.tokens.push_back({2, (u32)l.text.size() - 2, Tok::Comment});
        top.push_back(std::move(l));
        continue;
      }
      CodeLine& l = out.lines[k];
      const bool have = !l.tokens.empty() && l.tokens.back().kind == Tok::Comment && l.tokens.back().pos + l.tokens.back().len == l.text.size() && l.text.compare(l.tokens.back().pos, 2, "//") == 0;
      if (have && l.text.find(s, l.tokens.back().pos) != std::string::npos) continue;
      if (!have) l.text += "  ", l.tokens.push_back({(u32)l.text.size(), 0, Tok::Comment});
      const std::string add = (have ? ", " : "// ") + s;
      l.text += add, l.tokens.back().len += (u32)add.size();
    }
    out.lines.insert(out.lines.begin() + (ptrdiff_t)bodyAt, std::make_move_iterator(top.begin()), std::make_move_iterator(top.end()));
  }
  // Doğrulama için: genel adresler ve çağrılan fonksiyonlar özgün görüntüdeki yerlerine bağlanır
  void externs() {
    for (auto& [va, g] : globals) {
      if (f.P.functionIndex(va) >= 0) continue;
      int ty = g.second;
      u32 cnt = 0;
      while (T[ty].k == CType::Array) ty = T[ty].to, cnt = 1;
      const std::string t = T.text(T.ptrTo(ty));
      if (cnt) emit(0, std::format("#define {} (({})(IMG + 0x{:X}))", g.first, t, va - f.I.base));
      else emit(0, std::format("#define {} (*({})(IMG + 0x{:X}))", g.first, t, va - f.I.base));
    }
    for (auto& [va, n] : callees) {
      if (va == f.F.va) continue;
      const CallInfo* ci = calleeSig.count(va) ? calleeSig[va] : nullptr;
      emit(0, std::format("extern void* p_{:X};", va));
      if (!ci) {
        emit(0, std::format("#define {} p_{:X}", n, va));
        continue;
      }
      if (ci->sig.retCode == "pz" && f.C)  // döndürülen sınıf işaretçisinin adı bildirilmemiş olabilir
        for (auto& c : f.C->classes)
          if (c.name + "*" == ci->sig.retType) {
            emit(0, std::format("typedef struct {0} {0};", sanitize(c.name)));
            break;
          }
      auto t = [&](int size, bool flt) { return T.text(size >= 16 ? T.vecType(size, 'i') : flt ? (size == 4 ? Types::F4 : Types::F8) : T.intType(size, false)); };
      const Signature& g = ci->sig;
      std::string s = !g.retSize ? "void" : !g.retCode.empty() && ApiParam::sizeOfCode(g.retCode, f.x64) == g.retSize ? T.text(T.fromCode(g.retCode, g.retType)) : T.text(g.retSize >= 16 ? T.vecType(g.retSize, 'i') : g.retFloat ? (g.retSize == 4 ? Types::F4 : Types::F8) : T.intType(g.retSize, g.retSize < 4));
      static const std::map<char, const char*> cv = {{'s', "__stdcall "}, {'t', "__fastcall "}, {'f', "__fastcall "}, {'c', "__cdecl "}};
      s += " (";
      if (auto it = cv.find(g.conv); it != cv.end() && !f.x64) s += it->second;
      s += "*)(";
      const size_t np = g.varargs ? std::min<size_t>(g.params.size(), 1) : g.params.size();
      for (size_t i = 0; i < np; i++) s += (i ? ", " : "") + (g.params[i].code.starts_with("p") ? std::string("void*") : g.params[i].size == 16 && g.params[i].type.starts_with("__m128") ? g.params[i].type : t(g.params[i].size, g.params[i].isFloat)) + (!i && thisCall(g) ? ", int" : "");
      if (g.varargs) s += ", ...";
      if (g.params.empty()) s += "void";
      tellOpaque();
      emit(0, std::format("#define {} (({}))p_{:X})", n, s, va));
    }
  }
};
}  // namespace

void emitC(Func& f, Decompiled& out, const DecompileOptions& o) { Printer(f, out, o).run(); }

}  // namespace nester::ir
