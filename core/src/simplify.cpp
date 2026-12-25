// İfade sadeleştirme: sabitler, maskeler, genişletmeler, karşılaştırmalar, sabite bölme, derleyici kalıpları.
#include <intrin.h>

#include <cmath>

#include "backend.h"
#include "ir.h"

namespace nester::ir {

// ---------------------------------------------------------------- özellikler
bool mathIntrin(std::string_view n) {
  static const std::unordered_set<std::string_view> s = {"sin", "cos", "tan", "asin", "acos", "atan", "atan2", "sinh", "cosh", "tanh", "exp", "log", "log2", "log10", "pow", "fmod", "remainder", "rint", "floor", "ceil", "trunc", "ldexp", "fma", "__f2xm1"};
  return s.count(n) != 0;
}
int intrinKind(const char* n) {  // 0 saf, 1 bellek/durum okur, 2 etkili
  auto pre = [&](const char* p) { return strncmp(n, p, strlen(p)) == 0; };
  if (n[0] != '_') return pre("memcpy") || pre("memset") || pre("memmove") || pre("strcpy") || pre("wcscpy") ? 2 : pre("memcmp") || pre("strlen") || pre("wcslen") || pre("strcmp") || pre("wcscmp") ? 1 : 0;
  if (pre("_mm")) return strstr(n, "fence") || strstr(n, "setcsr") ? 2 : strstr(n, "getcsr") ? 1 : 0;
  if (pre("__str_dtor") || pre("__wstr_dtor") || pre("__str_set") || pre("__wstr_set")) return 2;
  if (pre("__str_data") || pre("__wstr_data") || pre("__asm_out") || pre("__read") || pre("__load80") || pre("__scan") || pre("__fnstcw")) return 1;
  if (pre("__asm") || pre("_Interlocked") || pre("_interlocked") || pre("__stos") || pre("__write") || pre("__store80") || pre("__cpuid") || pre("__rd") || pre("_xgetbv") || pre("__syscall") ||
      pre("__debugbreak") || pre("__halt") || pre("__ud2") || pre("__fastfail") || pre("__fldcw") || pre("__cmpxchg16b"))
    return 2;
  return 0;
}

bool pure(E e) {
  if (e->is(Op::Load) || e->is(Op::Call) || e->is(Op::Result) || (e->is(Op::Intrin) && intrinKind(e->name))) return false;
  for (u32 i = 0; i < e->n; i++)
    if (!pure(e->k[i])) return false;
  return true;
}
bool hasLoad(E e) {
  if (e->is(Op::Load) || (e->is(Op::Intrin) && intrinKind(e->name) == 1)) return true;
  for (u32 i = 0; i < e->n; i++)
    if (hasLoad(e->k[i])) return true;
  return false;
}
bool hasEffect(E e) {
  if (e->is(Op::Call) || (e->is(Op::Intrin) && intrinKind(e->name) == 2)) return true;
  for (u32 i = 0; i < e->n; i++)
    if (hasEffect(e->k[i])) return true;
  return false;
}
bool sameExpr(E a, E b) {
  if (a == b) return true;
  if (a->op != b->op || a->size != b->size || a->aux != b->aux || a->var != b->var || a->val != b->val || a->n != b->n) return false;
  if (a->is(Op::Undef)) return false;
  if (a->isC() && a->size > 8 && a->hi != b->hi) return false;
  if (a->is(Op::Intrin) && strcmp(a->name, b->name)) return false;
  if (a->is(Op::Call)) return false;
  for (u32 i = 0; i < a->n; i++)
    if (!sameExpr(a->k[i], b->k[i])) return false;
  return true;
}
bool isBool(E e) {
  switch (e->op) {
    case Op::LNot: case Op::Eq: case Op::Ne: case Op::ULt: case Op::ULe: case Op::SLt: case Op::SLe: case Op::FEq: case Op::FNe: case Op::FLt: case Op::FLe: case Op::LAnd: case Op::LOr:
    case Op::Cond: return true;
    case Op::Const: return e->size == 1 && e->val <= 1;
    case Op::Select: return e->size == 1 && isBool(e->k[1]) && isBool(e->k[2]);
    case Op::Intrin: return !strcmp(e->name, "__unordered") || !strncmp(e->name, "_interlockedbit", 15);
    default: return false;
  }
}

namespace {
struct Folder {
  Func& f;

  E C(u64 v, int s) { return f.c(v, s); }
  E c16(u64 lo, u64 hi, int size) {
    E e = f.c(lo, size);
    e->hi = hi;
    return e;
  }
  E un(Op o, int s, E a) { return fold(f.un(o, s, a)); }
  E bin(Op o, int s, E a, E b) { return fold(f.bin(o, s, a, b)); }
  E ext(E a, int off, int s) { return off == 0 && a->size == s ? a : fold(f.ext(a, off, s)); }
  E zx(E a, int s) { return a->size == s ? a : a->size > s ? ext(a, 0, s) : un(Op::ZExt, s, a); }
  E sx(E a, int s) { return a->size == s ? a : a->size > s ? ext(a, 0, s) : un(Op::SExt, s, a); }
  E lnot(E a) { return un(Op::LNot, 1, a); }
  E cl(E a) { return f.clone(a); }
  // Değişkense tanımına bakar (yalnız saf tanımlar); dönen ağaç tanıma aittir, kullanılacaksa kopyalanmalı
  E look(E e) const {
    if (!e->is(Op::Var)) return e;
    const Var& v = f.vars[(size_t)e->var];
    return v.def && !v.def->dead && v.def->k == Stmt::Set && v.def->dst == e->var && v.def->dst2 < 0 && v.def->e && v.def->e->size == e->size && pure(v.def->e) ? v.def->e : e;
  }
  static bool sameP(E a, E b) { return sameExpr(a, b) && pure(a); }
  static bool pow2(u64 v) { return v && !(v & (v - 1)); }
  static int log2(u64 v) {
    unsigned long i;
    _BitScanReverse64(&i, v);
    return (int)i;
  }
  static bool isMask(E e, int bits, int size) { return e->isC() && (e->val & maskOf(size)) == (bits >= 64 ? ~0ull : (1ull << bits) - 1); }

  // x * katsayı biçiminde okur (x: katsayısı alınmış ifade)
  static std::pair<E, u64> factor(E e) {
    if (e->is(Op::Mul) && e->k[1]->isC()) return {e->k[0], e->k[1]->val};
    if (e->is(Op::Shl) && e->k[1]->isC() && e->k[1]->val < 64) return {e->k[0], (1ull << e->k[1]->val) & maskOf(e->size)};
    if (e->is(Op::Neg)) return {e->k[0], maskOf(e->size)};
    return {e, 1};
  }
  E mulC(E x, u64 k) { return bin(Op::Mul, x->size, x, C(k, x->size)); }

  // 1 olabilecek bitler (kesin olmayan yerde hepsi)
  u64 maybe(E e, int depth = 0) const {
    if (e->size > 8) return ~0ull;
    const u64 m = maskOf(e->size);
    if (depth > 12) return m;
    auto k = [&](int i) { return maybe(e->k[i], depth + 1); };
    switch (e->op) {
      case Op::Const: return e->val & m;
      case Op::And: return k(0) & k(1);
      case Op::Or: case Op::Xor: return (k(0) | k(1)) & m;
      case Op::Shl: return e->k[1]->isC() && e->k[1]->val < 64 ? (k(0) << e->k[1]->val) & m : m;
      case Op::Shr: return e->k[1]->isC() && e->k[1]->val < 64 ? k(0) >> e->k[1]->val : m;
      case Op::ZExt: return k(0) & m;
      case Op::Extract: return e->aux < 8 ? (k(0) >> (e->aux * 8)) & m : 0;
      case Op::Select: return (k(1) | k(2)) & m;
      case Op::Mul:
        if (e->k[1]->isC()) {
          const u64 p = k(0), c = e->k[1]->val & m;
          if (p <= 1) return p ? c : 0;  // bool * c
          if (pow2(c)) return (p << log2(c)) & m;
        }
        return m;
      case Op::Add: {
        const u64 p = k(0), q = k(1);
        if (!(p & q)) return p | q;  // elde yok
        const int h = log2(p | q);  // ikisi de < 2^(h+1): toplam h+1. bite taşabilir
        return h >= 62 ? m : ((4ull << h) - 1) & m;
      }
      case Op::Var: {
        E d = look(e);
        return d != e ? maybe(d, depth + 1) & m : m;
      }
      default: return isBool(e) ? 1 : m;
    }
  }
  // Bitleri çakışmayan veya/xor/toplam ağacından istenen bitlere hiç dokunmayan saf parçaları atar
  E drop(E z, u64 want, int depth = 0) {
    if (depth > 12 || z->size > 8) return z;
    if (z->is(Op::Extract) && !z->aux && z->n == 1) {
      E y = drop(z->k[0], want, depth + 1);
      return y == z->k[0] ? z : ext(y, 0, z->size);
    }
    if (z->is(Op::ZExt)) {
      E y = drop(z->k[0], want & maskOf(z->k[0]->size), depth + 1);
      return y == z->k[0] ? z : zx(y, z->size);
    }
    if ((z->is(Op::Shr) || z->is(Op::Shl)) && z->n == 2 && z->k[1]->isC() && z->k[1]->val < (u64)z->size * 8) {
      // (x >> k) için x'in gereken bitleri want << k, (x << k) için want >> k
      const int k = (int)z->k[1]->val;
      E y = drop(z->k[0], (z->is(Op::Shr) ? want << k : want >> k) & maskOf(z->size), depth + 1);
      return y == z->k[0] ? z : bin(z->op, z->size, y, z->k[1]);
    }
    if (z->is(Op::Var)) {  // saf tanımın gereken parçası kopyalanır
      E d = look(z);
      if (d == z || d->size != z->size) return z;
      E y = drop(d, want, depth + 1);
      return y == d ? z : cl(y);
    }
    if (z->n != 2 || !(z->is(Op::Or) || z->is(Op::Xor) || z->is(Op::Add))) return z;
    E x = z->k[0], y = z->k[1];
    const u64 px = maybe(x), py = maybe(y);
    if (z->is(Op::Add) && (px & py)) return z;  // elde taşabilir
    if (!(px & want) && pure(x)) return drop(y, want, depth + 1);
    if (!(py & want) && pure(y)) return drop(x, want, depth + 1);
    E x2 = drop(x, want, depth + 1), y2 = drop(y, want, depth + 1);
    if (x2 == x && y2 == y) return z;
    return bin(z->is(Op::Add) ? Op::Or : z->op, z->size, x2, y2);
  }

  // ---------------------------------------------------------------- sabite bölme
  // floor(x * M / 2^sh) == floor(x / d), x < 2^n ise d; değilse 0
  static u64 udivisor(u64 M, bool top, int sh, int n, int maxBits) {
    // M' = M + (top ? 2^n : 0); koşul: 0 <= M'*d - 2^sh <= 2^(sh-n) (x en çok maxBits bit)
    if (sh < n || sh > 127 || (!M && !top)) return 0;
    double m = (double)M + (top ? std::ldexp(1.0, n) : 0.0);
    double q = std::ldexp(1.0, sh) / m;
    if (q < 2 || q > 9.0e18) return 0;
    for (u64 d : {(u64)std::llround(q), (u64)std::llround(q) + 1, (u64)std::llround(q) - 1}) {
      if (d < 2) continue;
      u64 hi, lo = _umul128(M, d, &hi);
      if (top) {
        if (n == 64) hi += d;
        else {
          u64 t = d << n;  // n == 32
          hi += n == 32 ? d >> 32 : 0;
          lo += t;
          hi += lo < t;
        }
      }
      // fark = M'*d - 2^sh
      u64 ph = sh >= 64 ? 1ull << (sh - 64) : 0, pl = sh < 64 ? 1ull << sh : 0;
      if (hi < ph || (hi == ph && lo < pl)) continue;
      u64 dl = lo - pl, dh = hi - ph - (lo < pl);
      int lim = sh - maxBits;
      u64 lh = lim >= 64 ? 1ull << (lim - 64) : 0, ll = lim < 64 ? 1ull << lim : 0;
      if (dh < lh || (dh == lh && dl <= ll)) return d;
    }
    return 0;
  }
  // İşaretli: trunc(x / d) = floor(x * M' / 2^sh) + (x < 0)
  static u64 sdivisor(u64 M, int sh, int n) {  // M' = M, işaretsiz ve < 2^n
    if (sh < n || sh > 126 || !M) return 0;
    double q = std::ldexp(1.0, sh) / (double)M;
    if (q < 2 || q > 4.0e18) return 0;
    for (u64 d : {(u64)std::llround(q), (u64)std::llround(q) + 1, (u64)std::llround(q) - 1}) {
      if (d < 2) continue;
      u64 hi, lo = _umul128(M, d, &hi);
      u64 ph = sh >= 64 ? 1ull << (sh - 64) : 0, pl = sh < 64 ? 1ull << sh : 0;
      if (hi < ph || (hi == ph && lo <= pl)) continue;
      u64 dl = lo - pl, dh = hi - ph - (lo < pl);
      int lim = sh - (n - 1);
      u64 lh = lim >= 64 ? 1ull << (lim - 64) : 0, ll = lim < 64 ? 1ull << lim : 0;
      if (dh < lh || (dh == lh && dl <= ll)) return d;
    }
    return 0;
  }
  // x'in ön kaydırması: Shr(y, k) -> (y, k)
  std::pair<E, int> preShift(E x) const {
    E r = look(x);
    if (r->is(Op::Shr) && r->k[1]->isC() && r->k[1]->val < 63) return {r->k[0], (int)r->k[1]->val};
    if (r->is(Op::UDiv) && r->k[1]->isC() && pow2(r->k[1]->val)) return {r->k[0], log2(r->k[1]->val)};
    return {x, 0};
  }
  E udivBy(E x, u64 d) {
    auto [y, k] = preShift(x);
    if (k && d <= (maskOf(x->size) >> k)) return f.bin(Op::UDiv, x->size, cl(y), C(d << k, x->size));
    return f.bin(Op::UDiv, x->size, cl(x), C(d, x->size));
  }
  // e >> s (s: ek kaydırma) bir sabite bölme mi?
  E asUDiv(E e, int s) {
    const int n = e->size * 8;
    if (e->size < 4) return nullptr;
    E t = look(e);
    if (t->is(Op::MulHU) && t->k[1]->isC()) {
      auto [y, k] = preShift(t->k[0]);
      if (u64 d = udivisor(t->k[1]->val, false, n + s, n, n - k)) return udivBy(t->k[0], d);
      return nullptr;
    }
    // ((x - t) >> 1) + t,  t = MulHU(x, M)
    if (t->is(Op::Add))
      for (int i = 0; i < 2; i++) {
        E a = look(t->k[i]), b = t->k[1 - i], m = look(b);
        if (!a->is(Op::Shr) || !a->k[1]->isC(1) || !m->is(Op::MulHU) || !m->k[1]->isC()) continue;
        E sub = look(a->k[0]);
        if (!sub->is(Op::Sub) || !sameExpr(look(sub->k[1]), m) || !sameExpr(look(sub->k[0]), look(m->k[0]))) continue;
        if (u64 d = udivisor(m->k[1]->val, true, n + s + 1, n, n)) return udivBy(m->k[0], d);
      }
    // 64 bit çarpımla 32 bit bölme
    if (e->size == 8 && t->is(Op::Mul) && t->k[1]->isC()) {
      E x = look(t->k[0]);
      if (x->is(Op::ZExt) && x->k[0]->size == 4 && s >= 32)
        if (u64 d = udivisor(t->k[1]->val, false, s, 32, 32); d && d <= 0xFFFFFFFF) return f.un(Op::ZExt, 8, udivBy(x->k[0], d));
    }
    return nullptr;
  }
  // q = floor(x*M/2^sh) biçimini açar: x, bölen
  bool signedQuot(E q, E& x, i64& div) const {
    const int n = q->size * 8;
    if (q->size < 4) return false;
    int s = 0;
    E t = look(q);
    if (t->is(Op::Sar) && t->k[1]->isC()) s = (int)t->k[1]->val, t = look(t->k[0]);
    bool neg = false, add = false, sub = false;
    E m = t, other = nullptr;
    if (t->is(Op::Add)) {
      for (int i = 0; i < 2; i++)
        if (look(t->k[i])->is(Op::MulHS)) m = look(t->k[i]), other = t->k[1 - i], add = true;
    } else if (t->is(Op::Sub)) {
      if (look(t->k[0])->is(Op::MulHS)) m = look(t->k[0]), other = t->k[1], sub = true;
      else if (look(t->k[1])->is(Op::MulHS)) return false;
    }
    if (m->is(Op::MulHS) && m->k[1]->isC()) {
      if (other && !sameExpr(look(other), look(m->k[0]))) return false;
      i64 M = signExt(m->k[1]->val, m->size);
      u64 A;
      if (add) {
        if (M >= 0) return false;
        A = m->k[1]->val;  // M + 2^n
      } else if (sub) {
        if (M <= 0) return false;
        A = (0 - m->k[1]->val) & maskOf(m->size), neg = true;
      } else {
        neg = M < 0;
        A = neg ? (u64)-M : (u64)M;
      }
      u64 d = sdivisor(A, n + s, n);
      if (!d || neg) return false;  // negatif bölenler ayrı biçimde; şimdilik çevrilmez
      x = m->k[0], div = (i64)d;
      return true;
    }
    // Extract(Sar(Mul8(SExt x, M), k), 0, 4)
    return false;
  }
  E asSDiv(E e) {  // e = Add(a, b)
    for (int i = 0; i < 2; i++) {
      E q = e->k[i], s = look(e->k[1 - i]);
      E x;
      i64 d;
      if (s->is(Op::Shr) && s->k[1]->isC((u64)e->size * 8 - 1) && (sameExpr(s->k[0], q) || sameExpr(look(s->k[0]), look(q))) && signedQuot(q, x, d))
        return f.bin(Op::SDiv, e->size, cl(x), C((u64)d, e->size));
    }
    return nullptr;
  }
  // Toplam ağacını terimlere ayırır; aynı terimleri birleştirir, x - (x/d)*d kalıplarını kalana çevirir.
  struct Term2 {
    E x;
    u64 k;
  };
  static bool gather(E e, u64 k, std::vector<Term2>& t, u64& c, int depth) {
    if (depth > 12 || t.size() > 16) return false;
    if (e->isC()) return c += e->val * k, true;
    if (e->is(Op::Add)) return gather(e->k[0], k, t, c, depth + 1) && gather(e->k[1], k, t, c, depth + 1);
    if (e->is(Op::Sub)) return gather(e->k[0], k, t, c, depth + 1) && gather(e->k[1], 0 - k, t, c, depth + 1);
    auto [x, m] = factor(e);
    if (x != e && m != 1 && (x->is(Op::Add) || x->is(Op::Sub))) return t.push_back({x, k * m}), true;
    t.push_back({x, k * m});
    return true;
  }
  E linear(E e) {
    std::vector<Term2> t;
    u64 c = 0;
    const int s = e->size;
    const u64 m = maskOf(s);
    if (!gather(e, 1, t, c, 0) || t.size() < 3) return nullptr;
    bool hit = false;
    for (size_t i = 0; i < t.size(); i++)
      for (size_t j = i + 1; j < t.size();) {
        if (sameP(t[i].x, t[j].x)) t[i].k += t[j].k, t.erase(t.begin() + (ptrdiff_t)j), hit = true;
        else j++;
      }
    for (size_t i = 0; i < t.size(); i++) {
      E d = look(t[i].x);
      if ((!d->is(Op::UDiv) && !d->is(Op::SDiv)) || !d->k[1]->isC()) continue;
      const u64 dv = d->k[1]->val;
      for (size_t j = 0; j < t.size(); j++)
        if (j != i && sameP(look(t[j].x), look(d->k[0])) && ((t[j].k * dv + t[i].k) & m) == 0) {
          t[i] = {f.bin(d->is(Op::UDiv) ? Op::UMod : Op::SMod, s, cl(t[j].x), C(dv, s)), t[j].k};
          t.erase(t.begin() + (ptrdiff_t)j);
          hit = true;
          break;
        }
    }
    if (!hit) return nullptr;
    // Önce artı, sonra eksi terimler
    E r = nullptr;
    for (int pass = 0; pass < 2; pass++)
      for (auto& x : t) {
        i64 k = signExt(x.k & m, s);
        if (!k || (k < 0) != (pass == 1)) continue;
        u64 a = k < 0 ? 0 - (u64)k : (u64)k;
        E v = a == 1 ? x.x : f.bin(Op::Mul, s, x.x, C(a, s));
        if (!r) r = k < 0 ? f.un(Op::Neg, s, v) : v;
        else r = f.bin(k < 0 ? Op::Sub : Op::Add, s, r, v);
      }
    if (!r) return C(c, s);
    return (c & m) ? f.bin(Op::Add, s, r, C(c, s)) : r;
  }

  bool isSign(E s, E x) const {  // s == Sar(x, w-1)
    s = look(s);
    return s->is(Op::Sar) && s->k[1]->isC((u64)x->size * 8 - 1) && (sameExpr(s->k[0], x) || sameExpr(look(s->k[0]), look(x)));
  }

  // ---------------------------------------------------------------- bayraklar -> koşul
  E condBase(int cc, E fl) {  // cc çift
    const Fl k = (Fl)fl->aux;
    auto zero = [&](E x) { return C(0, x->size); };
    auto bad = [&]() -> E {
      E e = f.un(Op::Intrin, 1, C((u64)cc, 4));
      e->name = "__flag";
      return e;
    };
    auto res = [&](E r) -> E {  // sonuçtan: ZF, SF (OF = CF = 0 varsayımı dışında)
      if (cc == 4) return bin(Op::Eq, 1, r, zero(r));
      if (cc == 8) return bin(Op::SLt, 1, r, zero(r));
      return nullptr;
    };
    if (!fl->n && k != Fl::Unknown) return bad();
    switch (k) {
      case Fl::Sub: {
        E a = fl->k[0], b = fl->k[1];
        switch (cc) {
          case 2: return bin(Op::ULt, 1, a, b);
          case 4: return bin(Op::Eq, 1, a, b);
          case 6: return bin(Op::ULe, 1, a, b);
          case 8: { E r = bin(Op::Sub, a->size, a, b); return bin(Op::SLt, 1, r, zero(r)); }
          case 12: return bin(Op::SLt, 1, a, b);
          case 14: return bin(Op::SLe, 1, a, b);
          case 0: { E e = f.intrin("__sub_overflow", 1, {a, b}); return e; }
          default: return bad();
        }
      }
      case Fl::Add: {
        E a = fl->k[0], b = fl->k[1];
        const int s = a->size;
        switch (cc) {
          case 2: { E r = bin(Op::Add, s, a, cl(b)); return bin(Op::ULt, 1, r, b); }
          case 6: { E z = bin(Op::Add, s, cl(a), cl(b)); E r = bin(Op::Add, s, a, cl(b)); return bin(Op::LOr, 1, bin(Op::ULt, 1, r, b), bin(Op::Eq, 1, z, zero(z))); }
          case 4: case 8: return res(bin(Op::Add, s, a, b));
          case 12: if (b->isC() && b->val != (maskOf(s) >> 1) + 1) return bin(Op::SLt, 1, a, C(0 - b->val, s)); return bin(Op::SLt, 1, a, un(Op::Neg, s, b));
          case 14: if (b->isC() && b->val != (maskOf(s) >> 1) + 1) return bin(Op::SLe, 1, a, C(0 - b->val, s)); return bin(Op::SLe, 1, a, un(Op::Neg, s, b));
          case 0: return f.intrin("__add_overflow", 1, {a, b});
          default: return bad();
        }
      }
      case Fl::Logic: {
        E r = fl->k[0];
        switch (cc) {
          case 0: case 2: return C(0, 1);
          case 4: case 6: return bin(Op::Eq, 1, r, zero(r));
          case 8: case 12: return bin(Op::SLt, 1, r, zero(r));
          case 14: return bin(Op::SLe, 1, r, zero(r));
          default: {
            E e = f.intrin("__parity", 1, {ext(r, 0, 1)});
            return e;
          }
        }
      }
      case Fl::Inc: case Fl::Dec: {
        E a = fl->k[0];
        const int s = a->size;
        const u64 one = k == Fl::Inc ? 1 : maskOf(s), lim = k == Fl::Inc ? maskOf(s) : 1;
        switch (cc) {
          case 4: case 8: return res(bin(Op::Add, s, a, C(one, s)));
          case 12: return bin(Op::SLt, 1, a, C(lim, s));
          case 14: return bin(Op::SLe, 1, a, C(lim, s));
          case 0: return bin(Op::Eq, 1, a, C(k == Fl::Inc ? maskOf(s) >> 1 : (maskOf(s) >> 1) + 1, s));
          default: return bad();
        }
      }
      case Fl::Shl: case Fl::Shr: case Fl::Sar: {
        E r = fl->k[0], a = fl->k[1], n = fl->k[2];
        const int w = a->size * 8;
        if (cc == 2 || cc == 6) {
          E carry;
          if (n->isC() && n->val >= 1 && n->val <= (u64)w) carry = bin(Op::Ne, 1, bin(Op::And, a->size, a, C(k == Fl::Shl ? 1ull << (w - n->val) : 1ull << (n->val - 1), a->size)), C(0, a->size));
          else return bad();
          return cc == 2 ? carry : bin(Op::LOr, 1, carry, bin(Op::Eq, 1, r, zero(r)));
        }
        if (cc == 12) return bin(Op::SLt, 1, r, zero(r));
        if (cc == 14) return bin(Op::SLe, 1, r, zero(r));
        if (E x = res(r)) return x;
        return bad();
      }
      case Fl::MulU: case Fl::MulS:
        if (cc == 0 || cc == 2) return f.intrin(k == Fl::MulU ? "__umul_overflow" : "__smul_overflow", 1, {fl->k[0], fl->k[1]});
        return bad();
      case Fl::Fcmp: {
        E a = fl->k[0], b = fl->k[1];
        switch (cc) {
          case 2: return lnot(bin(Op::FLe, 1, b, a));
          case 4: return bin(Op::FEq, 1, a, b);
          case 6: return lnot(bin(Op::FLt, 1, b, a));
          case 10: return f.intrin("__unordered", 1, {a, b});
          case 0: case 8: case 12: return C(0, 1);
          default: return bin(Op::FEq, 1, a, b);
        }
      }
      case Fl::Bt: {
        E v = fl->k[0], n = fl->k[1];
        if (cc != 2) return bad();
        if (isBool(v)) return v;
        if (n->isC()) return bin(Op::Ne, 1, bin(Op::And, v->size, v, C(1ull << n->val, v->size)), zero(v));
        return bin(Op::Ne, 1, bin(Op::And, v->size, bin(Op::Shr, v->size, v, ext(n, 0, 1)), C(1, v->size)), zero(v));
      }
      case Fl::Zero:
        if (cc == 4 || cc == 2) return bin(Op::Eq, 1, fl->k[0], zero(fl->k[0]));
        return bad();
      case Fl::Adc: case Fl::Sbb: {
        E a = fl->k[0], b = fl->k[1], c = fl->k[2];
        const int s = a->size;
        if (k == Fl::Sbb && (cc == 2 || cc == 12)) {
          E lt = look(c);
          if (lt->is(Op::ULt) && lt->k[0]->size == s && s <= 4)
            return bin(cc == 2 ? Op::ULt : Op::SLt, 1, bin(Op::Concat, s * 2, a, cl(lt->k[0])), bin(Op::Concat, s * 2, b, cl(lt->k[1])));
          if (cc == 2) return bin(Op::LOr, 1, bin(Op::ULt, 1, cl(a), cl(b)), bin(Op::LAnd, 1, bin(Op::Eq, 1, a, b), c));
          return bad();
        }
        if (cc == 4 || cc == 8) {
          Op o = k == Fl::Adc ? Op::Add : Op::Sub;
          return res(bin(o, s, bin(o, s, a, b), zx(c, s)));
        }
        return bad();
      }
      case Fl::Fsw: {
        // sahf: k0 = __fsw(..) üst baytı
        E x = fl->k[0];
        if (fl->n == 1 && x->is(Op::Extract) && x->aux == 1) {
          E w = x->k[0];
          if (w->is(Op::Intrin) && !strcmp(w->name, "__fsw")) {
            E q = look(w->k[0]);
            if (q->is(Op::Flags) && q->n == 2) {
              E y = f.bin(Op::Flags, 1, cl(q->k[0]), cl(q->k[1]));
              y->aux = (u16)Fl::Fcmp;
              return condBase(cc, y);
            }
          }
        }
        return bad();
      }
      case Fl::Unknown:
        if (fl->val == 1 && fl->n == 2) {  // memcmp
          E r = fl->k[0];
          if (cc == 4) return bin(Op::Eq, 1, r, zero(r));
          if (cc == 2 || cc == 12) return bin(Op::SLt, 1, r, zero(r));
          if (cc == 6 || cc == 14) return bin(Op::SLe, 1, r, zero(r));
        }
        return bad();
      default: return bad();
    }
  }
  // test ah, C (x87 durum sözcüğü)
  E fswTest(int cc, E r) {
    E x = r;
    u64 m = 0xFF;
    if (x->is(Op::ZExt)) x = x->k[0];
    if (x->is(Op::And) && x->k[1]->isC()) m = x->k[1]->val, x = x->k[0];
    int shift = 0;
    if (x->is(Op::Extract) && x->aux == 1) x = x->k[0];
    else if (x->size >= 2 && m >= 0x100) shift = 8;
    else return nullptr;
    m >>= shift;
    if (x->is(Op::ZExt)) x = x->k[0];
    x = look(x);
    if (!x->is(Op::Intrin) || strcmp(x->name, "__fsw")) return nullptr;
    E q = look(x->k[0]);
    if (!q->is(Op::Flags) || q->n != 2) return nullptr;
    E a = cl(q->k[0]), b = cl(q->k[1]);
    bool neg = cc & 1;
    E e = nullptr;
    if ((cc & ~1) == 4) {  // sonuç sıfır mı
      switch (m) {
        case 0x41: case 0x45: e = bin(Op::FLt, 1, b, a); break;
        case 0x01: case 0x05: e = bin(Op::FLe, 1, b, a); break;
        case 0x40: case 0x44: e = bin(Op::FNe, 1, a, b); break;
        case 0x04: e = lnot(f.intrin("__unordered", 1, {a, b})); break;
        default: return nullptr;
      }
    } else if ((cc & ~1) == 10) {
      switch (m) {
        case 0x05: e = lnot(bin(Op::FLt, 1, a, b)); break;
        case 0x44: e = lnot(bin(Op::FEq, 1, a, b)); break;
        case 0x41: e = lnot(bin(Op::LOr, 1, bin(Op::FLt, 1, a, b), bin(Op::FEq, 1, cl(a), cl(b)))); break;
        default: return nullptr;
      }
    } else {
      return nullptr;
    }
    return neg ? lnot(e) : e;
  }
  E cond(int cc, E fl) {
    if (fl->aux == (u16)Fl::Logic)
      if (E e = fswTest(cc, fl->k[0])) return e;
    E e = condBase(cc & ~1, fl);
    return cc & 1 ? lnot(e) : e;
  }

  // ---------------------------------------------------------------- 64 bitlik çiftler (x86)
  // hi = a.hi op b.hi op taşıma, lo = a.lo op b.lo  ->  Concat(a) op Concat(b)
  E wideOf(E x) {
    x = look(x);
    return x->is(Op::Var) || hasLoad(x) || hasEffect(x) || countNodes(x, 40) >= 40 ? nullptr : x;
  }
  // İki yarım kendiliğinden bir bütün mü: aynı 8 baytın parçaları (2), yan yana iki yığın parametresi (1), iki sabit (0); değilse -1
  int mates(E h, E l) {
    if (h->isC() && l->isC()) return 0;
    if (h->is(Op::Extract) && l->is(Op::Extract) && h->aux == l->aux + l->size && sameP(h->k[0], l->k[0])) return 2;
    if (h->is(Op::Var) && l->is(Op::Var)) {
      const Var &a = f.vars[(size_t)h->var], &b = f.vars[(size_t)l->var];
      if (a.kind != VK::Param || b.kind != VK::Param || f.sig.known || (size_t)a.slot >= f.sig.params.size() || (size_t)b.slot >= f.sig.params.size()) return -1;
      const ParamInfo &p = f.sig.params[(size_t)a.slot], &q = f.sig.params[(size_t)b.slot];
      return p.kind == ParamInfo::Stack && q.kind == ParamInfo::Stack && p.where == q.where + 4 ? 1 : -1;
    }
    return -1;
  }
  E pair64(E hi, E lo) {
    const int s = lo->size;
    E h = look(hi), l = look(lo);
    // Yarım yarım yapılan bit işlemi: (x.üst & y.üst : x.alt & y.alt)  ->  x & y
    if (h->op == l->op && h->is(Op::Not) && mates(h->k[0], l->k[0]) > 0) return un(Op::Not, s * 2, bin(Op::Concat, s * 2, cl(h->k[0]), cl(l->k[0])));
    if (h->op == l->op && (h->is(Op::And) || h->is(Op::Or) || h->is(Op::Xor)))
      for (int i = 0; i < 2; i++) {
        E a = h->k[0], b = h->k[1], c = l->k[i], d = l->k[1 - i];
        const int p = mates(a, c), q = mates(b, d);
        if (std::max(p, q) < 1 || (std::min(p, q) < 0 && std::max(p, q) < 2) || !pure(h) || !pure(l)) continue;
        return bin(h->op, s * 2, bin(Op::Concat, s * 2, cl(a), cl(c)), bin(Op::Concat, s * 2, cl(b), cl(d)));
      }
    // (a * c)'nin üst yarısı + b * c   ->   (b:a) * c
    if (l->is(Op::Mul)) {
      E a = l->k[0], c = l->k[1];
      auto high = [&](E x) { x = look(x); return x->is(Op::MulHU) && ((sameP(x->k[0], a) && sameP(x->k[1], c)) || (sameP(x->k[0], c) && sameP(x->k[1], a))); };
      if (high(h)) return bin(Op::Mul, s * 2, zx(cl(a), s * 2), zx(cl(c), s * 2));
      if (h->is(Op::Add)) {
        std::vector<E> tm;
        std::function<void(E, int)> flat = [&](E x, int d) {
          E y = look(x);
          if (y->is(Op::Add) && d < 4) flat(y->k[0], d + 1), flat(y->k[1], d + 1);
          else tm.push_back(x);
        };
        flat(h, 0);
        E ah = nullptr, ch = nullptr;
        bool mh = false, bad = false;
        for (E x : tm) {
          E y = look(x);
          if (!mh && high(x)) mh = true;
          else if (y->is(Op::Mul) && !ah && (sameP(y->k[0], c) || sameP(y->k[1], c))) ah = sameP(y->k[0], c) ? y->k[1] : y->k[0];
          else if (y->is(Op::Mul) && !ch && (sameP(y->k[0], a) || sameP(y->k[1], a))) ch = sameP(y->k[0], a) ? y->k[1] : y->k[0];
          else bad = true;
        }
        if (mh && !bad && (ah || ch)) {
          auto w = [&](E x, E l0) { return x ? bin(Op::Concat, s * 2, cl(x), cl(l0)) : zx(cl(l0), s * 2); };
          return bin(Op::Mul, s * 2, w(ah, a), w(ch, c));
        }
      }
    }
    if ((h->is(Op::Add) || h->is(Op::Sub)) && (l->is(Op::Add) || l->is(Op::Sub))) {
      // h = (ah op bh) op ZExt(ULt(..))
      E carry = nullptr, rest = nullptr;
      if (h->is(Op::Sub)) carry = h->k[1], rest = h->k[0];
      else
        for (int i = 0; i < 2; i++) {
          E z = look(h->k[i]);
          if (z->is(Op::ZExt) && isBool(look(z->k[0]))) carry = h->k[i], rest = h->k[1 - i];
        }
      if (!carry) return nullptr;
      E z = look(carry);
      if (!z->is(Op::ZExt)) return nullptr;
      E lt = look(z->k[0]);
      if (!lt->is(Op::ULt)) return nullptr;
      E r = look(rest);
      if (l->is(Op::Add) && h->is(Op::Add)) {
        // taşıma: (al + bl) < bl
        E sum = look(lt->k[0]);
        E al = l->k[0], bl = l->k[1];
        bool same = sameExpr(sum, l) || sameExpr(lt->k[0], lo);
        E cmp = lt->k[1];
        if (!same) return nullptr;
        if (sameExpr(cmp, al)) std::swap(al, bl);
        else if (!sameExpr(cmp, bl)) return nullptr;
        E ah, bh;
        if (r->is(Op::Add)) ah = r->k[0], bh = r->k[1];
        else ah = rest, bh = C(0, s);
        // Hangisi hangisinin üst yarısı? Aynı 8 baytlığın parçaları varsa eşleştir
        auto mate = [&](E H, E L) { return L->is(Op::Extract) && H->is(Op::Extract) && H->aux == L->aux + s && sameExpr(H->k[0], L->k[0]); };
        if (mate(bh, al) || mate(ah, bl)) std::swap(ah, bh);
        // Hangi üst yarının hangi alt yarıya ait olduğu toplamı değiştirmez; daha sade çıkan eşleme seçilir
        auto cost = [&](E x) {
          int n = 0;
          walk(x, [&](E y) { n += y->is(Op::Concat) ? 8 : 1; });
          return n;
        };
        E p1 = bin(Op::Concat, s * 2, cl(ah), cl(al)), q1 = bin(Op::Concat, s * 2, cl(bh), cl(bl));
        E p2 = bin(Op::Concat, s * 2, cl(bh), cl(al)), q2 = bin(Op::Concat, s * 2, cl(ah), cl(bl));
        if (cost(p2) + cost(q2) < cost(p1) + cost(q1)) p1 = p2, q1 = q2;
        return bin(Op::Add, s * 2, p1, q1);
      }
      if (h->is(Op::Sub)) {
        // borç: al < bl ; lo = al - bl (sabitse al + (-c))
        E al = lt->k[0], bl = lt->k[1];
        bool ok = (l->is(Op::Sub) && sameExpr(l->k[0], al) && sameExpr(l->k[1], bl)) || (l->is(Op::Add) && bl->isC() && l->k[1]->isC((0 - bl->val) & maskOf(s)) && sameExpr(l->k[0], al));
        if (!ok) return nullptr;
        E ah, bh;
        if (r->is(Op::Sub)) ah = r->k[0], bh = r->k[1];
        else if (r->is(Op::Add) && r->k[1]->isC()) ah = r->k[0], bh = C(0 - r->k[1]->val, s);
        else ah = rest, bh = C(0, s);
        return bin(Op::Sub, s * 2, bin(Op::Concat, s * 2, cl(ah), cl(al)), bin(Op::Concat, s * 2, cl(bh), cl(bl)));
      }
    }
    // 64 x 64 (ya da 64 x 32) çarpım: lo = al*bl ; hi = üst(al*bl) + ah*bl + al*bh
    if (l->is(Op::Mul) && h->is(Op::Add)) {
      std::vector<E> t;
      std::function<void(E, int)> flat = [&](E e, int d) {
        E r = look(e);
        if (r->is(Op::Add) && d < 4) flat(r->k[0], d + 1), flat(r->k[1], d + 1);
        else t.push_back(r);
      };
      flat(h, 0);
      E al = l->k[0], bl = l->k[1], ah = nullptr, bh = nullptr;
      bool up = false, ok = t.size() == 2 || t.size() == 3;
      for (E x : t) {
        if (x->is(Op::MulHU) && ((sameExpr(x->k[0], al) && sameExpr(x->k[1], bl)) || (sameExpr(x->k[0], bl) && sameExpr(x->k[1], al)))) up = true;
        else if (x->is(Op::Mul)) {
          int i = sameExpr(x->k[1], bl) ? 0 : sameExpr(x->k[0], bl) ? 1 : -1;
          if (i >= 0 && !ah) ah = x->k[i];
          else {
            i = sameExpr(x->k[1], al) ? 0 : sameExpr(x->k[0], al) ? 1 : -1;
            if (i >= 0 && !bh) bh = x->k[i];
            else ok = false;
          }
        } else {
          ok = false;
        }
      }
      if (ok && up) {
        auto full = [&](E H, E L) { return H ? bin(Op::Concat, s * 2, cl(H), cl(L)) : zx(cl(L), s * 2); };
        return bin(Op::Mul, s * 2, full(ah, al), full(bh, bl));
      }
    }
    // Kaydırma: hi = x >> (n-k), lo = x << k
    if (h->is(Op::Shr) && h->k[1]->isC()) {
      auto [x, k] = factor(l);
      if (pow2(k) && k > 1 && (u64)log2(k) + h->k[1]->val == (u64)s * 8 && sameExpr(look(h->k[0]), look(x))) return bin(Op::Shl, s * 2, zx(cl(x), s * 2), C((u64)log2(k), 1));
    }
    // 64 bit negatif: neg lo ; adc hi,0 ; neg hi
    if (h->is(Op::Neg) && l->is(Op::Neg)) {
      E r = look(h->k[0]);
      if (r->is(Op::Add))
        for (int i = 0; i < 2; i++) {
          E z = look(r->k[i]);
          if (!z->is(Op::ZExt)) continue;
          E t = look(z->k[0]);
          if (t->is(Op::Ne) && t->k[1]->isC(0) && sameExpr(t->k[0], l->k[0])) return un(Op::Neg, s * 2, bin(Op::Concat, s * 2, cl(r->k[1 - i]), cl(l->k[0])));
        }
    }
    // İkisi de aynı seçim / aynı bit işlemi
    if (h->op == l->op && (h->is(Op::And) || h->is(Op::Or) || h->is(Op::Xor))) {
      auto half = [&](E H, E L) { return (H->is(Op::Extract) && L->is(Op::Extract) && H->aux == L->aux + s && sameExpr(H->k[0], L->k[0])) || (H->isC() && L->isC()); };
      if (half(h->k[0], l->k[0]) && half(h->k[1], l->k[1]) && !(h->k[0]->isC() && h->k[1]->isC()))
        return bin(h->op, s * 2, bin(Op::Concat, s * 2, cl(h->k[0]), cl(l->k[0])), bin(Op::Concat, s * 2, cl(h->k[1]), cl(l->k[1])));
    }
    if (h->is(Op::MulHU) && l->is(Op::Mul) && ((sameExpr(h->k[0], l->k[0]) && sameExpr(h->k[1], l->k[1])) || (sameExpr(h->k[0], l->k[1]) && sameExpr(h->k[1], l->k[0]))))
      return bin(Op::Mul, s * 2, zx(cl(h->k[0]), s * 2), zx(cl(h->k[1]), s * 2));
    if (h->is(Op::MulHS) && l->is(Op::Mul) && ((sameExpr(h->k[0], l->k[0]) && sameExpr(h->k[1], l->k[1])) || (sameExpr(h->k[0], l->k[1]) && sameExpr(h->k[1], l->k[0]))))
      return bin(Op::Mul, s * 2, sx(cl(h->k[0]), s * 2), sx(cl(h->k[1]), s * 2));
    // shld hi,lo,n ; shl lo,n
    if (h->is(Op::Extract) && h->aux == s) {
      E w = look(h->k[0]);
      if (w->size == s * 2 && l->is(Op::Extract) && l->aux == 0 && sameExpr(look(l->k[0]), w)) return cl(w);
      // Üst yarı bir işlemin üst yarısı, alt yarı aynı işlemin daraltılmış hâli
      if (w->size == s * 2) {
        E x = ext(cl(w), 0, s);
        if (sameExpr(x, lo) || sameExpr(look(x), l) || sameExpr(x, l)) return cl(h->k[0]);
      }
    }
    return nullptr;
  }

  E fold(E e);
  E foldBin(E e);
  E movedBase(E a, i64 by);
  E foldCmp(E e);
  E foldExtract(E e);
  E foldInsert(E e);
  E foldSelect(E e);
};

// Yığın adresi + sabit; ait olduğu nesne değişmez
E Folder::movedBase(E a, i64 by) {
  E r = f.stack((i64)a->val + by);
  if (f.anchored) r->hi = a->hi - (u64)by;
  return r;
}
E Folder::foldCmp(E e) {
  if ((e->is(Op::Eq) || e->is(Op::Ne)) && e->k[1]->isC() && !e->k[1]->val && e->k[0]->is(Op::And))
    if (E x = fswTest(e->is(Op::Eq) ? 4 : 5, e->k[0])) return x;
  E a = e->k[0], b = e->k[1];
  const int s = a->size;
  const u64 m = maskOf(s);
  const bool eq = e->is(Op::Eq) || e->is(Op::Ne);
  if (s > 8) return e;
  if (a->isC() && b->isC()) return C(evalCmp(e->op, s, a->val, b->val), 1);
  if (sameP(a, b)) return C(e->is(Op::Eq) || e->is(Op::ULe) || e->is(Op::SLe), 1);
  if (eq && a->isC()) std::swap(e->k[0], e->k[1]), std::swap(a, b);
  auto neg = [&](E x) { return e->is(Op::Ne) ? lnot(x) : x; };
  if (eq && a->is(Op::Stack) && b->is(Op::Stack)) return neg(C(a->val == b->val, 1));
  if (eq)  // x == x / 100 * 100  ->  x % 100 == 0
    for (int g = 0; g < 2; g++) {
      E x = g ? b : a, p = g ? a : b;
      if (!p->is(Op::Mul) || !p->k[1]->isC() || !(p->k[0]->is(Op::SDiv) || p->k[0]->is(Op::UDiv)) || !p->k[0]->k[1]->isC(p->k[1]->val) || !p->k[1]->val || !sameP(p->k[0]->k[0], x)) continue;
      return bin(e->op, 1, bin(p->k[0]->is(Op::SDiv) ? Op::SMod : Op::UMod, s, x, C(p->k[1]->val, s)), C(0, s));
    }
  if (eq && b->isC()) {
    const u64 c = b->val;
    if (a->is(Op::Stack) && c == 0) return neg(C(0, 1));
    if (isBool(a)) return c == 0 ? neg(lnot(a)) : c == 1 ? neg(a) : neg(C(0, 1));
    switch (a->op) {
      case Op::ZExt: {
        E x = a->k[0];
        if (c > maskOf(x->size)) return neg(C(0, 1));
        return bin(e->op, 1, x, C(c, x->size));
      }
      case Op::SExt: {
        E x = a->k[0];
        if ((u64)signExt(c & maskOf(x->size), x->size) != (u64)signExt(c, s) && ((u64)signExt(c & maskOf(x->size), x->size) & m) != c) return neg(C(0, 1));
        return bin(e->op, 1, x, C(c, x->size));
      }
      case Op::Add:
        if (a->k[1]->isC()) return bin(e->op, 1, a->k[0], C(c - a->k[1]->val, s));
        if (c == 0 && a->k[1]->is(Op::Neg)) return bin(e->op, 1, a->k[0], a->k[1]->k[0]);
        break;
      case Op::Sub:
        if (c == 0) return bin(e->op, 1, a->k[0], a->k[1]);
        break;
      case Op::Xor:
        if (a->k[1]->isC()) return bin(e->op, 1, a->k[0], C(c ^ a->k[1]->val, s));
        if (c == 0) return bin(e->op, 1, a->k[0], a->k[1]);
        break;
      case Op::Neg: return bin(e->op, 1, a->k[0], C(0 - c, s));
      case Op::Not: return bin(e->op, 1, a->k[0], C(~c, s));
      case Op::Select:
        if (a->k[1]->isC() && a->k[2]->isC()) {
          bool x = a->k[1]->val == c, y = a->k[2]->val == c;
          if (x && y) return neg(C(1, 1));
          if (!x && !y) return neg(C(0, 1));
          return neg(x ? a->k[0] : lnot(a->k[0]));
        }
        break;
      case Op::Or: {
        if (c) break;
        E x = a->k[0], y = a->k[1];
        // lo | hi == 0  ->  tamamı == 0
        if (x->is(Op::Extract) && y->is(Op::Extract) && sameExpr(x->k[0], y->k[0]) && std::abs(x->aux - y->aux) == s && x->k[0]->size == s * 2) return bin(e->op, 1, x->k[0], C(0, s * 2));
        if (x->isC() || y->isC()) { if ((x->isC() ? x : y)->val) return neg(C(0, 1)); }
        break;
      }
      case Op::And:
        // (x & 1<<k) == 1<<k -> != 0
        if (a->k[1]->isC() && pow2(a->k[1]->val) && c == a->k[1]->val) return neg(bin(Op::Ne, 1, a, C(0, s)));
        if (c == 0 && a->k[1]->isC(1) && a->k[0]->is(Op::ZExt) && isBool(a->k[0]->k[0])) return neg(lnot(a->k[0]->k[0]));
        // (x >> k) & 1 == 0 -> x & (1 << k) == 0
        if (c == 0 && a->k[1]->isC() && a->k[0]->is(Op::Shr) && a->k[0]->k[1]->isC() && a->k[0]->k[1]->val < (u64)s * 8 && (a->k[1]->val << a->k[0]->k[1]->val & m) >> a->k[0]->k[1]->val == a->k[1]->val)
          return bin(e->op, 1, bin(Op::And, s, a->k[0]->k[0], C(a->k[1]->val << a->k[0]->k[1]->val, s)), C(0, s));
        break;
      case Op::Shr:
        if (c == 0 && a->k[1]->isC(s * 8 - 1)) return neg(bin(Op::SLe, 1, C(0, s), a->k[0]));
        break;
      case Op::Concat:
        if (c == 0 && a->k[0]->isC(0)) return bin(e->op, 1, a->k[1], C(0, a->k[1]->size));
        break;
      default: break;
    }
    return e;
  }
  if (eq) {
    if (a->op == b->op && (a->is(Op::ZExt) || a->is(Op::SExt)) && a->k[0]->size == b->k[0]->size) return bin(e->op, 1, a->k[0], b->k[0]);
    if (a->is(Op::Add) && b->is(Op::Add) && a->k[1]->isC() && b->k[1]->isC()) return bin(e->op, 1, a->k[0], bin(Op::Add, s, b->k[0], C(b->k[1]->val - a->k[1]->val, s)));
    return e;
  }
  const bool sg = e->is(Op::SLt) || e->is(Op::SLe), lt = e->is(Op::ULt) || e->is(Op::SLt);
  // Genişletmeler
  auto nonneg = [&](E x) { return x->is(Op::ZExt) || (x->isC() && signExt(x->val, s) >= 0); };
  if (sg && nonneg(a) && nonneg(b)) return bin(lt ? Op::ULt : Op::ULe, 1, a, b);
  auto narrow = [&](Op x) -> E {
    int n = 0;
    for (E y : {a, b})
      if (y->is(x)) n = std::max(n, (int)y->k[0]->size);
    if (!n) return nullptr;
    auto cut = [&](E y) -> E {
      if (y->is(x) && y->k[0]->size <= n) return x == Op::ZExt ? zx(y->k[0], n) : sx(y->k[0], n);
      if (y->isC() && (x == Op::ZExt ? y->val <= maskOf(n) : ((u64)signExt(y->val & maskOf(n), n) & m) == y->val)) return C(y->val, n);
      return nullptr;
    };
    bool okA = (a->is(x) && a->k[0]->size <= n) || (a->isC() && (x == Op::ZExt ? a->val <= maskOf(n) : ((u64)signExt(a->val & maskOf(n), n) & m) == a->val));
    bool okB = (b->is(x) && b->k[0]->size <= n) || (b->isC() && (x == Op::ZExt ? b->val <= maskOf(n) : ((u64)signExt(b->val & maskOf(n), n) & m) == b->val));
    if (!okA || !okB) return nullptr;
    E p = cut(a), q = cut(b);
    return bin(e->op, 1, p, q);
  };
  if (!sg)
    if (E r = narrow(Op::ZExt)) return r;
  if (sg)
    if (E r = narrow(Op::SExt)) return r;
  // 1 baytlık (movsx yerine doğrudan) sabit sınırlar
  if (b->isC()) {
    const u64 c = b->val;
    const i64 sc = signExt(c, s);
    if (e->is(Op::ULt)) {
      if (c == 0) return C(0, 1);
      if (c == 1) return bin(Op::Eq, 1, a, C(0, s));
      if (a->is(Op::ZExt) && c > maskOf(a->k[0]->size)) return C(1, 1);
    }
    if (e->is(Op::ULe)) {
      if (c == 0) return bin(Op::Eq, 1, a, b);
      if (c == m) return C(1, 1);
      if (a->is(Op::ZExt) && c >= maskOf(a->k[0]->size)) return C(1, 1);
    }
    if (e->is(Op::SLe) && sc == -1) return bin(Op::SLt, 1, a, C(0, s));
    if (e->is(Op::SLt) && sc == 1) return bin(Op::SLe, 1, a, C(0, s));
  }
  if (a->isC()) {
    const u64 c = a->val;
    const i64 sc = signExt(c, s);
    if (e->is(Op::ULt)) {
      if (c == 0) return bin(Op::Ne, 1, b, C(0, s));
      if (c == m) return C(0, 1);
    }
    if (e->is(Op::ULe)) {
      if (c == 0) return C(1, 1);
      if (c == 1) return bin(Op::Ne, 1, b, C(0, s));
    }
    if (e->is(Op::SLt) && sc == -1) return bin(Op::SLe, 1, C(0, s), b);
    if (e->is(Op::SLe) && sc == 1) return bin(Op::SLt, 1, C(0, s), b);
  }
  return e;
}

E Folder::foldExtract(E e) {
  E a = e->k[0];
  const int off = e->aux, n = e->size;
  if (off == 0 && a->size == n) return a;
  switch (a->op) {
    case Op::Undef: return f.undef(n);
    case Op::Const: {
      u64 lo = a->val, hi = a->size > 8 ? a->hi : 0;
      if (off >= 16) return n <= 8 ? C(0, n) : c16(0, 0, n);
      if (n > 8) return off ? e : c16(lo, hi, n);
      if (off >= 8) return C(hi >> ((off - 8) * 8), n);
      u64 v = lo >> (off * 8);
      if (off) v |= hi << (64 - off * 8);
      return C(v, n);
    }
    case Op::Extract: {
      E x = f.ext(a->k[0], a->aux + off, n);
      return fold(x);
    }
    case Op::ZExt: {
      E x = a->k[0];
      if (off >= x->size) return n <= 8 ? C(0, n) : c16(0, 0, n);
      if (off + n <= x->size) return ext(x, off, n);
      if (off == 0) return un(Op::ZExt, n, x);
      return un(Op::ZExt, n, ext(x, off, x->size - off));
    }
    case Op::SExt: {
      E x = a->k[0];
      if (off + n <= x->size) return ext(x, off, n);
      if (off == 0) return un(Op::SExt, n, x);
      if (off >= x->size && x->size <= 8) {
        E t = bin(Op::Sar, x->size, x, C((u64)x->size * 8 - 1, 1));
        return n <= t->size ? ext(t, 0, n) : un(Op::SExt, n, t);
      }
      break;
    }
    case Op::Concat: {
      E hi = a->k[0], lo = a->k[1];
      if (off + n <= lo->size) return ext(lo, off, n);
      if (off >= lo->size) return ext(hi, off - lo->size, n);
      break;
    }
    case Op::Insert: {
      E b = a->k[0], v = a->k[1];
      const int o = a->aux;
      if (off + n <= o || off >= o + v->size) return ext(b, off, n);
      if (off >= o && off + n <= o + v->size) return ext(v, off - o, n);
      if (o >= off && o + v->size <= off + n) {
        E x = f.ins(ext(b, off, n), v, o - off);
        return fold(x);
      }
      break;
    }
    case Op::And: case Op::Or: case Op::Xor: case Op::Not: {
      if (a->size >= 16 && (n == 4 || n == 8) && (a->is(Op::Xor) || a->is(Op::And)))
        for (int i = 0; i < 2; i++)
          if (a->k[i]->isC()) {
            E k = ext(cl(a->k[i]), off, n);
            const u64 sign = 1ull << (n * 8 - 1);
            if (k->isC() && a->is(Op::Xor) && k->val == sign) return un(Op::FNeg, n, ext(a->k[1 - i], off, n));
            if (k->isC() && a->is(Op::And) && k->val == sign - 1) return un(Op::FAbs, n, ext(a->k[1 - i], off, n));
          }
      if (a->is(Op::Not)) return un(Op::Not, n, ext(a->k[0], off, n));
      E x = ext(a->k[0], off, n), y = ext(a->k[1], off, n);
      return bin(a->op, n, x, y);
    }
    case Op::Add: case Op::Sub: case Op::Mul:
      if (off == 0 && a->size <= 16) {
        E x = ext(a->k[0], 0, n), y = ext(a->k[1], 0, n);
        return bin(a->op, n, x, y);
      }
      break;
    case Op::Neg:
      if (off == 0) return un(Op::Neg, n, ext(a->k[0], 0, n));
      break;
    case Op::Shl:
      if (off == 0 && a->k[1]->isC()) return a->k[1]->val >= (u64)n * 8 ? C(0, n) : bin(Op::Shl, n, ext(a->k[0], 0, n), a->k[1]);
      if (a->k[1]->isC() && a->k[1]->val % 8 == 0) {  // (x << 8)'in ikinci baytı x'in ilki
        const int up = (int)std::min<u64>(a->k[1]->val / 8, 64);
        if (off + n <= up) return C(0, n);
        if (off >= up) return ext(a->k[0], off - up, n);
      }
      break;
    case Op::Shr: case Op::Sar:
      if (a->k[1]->isC() && a->k[1]->val % 8 == 0 && off + n + (int)a->k[1]->val / 8 <= a->size) return ext(a->k[0], off + (int)a->k[1]->val / 8, n);
      // Üst bitler sıfır/işaret: Shr(ZExt(x), k) -> daha dar kaydırma
      if (off == 0 && a->is(Op::Shr) && a->k[0]->is(Op::ZExt) && a->k[0]->k[0]->size == n) return a->k[1]->isC() && a->k[1]->val >= (u64)n * 8 ? C(0, n) : bin(Op::Shr, n, a->k[0]->k[0], a->k[1]);
      if (off == 0 && a->is(Op::Sar) && a->k[0]->is(Op::SExt) && a->k[0]->k[0]->size == n && a->k[1]->isC() && a->k[1]->val < (u64)n * 8) return bin(Op::Sar, n, a->k[0]->k[0], a->k[1]);
      break;
    case Op::UDiv: case Op::UMod: case Op::SDiv: case Op::SMod: {
      Op x = a->is(Op::UDiv) || a->is(Op::UMod) ? Op::ZExt : Op::SExt;
      auto fits = [&](E y) { return (y->is(x) && y->k[0]->size == n) || (y->isC() && a->size <= 8 && (x == Op::ZExt ? y->val <= maskOf(n) : ((u64)signExt(y->val & maskOf(n), n) & maskOf(a->size)) == y->val)); };
      if (off == 0 && fits(a->k[0]) && fits(a->k[1])) {
        E p = ext(a->k[0], 0, n), q = ext(a->k[1], 0, n);
        return bin(a->op, n, p, q);
      }
      break;
    }
    case Op::Select: {
      if (n > 8) break;
      E x = ext(a->k[1], off, n), y = ext(a->k[2], off, n);
      return fold(f.sel(a->k[0], x, y));
    }
    case Op::Load:
      if (n <= 8) return fold(f.un(Op::Load, n, bin(Op::Add, a->k[0]->size, a->k[0], C((u64)off, a->k[0]->size))));
      break;
    case Op::Intrin: {
      const Packed* p = packedByName(a->name);
      const bool wide = !p && !strncmp(a->name, "_mm256", 6);
      if (wide) p = packedByName(f.str("_mm" + std::string(a->name + 6)));
      if (!p) {
        if (!strncmp(a->name, "_mm", 3) && strstr(a->name, "set1_") && a->k[0]->size >= n && off % a->k[0]->size + n <= a->k[0]->size) return ext(a->k[0], off % a->k[0]->size, n);
        break;
      }
      const int L = p->lane;
      if (p->op != Op::Undef && L == n && off % L == 0) {
        if (p->form == 'b') {
          if (p->op == Op::Eq) return un(Op::Neg, n, zx(bin(Op::Eq, 1, ext(a->k[0], off, n), ext(a->k[1], off, n)), n));
          return bin(p->op, n, ext(a->k[0], off, n), ext(a->k[1], off, n));
        }
        if (p->form == 's' && a->k[1]->isC()) return bin(p->op, n, ext(a->k[0], off, n), C(a->k[1]->val, 1));
        if (p->form == 'u' && !wide) {
          int sn = p->mn == x86::I_cvtdq2pd || p->mn == x86::I_cvtps2pd ? 4 : p->mn == x86::I_cvtpd2ps || p->mn == x86::I_cvttpd2dq ? 8 : n;
          int so = off / n * sn;
          if (so + sn > a->k[0]->size) return C(0, n);
          return un(p->op, n, ext(a->k[0], so, sn));
        }
      }
      if (wide) break;
      // Karıştırmalar
      auto lane = [&](int o) { return shuffleSource(a, o); };
      if (n <= 4) {
        auto [k, o] = lane(off & ~3);
        if (k >= 0 && a->k[k]->size >= 16) return ext(a->k[k], o + (off & 3), n);
      } else if (n == 8 && off % 4 == 0) {
        auto [k, o] = lane(off);
        auto [k2, o2] = lane(off + 4);
        if (k >= 0 && k == k2 && o2 == o + 4 && a->k[k]->size >= 16) return ext(a->k[k], o, 8);
      }
      break;
    }
    default: break;
  }
  return e;
}

E Folder::foldInsert(E e) {
  E b = e->k[0], v = e->k[1];
  const int off = e->aux, n = e->size, s = v->size;
  if (off == 0 && s == n) return v;
  if (b->is(Op::Undef) && off == 0) return un(Op::ZExt, n, v);
  if (b->isC()) {
    if (v->isC() && n <= 8) return C((b->val & ~(maskOf(s) << (off * 8))) | (v->val << (off * 8)), n);
    if (b->val == 0 && (n <= 8 || b->hi == 0)) {
      if (off == 0) return un(Op::ZExt, n, v);
      if (n <= 8) return bin(Op::Shl, n, un(Op::ZExt, n, v), C((u64)off * 8, 1));
    }
    if (v->isC() && n == 16 && off % 8 == 0 && s == 8) return off ? c16(b->val, v->val, 16) : c16(v->val, b->hi, 16);
  }
  if (b->is(Op::Insert) && b->aux >= off && b->aux + b->k[1]->size <= off + s) return fold(f.ins(b->k[0], v, off));
  if (b->is(Op::ZExt)) {
    E x = b->k[0];
    if (off == 0 && s >= x->size) return un(Op::ZExt, n, v);
    if (off + s <= x->size) return un(Op::ZExt, n, fold(f.ins(x, v, off)));
    if (off == x->size && off + s <= n) return zx(bin(Op::Concat, off + s, v, x), n);
  }
  if (b->is(Op::Concat)) {
    E hi = b->k[0], lo = b->k[1];
    if (off + s <= lo->size) return bin(Op::Concat, n, hi, fold(f.ins(lo, v, off)));
    if (off >= lo->size) return bin(Op::Concat, n, fold(f.ins(hi, v, off - lo->size)), lo);
  }
  if (off == 0 && s * 2 == n && !b->is(Op::Var) && !b->is(Op::Load)) {
    E hi = ext(b, s, s);
    return bin(Op::Concat, n, hi, v);
  }
  if (off == s && s * 2 == n && !b->is(Op::Var) && !b->is(Op::Load)) {
    E lo = ext(b, 0, s);
    return bin(Op::Concat, n, v, lo);
  }
  // Insert(x, Extract(x, off), off) -> x
  if (v->is(Op::Extract) && v->aux == off && sameP(v->k[0], b)) return b;
  return e;
}

E Folder::foldSelect(E e) {
  E c = e->k[0], a = e->k[1], b = e->k[2];
  if (c->isC()) return c->val ? a : b;
  if (sameP(a, b)) return a;
  if (a->is(Op::Undef)) return b;
  if (b->is(Op::Undef)) return a;
  if (c->is(Op::LNot)) return fold(f.sel(c->k[0], b, a));
  const int n = e->size;
  if (a->isC() && b->isC() && n <= 8) {
    if (a->val == 1 && b->val == 0) return zx(c, n);
    if (a->val == 0 && b->val == 1) return zx(lnot(c), n);
  }
  if (n == 1 && isBool(a) && isBool(b)) {
    if (b->isC(0)) return bin(Op::LAnd, 1, c, a);
    if (a->isC(1)) return bin(Op::LOr, 1, c, b);
  }
  if (a->is(Op::ZExt) && b->is(Op::ZExt) && a->k[0]->size == b->k[0]->size) return un(Op::ZExt, n, fold(f.sel(c, a->k[0], b->k[0])));
  if (a->is(Op::ZExt) && b->isC() && b->val <= maskOf(a->k[0]->size) && n <= 8 && !isBool(a->k[0])) return un(Op::ZExt, n, fold(f.sel(c, a->k[0], C(b->val, a->k[0]->size))));
  if (b->is(Op::ZExt) && a->isC() && a->val <= maskOf(b->k[0]->size) && n <= 8 && !isBool(b->k[0])) return un(Op::ZExt, n, fold(f.sel(c, C(a->val, b->k[0]->size), b->k[0])));
  // x < 0 ? -x : x
  if ((c->is(Op::SLt) || c->is(Op::SLe)) && n >= 4 && n <= 8) {
    if (c->k[1]->isC(0) && a->is(Op::Neg) && sameP(a->k[0], b) && sameExpr(c->k[0], b)) return f.intrin(n == 8 ? "llabs" : "abs", n, {b});
    if (c->k[1]->isC(0) && b->is(Op::Neg) && sameP(b->k[0], a) && sameExpr(c->k[0], b->k[0])) return un(Op::Neg, n, f.intrin(n == 8 ? "llabs" : "abs", n, {a}));
    if (c->k[0]->isC(0) && b->is(Op::Neg) && sameP(b->k[0], a) && sameExpr(c->k[1], a)) return f.intrin(n == 8 ? "llabs" : "abs", n, {a});
  }
  return e;
}

E Folder::foldBin(E e) {
  const Op op = e->op;
  const int s = e->size, w = s * 8;
  const u64 m = maskOf(s);
  E a = e->k[0], b = e->k[1];
  const bool comm = op == Op::Add || op == Op::Mul || op == Op::And || op == Op::Or || op == Op::Xor || op == Op::MulHU || op == Op::MulHS;
  if (s <= 8 && a->isC() && b->isC()) {
    bool ok = true;
    u64 v = evalBin(op, s, a->val, b->val, ok);
    if (ok) return C(v, s);
  }
  if (s == 16 && a->isC() && b->isC() && (op == Op::And || op == Op::Or || op == Op::Xor)) {
    u64 x = op == Op::And ? a->val & b->val : op == Op::Or ? a->val | b->val : a->val ^ b->val, y = op == Op::And ? a->hi & b->hi : op == Op::Or ? a->hi | b->hi : a->hi ^ b->hi;
    return c16(x, y, 16);
  }
  if (comm && a->isC() && !b->isC()) std::swap(e->k[0], e->k[1]), std::swap(a, b);
  if (a->is(Op::Undef) || b->is(Op::Undef))
    if (op != Op::And && op != Op::Or) return f.undef(s);
  const bool bc = b->isC() && s <= 8;
  const u64 c = b->val;
  // Seçim ifadesine sabit uygulama
  if (bc && a->is(Op::Select) && a->k[1]->isC() && a->k[2]->isC() && op != Op::Eq) {
    bool k1 = true, k2 = true;
    u64 x = evalBin(op, s, a->k[1]->val, c, k1), y = evalBin(op, s, a->k[2]->val, c, k2);
    if (k1 && k2) return fold(f.sel(a->k[0], C(x, s), C(y, s)));
  }
  switch (op) {
    case Op::Add: {
      if (bc) {
        if (c == 0) return a;
        if (a->is(Op::Stack)) return movedBase(a, signExt(c, s));
        if (a->is(Op::Add) && a->k[1]->isC()) return bin(Op::Add, s, a->k[0], C(a->k[1]->val + c, s));
        if (a->is(Op::Add) && a->k[0]->is(Op::Stack)) return bin(Op::Add, s, movedBase(a->k[0], signExt(c, s)), a->k[1]);
        if (a->is(Op::Sub) && a->k[0]->isC()) return bin(Op::Sub, s, C(a->k[0]->val + c, s), a->k[1]);
        if (a->is(Op::Not) && c == 1) return un(Op::Neg, s, a->k[0]);
        if (a->is(Op::Neg) && c == m && !(a->k[0]->is(Op::ZExt) && isBool(a->k[0]->k[0]))) return un(Op::Not, s, a->k[0]);
        if (a->is(Op::Neg) && a->k[0]->is(Op::ZExt) && isBool(a->k[0]->k[0])) return fold(f.sel(a->k[0]->k[0], C(c - 1, s), C(c, s)));
        if (a->is(Op::ZExt) && isBool(a->k[0]) && s >= 4) return fold(f.sel(a->k[0], C(c + 1, s), C(c, s)));
        return e;
      }
      if (b->is(Op::Stack) && !a->is(Op::Stack)) return bin(Op::Add, s, b, a);
      if (a->is(Op::Add) && a->k[1]->isC()) return bin(Op::Add, s, bin(Op::Add, s, a->k[0], b), a->k[1]);
      if (b->is(Op::Add) && b->k[1]->isC()) return bin(Op::Add, s, bin(Op::Add, s, a, b->k[0]), b->k[1]);
      if (b->is(Op::Add) && b->k[0]->is(Op::Stack)) return bin(Op::Add, s, b->k[0], bin(Op::Add, s, a, b->k[1]));
      if (b->is(Op::Neg)) return bin(Op::Sub, s, a, b->k[0]);
      if (a->is(Op::Neg)) return bin(Op::Sub, s, b, a->k[0]);
      if (a->is(Op::Sub) && sameP(a->k[1], b)) return a->k[0];
      if (b->is(Op::Sub) && sameP(b->k[1], a)) return b->k[0];
      if (E d = asSDiv(e)) return d;
      {
        auto [x, p] = factor(a);
        auto [y, q] = factor(b);
        if (sameP(x, y)) return mulC(x, p + q);
        // x + (x/d)*(-d) -> x % d
        for (int i = 0; i < 2; i++) {
          E dv = look(i ? x : y), num = i ? b : a;
          u64 k = i ? p : q;
          if ((dv->is(Op::UDiv) || dv->is(Op::SDiv)) && dv->k[1]->isC((0 - k) & m) && sameP(look(dv->k[0]), look(num))) return f.bin(dv->is(Op::UDiv) ? Op::UMod : Op::SMod, s, num, C(0 - k, s));
        }
        // (a + x*p) + x*q
        if (a->is(Op::Add))
          for (int i = 0; i < 2; i++) {
            auto [z, r] = factor(a->k[i]);
            if (sameP(z, y) && !(r == 1 && q == 1)) return bin(Op::Add, s, a->k[1 - i], mulC(z, r + q));
          }
      }
      if (s >= 4 && s <= 8)
        if (E l = linear(e)) return l;
      return e;
    }
    case Op::Sub: {
      if (bc) return c == 0 ? a : bin(Op::Add, s, a, C(0 - c, s));
      if (sameP(a, b)) return C(0, s);
      if (a->isC(0)) return un(Op::Neg, s, b);
      if (a->is(Op::Stack) && b->is(Op::Stack)) return C(a->val - b->val, s);
      if (b->is(Op::Neg)) return bin(Op::Add, s, a, b->k[0]);
      if (b->is(Op::Intrin) && !strcmp(b->name, "__end")) {  // (dizi + n) - bitiş(dizi, k)
        std::vector<std::pair<E, i64>> tm;
        i64 k = 0;
        flattenAddr(a, 1, tm, k);
        E bs = b->k[0];
        for (size_t i = 0; i < tm.size(); i++) {
          if (tm[i].second != 1 || !(sameExpr(tm[i].first, bs) || (tm[i].first->is(Op::Stack) && bs->is(Op::Stack)))) continue;
          if (bs->is(Op::Stack)) k += (i64)tm[i].first->val - (i64)bs->val;
          k -= (i64)b->k[1]->val;
          E r = nullptr;
          for (size_t j = 0; j < tm.size(); j++) {
            if (j == i || !tm[j].second) continue;
            E x = tm[j].first;
            if (tm[j].second != 1) x = bin(Op::Mul, s, x, C((u64)tm[j].second, s));
            r = r ? bin(Op::Add, s, r, x) : x;
          }
          return !r ? C((u64)k, s) : k ? bin(Op::Add, s, r, C((u64)k, s)) : r;
        }
      }
      if (b->is(Op::Add) && b->k[1]->isC() && !a->isC()) return bin(Op::Add, s, bin(Op::Sub, s, a, b->k[0]), C(0 - b->k[1]->val, s));
      if (b->is(Op::Add) && b->k[1]->isC() && a->isC()) return bin(Op::Sub, s, C(a->val - b->k[1]->val, s), b->k[0]);
      if (a->is(Op::Add) && a->k[1]->isC()) return bin(Op::Add, s, bin(Op::Sub, s, a->k[0], b), a->k[1]);
      if (a->is(Op::Add) && sameP(a->k[1], b)) return a->k[0];
      if (a->is(Op::Add) && sameP(a->k[0], b)) return a->k[1];
      // abs: (x ^ (x >> 31)) - (x >> 31)
      if (a->is(Op::Xor))
        for (int i = 0; i < 2; i++)
          if (s >= 4 && isSign(b, a->k[i]) && (sameExpr(a->k[1 - i], b) || sameExpr(look(a->k[1 - i]), look(b)))) return f.intrin(s == 8 ? "llabs" : "abs", s, {a->k[i]});
      // x % 2^k (işaretli): ((x + t) & (2^k-1)) - t,  t = (x >> 31) & (2^k-1)
      {
        E t = look(b), l = look(a);
        if (t->is(Op::And) && t->k[1]->isC() && pow2(t->k[1]->val + 1) && l->is(Op::And) && l->k[1]->isC(t->k[1]->val)) {
          E add = look(l->k[0]);
          if (add->is(Op::Add))
            for (int i = 0; i < 2; i++)
              if ((sameExpr(add->k[1 - i], b) || sameExpr(look(add->k[1 - i]), t)) && isSign(t->k[0], add->k[i])) return f.bin(Op::SMod, s, cl(add->k[i]), C(t->k[1]->val + 1, s));
        }
      }
      {
        auto [x, p] = factor(a);
        auto [y, q] = factor(b);
        if (sameP(x, y)) return mulC(x, p - q);
        E dv = look(y);
        if ((dv->is(Op::UDiv) || dv->is(Op::SDiv)) && dv->k[1]->isC(q) && q > 1 && sameP(look(dv->k[0]), look(a))) return f.bin(dv->is(Op::UDiv) ? Op::UMod : Op::SMod, s, a, C(q, s));
        // İşaretli bölme, düzeltme çıkararak: (x*M >> s) - (x >> 31)
        E num;
        i64 d;
        if (signedQuot(a, num, d) && isSign(b, num)) return f.bin(Op::SDiv, s, cl(num), C((u64)d, s));
      }
      if (s >= 4 && s <= 8)
        if (E l = linear(e)) return l;
      return e;
    }
    case Op::Mul: {
      if (bc) {
        if (c == 0 && pure(a)) return C(0, s);
        if (c == 1) return a;
        if (c == m) return un(Op::Neg, s, a);
        if (a->is(Op::Mul) && a->k[1]->isC()) return bin(Op::Mul, s, a->k[0], C(a->k[1]->val * c, s));
        if (a->is(Op::Shl) && a->k[1]->isC() && a->k[1]->val < (u64)w) return bin(Op::Mul, s, a->k[0], C(c << a->k[1]->val, s));
        if (a->is(Op::Neg)) return bin(Op::Mul, s, a->k[0], C(0 - c, s));
        if (a->is(Op::ZExt) && isBool(a->k[0])) return fold(f.sel(a->k[0], C(c, s), C(0, s)));
        if (pow2(c) && log2(c) > 5) { E x = f.bin(Op::Shl, s, a, C((u64)log2(c), 1)); return x; }
      }
      return e;
    }
    case Op::Shl: {
      if (!b->isC()) return e;
      if (c == 0) return a;
      if (c >= (u64)w) return C(0, s);
      if (s > 8) return e;
      if (a->is(Op::Shl) && a->k[1]->isC()) return a->k[1]->val + c >= (u64)w ? C(0, s) : bin(Op::Shl, s, a->k[0], C(a->k[1]->val + c, 1));
      if (a->is(Op::Mul) && a->k[1]->isC()) return bin(Op::Mul, s, a->k[0], C(a->k[1]->val << c, s));
      if (a->is(Op::Shr) && a->k[1]->isC(c)) return bin(Op::And, s, a->k[0], C(m << c, s));
      if (c <= 5) return bin(Op::Mul, s, a, C(1ull << c, s));
      // Shl(And(x, m), c): üst bitler zaten düşüyorsa maskeyi at
      if (a->is(Op::And) && a->k[1]->isC() && ((a->k[1]->val << c) & m) == ((m << c) & m)) return bin(Op::Shl, s, a->k[0], b);
      return e;
    }
    case Op::Shr: {
      if (!b->isC()) return e;
      if (c == 0) return a;
      if (c >= (u64)w) return C(0, s);
      if (E d = asUDiv(a, (int)c)) return fold(d);
      if (s > 8) return e;
      if (a->is(Op::Shr) && a->k[1]->isC()) return bin(Op::Shr, s, a->k[0], C(a->k[1]->val + c, 1));
      if (a->is(Op::UDiv) && a->k[1]->isC() && !pow2(a->k[1]->val) && a->k[1]->val <= (m >> c)) return f.bin(Op::UDiv, s, a->k[0], C(a->k[1]->val << c, s));
      if (a->is(Op::Shl) && a->k[1]->isC(c)) return bin(Op::And, s, a->k[0], C(m >> c, s));
      if (a->is(Op::Mul) && a->k[1]->isC(1ull << c)) return bin(Op::And, s, a->k[0], C(m >> c, s));
      if (a->is(Op::ZExt)) {
        E x = a->k[0];
        return c >= (u64)x->size * 8 ? C(0, s) : un(Op::ZExt, s, bin(Op::Shr, x->size, x, b));
      }
      if (a->is(Op::Concat) && c >= (u64)a->k[1]->size * 8) {
        u64 r = c - (u64)a->k[1]->size * 8;
        E h = a->k[0];
        return zx(r ? bin(Op::Shr, h->size, h, C(r, 1)) : h, s);
      }
      if (a->is(Op::And) && a->k[1]->isC() && (a->k[1]->val >> c) == (m >> c)) return bin(Op::Shr, s, a->k[0], b);
      if (s == 8 && c == 32) return un(Op::ZExt, 8, ext(a, 4, 4));
      return e;
    }
    case Op::Sar: {
      if (!b->isC()) return e;
      if (c == 0) return a;
      if (s > 8) return e;
      const int k = (int)std::min<u64>(c, (u64)w - 1);
      if (a->is(Op::Sar) && a->k[1]->isC()) return bin(Op::Sar, s, a->k[0], C(std::min<u64>(a->k[1]->val + k, (u64)w - 1), 1));
      if (a->is(Op::Shl) && a->k[1]->isC(c) && (w - k) % 8 == 0 && ((w - k) == 8 || (w - k) == 16 || (w - k) == 32)) return sx(ext(a->k[0], 0, (w - k) / 8), s);
      if (a->is(Op::SExt)) {
        E x = a->k[0];
        return un(Op::SExt, s, bin(Op::Sar, x->size, x, C(std::min<u64>(k, (u64)x->size * 8 - 1), 1)));
      }
      if (a->is(Op::ZExt)) return bin(Op::Shr, s, a, b);
      // (x + ((x >> 31) & (2^k-1))) >> k   ve   (x - (x >> 31)) >> 1
      E t = look(a);
      if (k < w - 1 && s >= 4) {
        if (t->is(Op::Add))
          for (int i = 0; i < 2; i++) {
            E y = look(t->k[1 - i]), x = t->k[i];
            if (y->is(Op::And) && y->k[1]->isC((1ull << k) - 1) && isSign(y->k[0], x)) return f.bin(Op::SDiv, s, cl(x), C(1ull << k, s));
            if (y->is(Op::Shr) && y->k[1]->isC((u64)(w - k)) && isSign(y->k[0], x)) return f.bin(Op::SDiv, s, cl(x), C(1ull << k, s));
            if (k == 1 && y->is(Op::Shr) && y->k[1]->isC((u64)w - 1) && sameExpr(look(y->k[0]), look(x))) return f.bin(Op::SDiv, s, cl(x), C(2, s));
          }
        if (t->is(Op::Sub) && k == 1 && isSign(t->k[1], t->k[0])) return f.bin(Op::SDiv, s, cl(t->k[0]), C(2, s));
      }
      return e;
    }
    case Op::And: {
      if (bc) {
        if (c == 0 && pure(a)) return C(0, s);
        if (c == m) return a;
        // Bayrak birleştirmesi ((eski & 0xF72A) + yeni) gibi bitleri çakışmayan parçalardan maske yalnız bazılarını okur
        if (s <= 8) {
          if (!(maybe(a) & c) && pure(a)) return C(0, s);
          if (E z = drop(a, c); z != a) return bin(Op::And, s, z, b);
          if (a->is(Op::Shr) && a->k[1]->isC() && a->k[1]->val < (u64)w)
            if (E z = drop(a->k[0], (c << a->k[1]->val) & m); z != a->k[0]) return bin(Op::And, s, bin(Op::Shr, s, z, a->k[1]), b);
          if (!(maybe(a) & ~c & m)) return a;  // maske olabilecek her biti bırakıyor
          if (pow2(c)) {  // tek bit
            E x = a->n == 2 ? a->k[0] : nullptr, y = a->n == 2 ? a->k[1] : nullptr;
            // Aşağıdan elde gelemiyorsa toplamın biti xor'dur ((OF + SF) * 8 & 8: jl)
            if (a->is(Op::Add) && !((maybe(x) | maybe(y)) & (c - 1))) return bin(Op::And, s, bin(Op::Xor, s, x, y), b);
            if (a->is(Op::Xor) || a->is(Op::Or)) {
              E p = bin(Op::And, s, x, b), q = bin(Op::And, s, y, C(c, s));
              if (!p->is(Op::And) || !q->is(Op::And)) return bin(a->op, s, p, q);  // dağıtmak sadeleştirdiyse
            }
            const int sh = a->is(Op::Shl) && a->k[1]->isC() ? (int)a->k[1]->val : a->is(Op::Mul) && a->k[1]->isC() && pow2(a->k[1]->val) ? log2(a->k[1]->val) : -1;
            if (sh >= 0 && sh <= log2(c)) return bin(a->op, s, bin(Op::And, s, x, C(c >> sh, s)), y);
          }
        }
        if (a->is(Op::And) && a->k[1]->isC()) return bin(Op::And, s, a->k[0], C(a->k[1]->val & c, s));
        for (int z : {1, 2, 4})
          if (z < s && c == maskOf(z)) return zx(ext(a, 0, z), s);
        if (a->is(Op::ZExt)) {
          E x = a->k[0];
          if (isBool(x) && x->size == 1) return c & 1 ? a : C(0, s);
          return zx(bin(Op::And, x->size, x, C(c, x->size)), s);
        }
        if (a->is(Op::SExt) && c <= (maskOf(a->k[0]->size) >> 1)) return zx(bin(Op::And, a->k[0]->size, a->k[0], C(c, a->k[0]->size)), s);
        if (a->is(Op::Neg) && a->k[0]->is(Op::ZExt) && isBool(a->k[0]->k[0])) return fold(f.sel(a->k[0]->k[0], C(c, s), C(0, s)));
        if (a->is(Op::Shr) && a->k[1]->isC() && a->k[1]->val < (u64)w && c == (m >> a->k[1]->val)) return a;
        if (a->is(Op::Shl) && a->k[1]->isC() && a->k[1]->val < (u64)w && c == ((m << a->k[1]->val) & m)) return a;
        if (a->is(Op::Insert) && a->aux == 0 && a->k[1]->size < s && c <= maskOf(a->k[1]->size)) return zx(bin(Op::And, a->k[1]->size, a->k[1], C(c, a->k[1]->size)), s);
        if (a->is(Op::Concat) && c <= maskOf(a->k[1]->size)) return zx(bin(Op::And, a->k[1]->size, a->k[1], C(c, a->k[1]->size)), s);
      }
      if (sameP(a, b)) return a;
      if (a->is(Op::Not) && sameP(a->k[0], b)) return C(0, s);
      if (b->is(Op::Not) && sameP(b->k[0], a)) return C(0, s);
      if (s == 1 && isBool(a) && isBool(b)) return bin(Op::LAnd, 1, a, b);
      if (a->is(Op::ZExt) && b->is(Op::ZExt) && a->k[0]->size == b->k[0]->size) return un(Op::ZExt, s, bin(Op::And, a->k[0]->size, a->k[0], b->k[0]));
      for (int i = 0; i < 2; i++)
        if (e->k[i]->is(Op::Neg) && e->k[i]->k[0]->is(Op::ZExt) && isBool(e->k[i]->k[0]->k[0]) && s <= 8) return fold(f.sel(e->k[i]->k[0]->k[0], e->k[1 - i], C(0, s)));
      return e;
    }
    case Op::Or: {
      if (bc) {
        if (c == 0) return a;
        if (c == m && pure(a)) return C(m, s);
        if (a->is(Op::Or) && a->k[1]->isC()) return bin(Op::Or, s, a->k[0], C(a->k[1]->val | c, s));
        if (a->is(Op::Neg) && a->k[0]->is(Op::ZExt) && isBool(a->k[0]->k[0]) && c == 1) return fold(f.sel(a->k[0]->k[0], C(m, s), C(1, s)));
        if (a->is(Op::ZExt) && c <= maskOf(a->k[0]->size) && !isBool(a->k[0])) return zx(bin(Op::Or, a->k[0]->size, a->k[0], C(c, a->k[0]->size)), s);
      }
      if (sameP(a, b)) return a;
      if (s == 1 && isBool(a) && isBool(b)) return bin(Op::LOr, 1, a, b);
      if (a->is(Op::ZExt) && b->is(Op::ZExt) && a->k[0]->size == b->k[0]->size) return un(Op::ZExt, s, bin(Op::Or, a->k[0]->size, a->k[0], b->k[0]));
      if (s > 8) return e;
      for (int i = 0; i < 2; i++) {
        E h = e->k[i], l = e->k[1 - i];
        auto [x, k] = factor(h);
        if (!pow2(k) || k == 1) continue;
        const int sh = log2(k);
        // Döndürme
        if (l->is(Op::Shr) && l->k[1]->isC((u64)(w - sh)) && sameP(l->k[0], x)) return f.bin(Op::Rol, s, x, C((u64)sh, 1));
        // Birleştirme: (ZExt(hi) << 8k) | ZExt(lo)
        if (sh % 8 == 0 && l->is(Op::ZExt) && l->k[0]->size * 8 == sh) {
          E y = x->is(Op::ZExt) ? x->k[0] : nullptr;
          if (y && y->size * 8 + sh <= w && (y->size == l->k[0]->size)) return zx(bin(Op::Concat, y->size * 2, y, l->k[0]), s);
          if (!y && sh * 2 == w) return bin(Op::Concat, s, ext(x, 0, s / 2), l->k[0]);
        }
      }
      // (x & ~0xFF) | ZExt(b)
      for (int i = 0; i < 2; i++) {
        E x = e->k[i], z = e->k[1 - i];
        if (x->is(Op::And) && x->k[1]->isC() && z->is(Op::ZExt) && x->k[1]->val == (m & ~maskOf(z->k[0]->size))) return fold(f.ins(x->k[0], z->k[0], 0));
      }
      return e;
    }
    case Op::Xor: {
      if (bc) {
        if (c == 0) return a;
        if (s == 1 && c == 1 && isBool(a)) return lnot(a);
        if (c == m) return un(Op::Not, s, a);
        if (a->is(Op::Xor) && a->k[1]->isC()) return bin(Op::Xor, s, a->k[0], C(a->k[1]->val ^ c, s));
        if (a->is(Op::ZExt) && isBool(a->k[0]) && c == 1) return zx(lnot(a->k[0]), s);
        if (a->is(Op::ZExt) && c <= maskOf(a->k[0]->size) && !isBool(a->k[0])) return zx(bin(Op::Xor, a->k[0]->size, a->k[0], C(c, a->k[0]->size)), s);
      }
      if (sameP(a, b)) return s <= 8 ? C(0, s) : c16(0, 0, s);
      if (a->is(Op::ZExt) && b->is(Op::ZExt) && a->k[0]->size == b->k[0]->size) return un(Op::ZExt, s, bin(Op::Xor, a->k[0]->size, a->k[0], b->k[0]));
      if (a->is(Op::Xor) && sameP(a->k[0], b)) return a->k[1];
      if (a->is(Op::Xor) && sameP(a->k[1], b)) return a->k[0];
      return e;
    }
    case Op::Rol: case Op::Ror:
      if (b->isC() && c % w == 0) return a;
      return e;
    case Op::UDiv: case Op::UMod: case Op::SDiv: case Op::SMod: {
      const bool sg = op == Op::SDiv || op == Op::SMod, div = op == Op::UDiv || op == Op::SDiv;
      if (s > 8) {  // 128 bit (x64 div): 64 bitlik parçalardan
        Op x = sg ? Op::SExt : Op::ZExt;
        if (a->is(x) && b->is(x) && a->k[0]->size <= 8 && b->k[0]->size <= 8) {
          const int z = std::max({4, (int)a->k[0]->size, (int)b->k[0]->size});
          auto wide = [&](E y) { return y->size == z ? y : un(x, z, y); };
          return un(x, s, bin(op, z, wide(a->k[0]), wide(b->k[0])));
        }
        if (a->is(x) && b->isC() && a->k[0]->size == 8 && (sg ? (i64)b->hi == ((i64)b->val >> 63) : b->hi == 0)) return un(x, s, bin(op, 8, a->k[0], C(b->val, 8)));
        return e;
      }
      if (b->isC(1)) return div ? a : C(0, s);
      if (b->isC() && !sg && pow2(c)) return div ? bin(Op::Shr, s, a, C((u64)log2(c), 1)) : bin(Op::And, s, a, C(c - 1, s));
      if (div && a->op == op && a->k[1]->isC() && b->isC() && a->k[1]->val && c <= m / a->k[1]->val && (!sg || (signExt(c, s) > 0 && signExt(a->k[1]->val, s) > 0 && signExt(a->k[1]->val * c, s) > 0)))
        return bin(op, s, a->k[0], C(a->k[1]->val * c, s));
      Op x = sg ? Op::SExt : Op::ZExt;
      auto part = [&](E y, int z) -> bool { return (y->is(x) && y->k[0]->size <= z) || (y->isC() && (sg ? ((u64)signExt(y->val & maskOf(z), z) & m) == y->val : y->val <= maskOf(z))); };
      if (a->is(x) || b->is(x)) {
        int z = 4;
        if (s == 8 && part(a, z) && part(b, z)) {
          E p = ext(a, 0, z), q = ext(b, 0, z);
          return un(x, s, bin(op, z, p, q));
        }
      }
      return e;
    }
    case Op::MulHU:
      if (b->isC())
        if (E d = asUDiv(e, 0)) return fold(d);
      return e;
    default: return e;
  }
}

E Folder::fold(E e) {
  switch (e->op) {
    case Op::Const: case Op::Stack: case Op::Var: case Op::Undef: return e;
    case Op::Load: {
      E a = e->k[0];
      if (!a->isC() || e->size > 16) return e;
      const Section* s = f.I.sectionAt(a->val);
      if (!s || s->write() || f.I.live) return e;
      if (f.P.importIndex(a->val) >= 0) return e;
      // Yükleyicinin doldurduğu alanlar (CFG işaretçileri) sabit sayılmaz
      if (a->val == f.I.guardCheckPtr || a->val == f.I.guardDispatchPtr) return e;
      const u8* p = f.I.at(a->val, e->size);
      if (!p) return e;
      u64 v[2]{};
      memcpy(v, p, e->size);
      return e->size > 8 ? c16(v[0], v[1], e->size) : C(v[0], e->size);
    }
    case Op::Neg: {
      E a = e->k[0];
      if (a->isC() && e->size <= 8) return C(0 - a->val, e->size);
      if (a->is(Op::Neg)) return a->k[0];
      if (a->is(Op::Sub)) return bin(Op::Sub, e->size, a->k[1], a->k[0]);
      if (a->is(Op::Mul) && a->k[1]->isC()) return bin(Op::Mul, e->size, a->k[0], C(0 - a->k[1]->val, e->size));
      if (a->is(Op::Add) && a->k[1]->isC()) return bin(Op::Sub, e->size, C(0 - a->k[1]->val, e->size), a->k[0]);
      if (a->is(Op::Select) && a->k[1]->isC() && a->k[2]->isC() && e->size <= 8) return fold(f.sel(a->k[0], C(0 - a->k[1]->val, e->size), C(0 - a->k[2]->val, e->size)));
      if (a->is(Op::Undef)) return a;
      return e;
    }
    case Op::Not: {
      E a = e->k[0];
      if (a->isC() && e->size <= 8) return C(~a->val, e->size);
      if (a->isC() && e->size == 16) return c16(~a->val, ~a->hi, 16);
      if (a->is(Op::Not)) return a->k[0];
      if (a->is(Op::Neg)) return bin(Op::Add, e->size, a->k[0], C(~0ull, e->size));
      if ((a->is(Op::And) || a->is(Op::Or)) && e->size <= 8 && (a->k[0]->is(Op::Not) || a->k[1]->is(Op::Not)))  // ~(~a | b) = a & ~b
        return bin(a->is(Op::And) ? Op::Or : Op::And, e->size, un(Op::Not, e->size, a->k[0]), un(Op::Not, e->size, a->k[1]));
      if (a->is(Op::Undef)) return a;
      return e;
    }
    case Op::LNot: {
      E a = e->k[0];
      if (a->isC()) return C(!a->val, 1);
      switch (a->op) {
        case Op::LNot: return a->k[0];
        case Op::Eq: a->op = Op::Ne; return a;
        case Op::Ne: a->op = Op::Eq; return a;
        case Op::FEq: a->op = Op::FNe; return a;
        case Op::FNe: a->op = Op::FEq; return a;
        case Op::ULt: a->op = Op::ULe, std::swap(a->k[0], a->k[1]); return a;
        case Op::ULe: a->op = Op::ULt, std::swap(a->k[0], a->k[1]); return a;
        case Op::SLt: a->op = Op::SLe, std::swap(a->k[0], a->k[1]); return a;
        case Op::SLe: a->op = Op::SLt, std::swap(a->k[0], a->k[1]); return a;
        case Op::LAnd: return bin(Op::LOr, 1, lnot(a->k[0]), lnot(a->k[1]));
        case Op::LOr: return bin(Op::LAnd, 1, lnot(a->k[0]), lnot(a->k[1]));
        default: return e;
      }
    }
    case Op::ZExt: case Op::SExt: {
      E a = e->k[0];
      const bool z = e->is(Op::ZExt);
      if (a->size >= e->size) return ext(a, 0, e->size);
      if (a->is(Op::Undef)) return f.undef(e->size);
      if (a->isC() && a->size <= 8) {
        u64 v = z ? a->val : (u64)signExt(a->val, a->size);
        if (e->size <= 8) return C(v, e->size);
        return c16(v, z ? 0 : (u64)((i64)v >> 63), e->size);
      }
      if (a->isC() && z) return c16(a->val, a->hi, e->size);
      if (a->is(Op::ZExt)) return un(Op::ZExt, e->size, a->k[0]);
      if (a->op == e->op) return un(e->op, e->size, a->k[0]);
      if (!z && isBool(a)) return zx(a, e->size);
      if (a->is(Op::Select) && a->k[1]->isC() && a->k[2]->isC() && e->size <= 8 && a->size <= 8)
        return fold(f.sel(a->k[0], C(z ? a->k[1]->val : (u64)signExt(a->k[1]->val, a->size), e->size), C(z ? a->k[2]->val : (u64)signExt(a->k[2]->val, a->size), e->size)));
      return e;
    }
    case Op::Extract: return foldExtract(e);
    case Op::Insert: return foldInsert(e);
    case Op::Select: return foldSelect(e);
    case Op::Bswap:
      if (e->k[0]->isC() && e->size <= 8) {
        u64 v = 0;
        for (int i = 0; i < e->size; i++) v |= (e->k[0]->val >> (i * 8) & 0xFF) << ((e->size - 1 - i) * 8);
        return C(v, e->size);
      }
      return e->k[0]->is(Op::Bswap) ? e->k[0]->k[0] : e;
    case Op::FNeg:
      if (e->k[0]->isC()) return C(e->k[0]->val ^ (1ull << (e->size * 8 - 1)), e->size);
      return e->k[0]->is(Op::FNeg) ? e->k[0]->k[0] : e;
    case Op::FAbs: return e->k[0]->is(Op::FAbs) || e->k[0]->is(Op::FNeg) ? (e->k[0]->is(Op::FAbs) ? e->k[0] : un(Op::FAbs, e->size, e->k[0]->k[0])) : e;
    case Op::FSqrt: case Op::F2I: return e;
    case Op::F2F: {
      E a = e->k[0];
      if (a->size == e->size) return a;
      if (a->isC()) {
        if (e->size == 8 && a->size == 4) {
          float x;
          u32 u = (u32)a->val;
          memcpy(&x, &u, 4);
          double y = x;
          u64 v;
          memcpy(&v, &y, 8);
          return C(v, 8);
        }
        if (e->size == 4 && a->size == 8) {
          double x;
          memcpy(&x, &a->val, 8);
          float y = (float)x;
          u32 v;
          memcpy(&v, &y, 4);
          return C(v, 4);
        }
      }
      if (a->is(Op::F2F) && e->size == 4 && a->k[0]->size == 4) return a->k[0];
      return e;
    }
    case Op::I2F: case Op::U2F: {
      E a = e->k[0];
      if (a->is(Op::ZExt)) return un(Op::U2F, e->size, a->k[0]);
      if (a->is(Op::SExt) && e->is(Op::I2F)) return un(Op::I2F, e->size, a->k[0]);
      if (a->isC() && a->size <= 8) {
        double d = e->is(Op::U2F) ? (double)a->val : (double)signExt(a->val, a->size);
        u64 v = 0;
        if (e->size == 8) memcpy(&v, &d, 8);
        else {
          float x = e->is(Op::U2F) ? (float)a->val : (float)signExt(a->val, a->size);
          memcpy(&v, &x, 4);
        }
        return C(v, e->size);
      }
      return e;
    }
    case Op::Eq: case Op::Ne: case Op::ULt: case Op::ULe: case Op::SLt: case Op::SLe: return foldCmp(e);
    case Op::FAdd: case Op::FSub: case Op::FMul: case Op::FDiv: {
      E a = e->k[0], b = e->k[1];
      if (a->isC() && b->isC() && e->size == 8) {
        double x, y, r;
        memcpy(&x, &a->val, 8), memcpy(&y, &b->val, 8);
        r = e->is(Op::FAdd) ? x + y : e->is(Op::FSub) ? x - y : e->is(Op::FMul) ? x * y : x / y;
        if (std::isfinite(r)) {
          u64 v;
          memcpy(&v, &r, 8);
          return C(v, 8);
        }
      }
      return e;
    }
    case Op::FEq: case Op::FNe: case Op::FLt: case Op::FLe: return e;
    case Op::LAnd: case Op::LOr: {
      E a = e->k[0], b = e->k[1];
      const bool land = e->is(Op::LAnd);
      if (a->isC()) return (a->val != 0) == land ? b : a;
      if (b->isC() && (b->val != 0) == land) return a;
      if (b->isC() && !hasEffect(a)) return b;
      if (sameP(a, b)) return a;
      // Sıralanamayan (NaN) denetimi, eşitlik karşılaştırmasının parçasıdır
      for (int i = 0; i < 2; i++) {
        E u = e->k[i], c = e->k[1 - i];
        bool n = u->is(Op::LNot);
        if (n) u = u->k[0];
        if (!u->is(Op::Intrin) || strcmp(u->name, "__unordered")) continue;
        auto same = [&](E x) { return (sameExpr(x->k[0], u->k[0]) && sameExpr(x->k[1], u->k[1])) || (sameExpr(x->k[0], u->k[1]) && sameExpr(x->k[1], u->k[0])); };
        if (land && n && c->is(Op::FEq) && same(c)) return c;
        if (!land && !n && c->is(Op::FNe) && same(c)) return c;
      }
      return e;
    }
    case Op::Cond:
      if (e->k[0]->is(Op::Flags)) return cond(e->aux, e->k[0]);
      return e;
    case Op::Concat: {
      E h = e->k[0], l = e->k[1];
      const int s = e->size;
      if (h->is(Op::Undef)) return un(Op::ZExt, s, l);
      if (h->isC() && l->isC() && l->size <= 8) return s <= 8 ? C(h->val << (l->size * 8) | l->val, s) : c16(l->val, h->val, s);
      if (h->isC(0)) return un(Op::ZExt, s, l);
      if (h->is(Op::Extract) && l->is(Op::Extract) && h->aux == l->aux + l->size && sameP(h->k[0], l->k[0])) return ext(l->k[0], l->aux, s);
      if (h->is(Op::ZExt) && h->k[0]->size == l->size && !isBool(h->k[0]) && h->size > l->size) return un(Op::ZExt, s, bin(Op::Concat, l->size * 2, h->k[0], l));
      if (h->size == l->size && l->size <= 8) {
        if (isSign(h, l)) return un(Op::SExt, s, l);
        if (l->size == 4)
          if (E r = pair64(h, l)) return r;
        E ho = look(h), lo = look(l);
        if (ho->is(Op::Extract) && lo->is(Op::Extract) && ho->aux == lo->aux + l->size && sameP(ho->k[0], lo->k[0])) return ext(cl(lo->k[0]), lo->aux, s);
        // Biri geniş bir işlemin parçası, öteki aynı işlemin dar yazılmış diğer yarısı mı?
        if (ho->is(Op::Extract) && ho->aux == l->size && ho->k[0]->size == s && s <= 8) {
          E w = wideOf(ho->k[0]);
          if (w) {
            E t = ext(cl(w), 0, l->size);
            if (sameP(t, l) || sameP(look(t), lo)) return cl(ho->k[0]);
          }
        }
        if (lo->is(Op::Extract) && lo->aux == 0 && lo->k[0]->size == s && s <= 8) {
          E w = wideOf(lo->k[0]);
          if (w) {
            E t = ext(cl(w), l->size, l->size);
            if (sameP(t, h) || sameP(look(t), ho)) return cl(lo->k[0]);
            if (w->is(Op::Shr)) {  // shrd ; sar
              E v = bin(Op::Sar, s, cl(w->k[0]), cl(w->k[1]));
              t = ext(cl(v), l->size, l->size);
              if (sameP(t, h) || sameP(look(t), ho)) return v;
            }
          }
        }
        if (h->is(Op::Select) && l->is(Op::Select) && sameP(h->k[0], l->k[0])) return fold(f.sel(l->k[0], bin(Op::Concat, s, h->k[1], l->k[1]), bin(Op::Concat, s, h->k[2], l->k[2])));
      }
      return e;
    }
    case Op::Flags: case Op::Call: case Op::Result: case Op::Tuple: return e;
    case Op::Intrin: {
      auto is = [&](const char* n) { return !strcmp(e->name, n); };
      if (is("__parity"))
        if (E t = fswTest(10, e->k[0])) return t;
      if (is("__parity") && e->k[0]->isC()) return C(!(__popcnt((unsigned)e->k[0]->val & 0xFF) & 1), 1);
      if (is("__unordered") && e->k[0]->isC() && e->k[1]->isC()) return C(0, 1);
      if (const Packed* p = packedByName(e->name); p && e->size == 16) {  // tek değerin bütün parçalara kopyalanması
        E x = e->k[0];
        if ((p->mn == x86::I_pshufd && e->k[1]->isC(0)) || (p->mn == x86::I_shufps && e->k[2]->isC(0) && sameP(x, e->k[1])))
          return f.intrin(p->mn == x86::I_pshufd ? "_mm_set1_epi32" : "_mm_set1_ps", 16, {ext(x, 0, 4)});
        if ((p->mn == x86::I_punpcklqdq || p->mn == x86::I_unpcklpd) && sameP(x, e->k[1])) return f.intrin(p->mn == x86::I_unpcklpd ? "_mm_set1_pd" : "_mm_set1_epi64x", 16, {ext(x, 0, 8)});
        if (p->mn == x86::I_movddup) return f.intrin("_mm_set1_pd", 16, {ext(x, 0, 8)});
      }
      if (is("_bzhi_u32") && e->k[1]->isC() && e->k[1]->val < 32) return bin(Op::And, 4, e->k[0], C((1ull << e->k[1]->val) - 1, 4));
      return e;
    }
    default: return foldBin(e);
  }
}
}  // namespace

std::pair<int, int> shuffleSource(E e, int off) {
  const Packed* p = e->is(Op::Intrin) && e->size == 16 ? packedByName(e->name) : nullptr;
  if (!p) return {-1, 0};
  const int i = off / 4;
  switch (p->mn) {
    case x86::I_pshufd: return {0, (int)(e->k[1]->val >> (i * 2) & 3) * 4};
    case x86::I_shufps: return {i < 2 ? 0 : 1, (int)(e->k[2]->val >> (i * 2) & 3) * 4};
    case x86::I_shufpd: return {i < 2 ? 0 : 1, (int)(e->k[2]->val >> (i >> 1) & 1) * 8 + (i & 1) * 4};
    case x86::I_punpckldq: case x86::I_unpcklps: return {i & 1, (i >> 1) * 4};
    case x86::I_punpckhdq: case x86::I_unpckhps: return {i & 1, 8 + (i >> 1) * 4};
    case x86::I_punpcklqdq: case x86::I_unpcklpd: return {i >> 1, (i & 1) * 4};
    case x86::I_punpckhqdq: case x86::I_unpckhpd: return {i >> 1, 8 + (i & 1) * 4};
    default: return {-1, 0};
  }
}

E fold(Func& f, E e) { return Folder{f}.fold(e); }

E simplify(Func& f, E e) {
  if (!e) return e;
  for (u32 i = 0; i < e->n; i++) e->k[i] = simplify(f, e->k[i]);
  return Folder{f}.fold(e);
}

}  // namespace nester::ir
