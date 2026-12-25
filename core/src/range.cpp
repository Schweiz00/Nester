// Değer aralıkları: tek atamalı ara dilde her değişkenin alabileceği en küçük ve en büyük değer. Döngü sayaçları
// çıkış koşullarından, diğerleri işlemlerden bulunur. Yığın adresleri girişteki sp'ye göre tutulur; böylece
// "dizi + i * 4" erişiminin tam olarak nereye kadar uzandığı bilinir.
#include <numeric>

#include "ssa.h"

namespace nester::ir {
namespace {

constexpr i64 kMin = INT64_MIN, kMax = INT64_MAX;

i64 satAdd(i64 a, i64 b) {
  if (a == kMin || b == kMin) return kMin;
  if (a == kMax || b == kMax) return kMax;
  if (b > 0 && a > kMax - b) return kMax;
  if (b < 0 && a < kMin - b) return kMin;
  return a + b;
}
i64 satMul(i64 a, i64 b) {
  if (!a || !b) return 0;
  const bool neg = (a < 0) != (b < 0);
  if (a == kMin || a == kMax || b == kMin || b == kMax) return neg ? kMin : kMax;
  i64 hi, lo = _mul128(a, b, &hi);
  if (hi != (lo >> 63)) return neg ? kMin : kMax;
  return lo;
}
i64 flip(i64 a) { return a == kMin ? kMax : a == kMax ? kMin : -a; }

i64 lowest(int z) { return z >= 8 ? kMin : -(1ll << (z * 8 - 1)); }
i64 highest(int z) { return z >= 8 ? kMax : (1ll << (z * 8 - 1)) - 1; }
Range full(int z) { return {lowest(z), highest(z), false, false}; }
Range one(i64 v) { return {v, v, false, false}; }
// Taşma yok sayılır (işaretli taşma C'de tanımsızdır): sınırı aşan uç, tipin ucunda kalır
Range fit(Range r, int z) {
  if (r.none) return r;
  if (z >= 8) return r;
  if (r.sp || r.lo > highest(z) || r.hi < lowest(z)) return full(z);
  r.lo = std::max(r.lo, lowest(z)), r.hi = std::min(r.hi, highest(z));
  return r;
}
Range merge(const Range& a, const Range& b) {
  if (a.none) return b;
  if (b.none) return a;
  if (a.sp != b.sp) {  // işaretçi ya da NULL
    if (a.sp && b.lo == 0 && b.hi == 0) return a;
    if (b.sp && a.lo == 0 && a.hi == 0) return b;
    return {kMin, kMax, false, false};
  }
  return {std::min(a.lo, b.lo), std::max(a.hi, b.hi), a.sp, false};
}
}  // namespace

Ranges::Ranges(const Func& fn, const Dom& dm) : f(fn), d(dm) {
  const size_t nv = f.vars.size(), nb = f.bl.size();
  var.assign(nv, Range{0, 0, false, true});
  def.assign(nv, nullptr);
  phiOf.assign(nv, {-1, -1});
  facts.assign(nb, {nullptr, false});
  for (int b : d.rpo) {
    const Block& bl = f.bl[(size_t)b];
    for (size_t i = 0; i < bl.phi.size(); i++)
      if (!bl.phi[i].dead) phiOf[(size_t)bl.phi[i].dst] = {b, (int)i};
    for (const Stmt* s : bl.st)
      if (!s->dead && s->k == Stmt::Set) {
        if (s->dst >= 0) def[(size_t)s->dst] = s;
        if (s->dst2 >= 0) var[(size_t)s->dst2] = full(f.vars[(size_t)s->dst2].size);
      }
    int only = -1, n = 0;
    for (int p : bl.pred)
      if (d.order[(size_t)p] >= 0) only = p, n++;
    if (n == 1 && b != 0) facts[(size_t)b] = edge(only, b);
  }
  for (size_t v = 0; v < nv; v++)
    if (!def[v] && phiOf[v].first < 0) var[v] = full(f.vars[v].size);
  steps();
  solve();
}

Ranges::Fact Ranges::edge(int p, int b) const {
  const Block& bl = f.bl[(size_t)p];
  if (bl.term != Term::If || bl.succ.size() != 2 || bl.succ[0] == bl.succ[1] || !bl.cond) return {nullptr, false};
  return {bl.cond, bl.succ[0] == b};
}

// Döngü başındaki phi'lerin her turdaki sabit artışı
void Ranges::steps() {
  step.assign(f.vars.size(), 0);
  for (int b : d.rpo)
    for (const Phi& p : f.bl[(size_t)b].phi) {
      if (p.dead) continue;
      i64 c = 0;
      bool ok = true, back = false;
      for (size_t i = 0; i < p.args.size() && ok; i++) {
        const int q = f.bl[(size_t)b].pred[i];
        if (d.order[(size_t)q] < 0 || !d.dominates(b, q)) continue;
        back = true;
        int a = p.args[i];
        i64 s = 0;
        int g = 0;
        for (; a >= 0 && a != p.dst && g < 12; g++) {
          const Stmt* w = def[(size_t)a];
          if (!w || w->dst != a) break;
          E e = w->e;
          if (e->is(Op::Var)) { a = e->var; continue; }
          if ((e->is(Op::Add) || e->is(Op::Sub)) && e->k[0]->is(Op::Var) && e->k[1]->isC() && e->size <= 8) {
            const i64 k = signExt(e->k[1]->val, e->size);
            s += e->is(Op::Add) ? k : -k, a = e->k[0]->var;
            continue;
          }
          break;
        }
        ok = a == p.dst && s && (!c || c == s);
        c = s;
      }
      if (ok && back) step[(size_t)p.dst] = c;
    }
  // Aynı sayacın kopyası olan phi: artış öteki phi üzerinden yürür ("q' = p + 4; p' = p + 4")
  auto root = [&](int a, i64& s) {  // değişkenin dayandığı değişken ve sabit farkı
    for (int g = 0; a >= 0 && g < 12; g++) {
      const Stmt* w = def[(size_t)a];
      if (!w || w->dst != a) break;
      E e = w->e;
      if (e->is(Op::Var)) { a = e->var; continue; }
      if (e->isC() && e->size <= 8) { s += signExt(e->val, e->size); return -1; }
      if (!(e->is(Op::Add) || e->is(Op::Sub)) || !e->k[0]->is(Op::Var) || !e->k[1]->isC() || e->size > 8) break;
      const i64 k = signExt(e->k[1]->val, e->size);
      s += e->is(Op::Add) ? k : -k, a = e->k[0]->var;
    }
    return a;
  };
  for (int b : d.rpo) {
    const Block& bl = f.bl[(size_t)b];
    for (const Phi& p : bl.phi) {
      if (p.dead || step[(size_t)p.dst]) continue;
      const Phi* q = nullptr;
      i64 diff = 0;
      bool ok = true;
      for (size_t i = 0; i < p.args.size() && ok; i++) {
        if (d.order[(size_t)bl.pred[i]] < 0 || !d.dominates(b, bl.pred[i])) continue;
        i64 s = 0;
        const int a = p.args[i] >= 0 ? root(p.args[i], s) : -2;
        const Phi* t = nullptr;
        for (const Phi& x : bl.phi)
          if (!x.dead && x.dst == a && step[(size_t)a]) t = &x;
        ok = t && (!q || (q == t && diff == s - step[(size_t)a]));
        if (ok) q = t, diff = s - step[(size_t)a];
      }
      for (size_t i = 0; i < p.args.size() && ok && q; i++) {
        if (d.order[(size_t)bl.pred[i]] < 0 || d.dominates(b, bl.pred[i])) continue;
        i64 s1 = 0, s2 = 0;
        ok = p.args[i] >= 0 && q->args[i] >= 0;
        if (ok) {
          const int r1 = root(p.args[i], s1), r2 = root(q->args[i], s2);
          ok = r1 == r2 && s1 - s2 == diff;
        }
      }
      if (ok && q) step[(size_t)p.dst] = step[(size_t)q->dst];
    }
  }
}

i64 Ranges::stride(E e, int depth) const {
  auto mix = [](i64 a, i64 b) { return std::gcd(a, b); };
  constexpr i64 kTop = 1 << 20;
  if (depth > 8) return 1;
  switch (e->op) {
    case Op::Const: case Op::Stack: return 0;
    case Op::ZExt: case Op::SExt: return stride(e->k[0], depth + 1);
    case Op::Add: case Op::Sub: return mix(stride(e->k[0], depth + 1), stride(e->k[1], depth + 1));
    case Op::Select: return mix(stride(e->k[1], depth + 1), stride(e->k[2], depth + 1));
    case Op::Mul: case Op::Shl: {
      if (!e->k[1]->isC() || e->size > 8) return 1;
      const i64 c = e->is(Op::Mul) ? std::abs(signExt(e->k[1]->val, e->size)) : e->k[1]->val < 20 ? 1ll << e->k[1]->val : 0;
      return c <= 0 || c > kTop ? 1 : std::min(c * stride(e->k[0], depth + 1), kTop);
    }
    case Op::And: {
      if (!e->k[1]->isC() || !e->k[1]->val) return 1;
      return (i64)std::min<u64>(e->k[1]->val & (0 - e->k[1]->val), 4096);
    }
    case Op::Var: {
      const size_t v = (size_t)e->var;
      if (step[v] && phiOf[v].first >= 0) {
        i64 s = std::abs(step[v]);
        const Block& b = f.bl[(size_t)phiOf[v].first];
        const Phi& p = b.phi[(size_t)phiOf[v].second];
        for (size_t i = 0; i < p.args.size(); i++) {
          if (d.order[(size_t)b.pred[i]] < 0 || d.dominates(phiOf[v].first, b.pred[i])) continue;
          const Stmt* w = p.args[i] >= 0 ? def[(size_t)p.args[i]] : nullptr;
          s = mix(s, w && w->dst == p.args[i] ? stride(w->e, depth + 1) : 1);
        }
        return s > kTop ? 1 : s;
      }
      const Stmt* w = def[v];
      return w && w->dst == e->var ? stride(w->e, depth + 1) : 1;
    }
    default: return 1;
  }
}

bool Ranges::matches(E x, int v, i64& add) const {
  add = 0;
  for (int g = 0; g < 8; g++) {
    if (x->is(Op::Var)) {
      if (x->var == v) return true;
      const Stmt* s = def[(size_t)x->var];  // "t = i + 1; if (t < n)": t üzerinden i'ye iner
      if (!s || s->dst != x->var || s->e->size > 8) return false;
      if (!s->e->is(Op::Var) && !s->e->is(Op::Add) && !s->e->is(Op::Sub) && !s->e->is(Op::Extract) && !s->e->is(Op::SExt) && !s->e->is(Op::ZExt)) return false;
      x = s->e;
      continue;
    }
    if ((x->is(Op::Add) || x->is(Op::Sub)) && x->k[1]->isC() && x->size <= 8) {
      const i64 k = signExt(x->k[1]->val, x->size);
      add += x->is(Op::Add) ? k : -k, x = x->k[0];
      continue;
    }
    if (x->is(Op::SExt) || (x->is(Op::Extract) && !x->aux && x->size >= 4)) { x = x->k[0]; continue; }
    if (x->is(Op::ZExt) && x->k[0]->size >= 4) { x = x->k[0]; continue; }
    return false;
  }
  return false;
}

void Ranges::apply(E c, bool t, int v, Range& r, int depth) const {
  if (!c || r.none || depth > 6) return;
  switch (c->op) {
    case Op::LNot: return apply(c->k[0], !t, v, r, depth + 1);
    case Op::LAnd:
      if (t) apply(c->k[0], true, v, r, depth + 1), apply(c->k[1], true, v, r, depth + 1);
      return;
    case Op::LOr:
      if (!t) apply(c->k[0], false, v, r, depth + 1), apply(c->k[1], false, v, r, depth + 1);
      return;
    case Op::Var:
      if (const Stmt* s = def[(size_t)c->var]; s && s->dst == c->var) apply(s->e, t, v, r, depth + 1);
      return;
    case Op::Eq: case Op::Ne: case Op::ULt: case Op::ULe: case Op::SLt: case Op::SLe: break;
    default: return;
  }
  const bool eq = c->is(Op::Eq) || c->is(Op::Ne), uns = c->is(Op::ULt) || c->is(Op::ULe);
  for (int side = 0; side < 2; side++) {
    i64 add = 0;
    if (!matches(c->k[side], v, add)) continue;
    const Range o = ev(c->k[1 - side], -1, 3);
    if (o.none || o.sp != r.sp) continue;
    // v + add ile karşılaştırılıyor
    Range q{satAdd(r.lo, add), satAdd(r.hi, add), r.sp, false};
    if (eq) {
      if (c->is(Op::Eq) == t) {
        q.lo = std::max(q.lo, o.lo), q.hi = std::min(q.hi, o.hi);
      } else if (o.lo == o.hi) {
        if (q.lo == o.lo) q.lo++;
        if (q.hi == o.lo) q.hi--;
      }
    } else {
      // Hepsi "a < b" ya da "a <= b" biçimine getirilir; yanlışsa taraflar yer değiştirir
      bool strict = c->is(Op::ULt) || c->is(Op::SLt), left = side == 0;
      if (!t) strict = !strict, left = !left;
      if (uns && !r.sp) {
        if (left) {
          if (o.lo < 0) continue;
          q.lo = std::max<i64>(q.lo, 0), q.hi = std::min(q.hi, strict ? satAdd(o.hi, -1) : o.hi);
        } else {
          if (q.lo < 0 || o.lo < 0) continue;
          q.lo = std::max(q.lo, strict ? satAdd(o.lo, 1) : o.lo);
        }
      } else if (left) {
        q.hi = std::min(q.hi, strict ? satAdd(o.hi, -1) : o.hi);
      } else {
        q.lo = std::max(q.lo, strict ? satAdd(o.lo, 1) : o.lo);
      }
    }
    if (q.lo > q.hi) return;  // ulaşılamaz: aralık bozulmasın
    r.lo = satAdd(q.lo, flip(add)), r.hi = satAdd(q.hi, flip(add));
  }
}

Range Ranges::known(int v, int b) const {
  Range r = var[(size_t)v];
  if (r.none || b < 0) return r;
  for (int q = b, g = 0; g < 400; g++) {
    if (facts[(size_t)q].cond) apply(facts[(size_t)q].cond, facts[(size_t)q].yes, v, r, 0);
    if (q == 0) break;
    q = d.idom[(size_t)q];
    if (q < 0) break;
  }
  return r;
}

Range Ranges::ev(E e, int b, int depth) const {
  const int z = e->size;
  auto sub = [&](u32 i) { return ev(e->k[i], b, depth + 1); };
  if (depth > 40) return full(z);
  switch (e->op) {
    case Op::Const: return z > 8 ? full(z) : one(signExt(e->val, z));
    case Op::Stack: return {(i64)e->val, (i64)e->val, true, false};
    case Op::Var: return known(e->var, b);
    case Op::Add: case Op::Sub: {
      if (z > 8) return full(z);
      Range x = sub(0), y = sub(1);
      if (x.none || y.none) return x.none ? x : y;
      if (e->is(Op::Sub)) {
        if (y.sp && !x.sp) return full(z);
        const bool diff = x.sp && y.sp;
        return fit({satAdd(x.lo, flip(y.hi)), satAdd(x.hi, flip(y.lo)), x.sp && !diff, false}, z);
      }
      if (x.sp && y.sp) return full(z);
      return fit({satAdd(x.lo, y.lo), satAdd(x.hi, y.hi), x.sp || y.sp, false}, x.sp || y.sp ? 8 : z);
    }
    case Op::Neg: {
      if (z > 8) return full(z);
      const Range x = sub(0);
      if (x.none || x.sp) return x.none ? x : full(z);
      return fit({flip(x.hi), flip(x.lo), false, false}, z);
    }
    case Op::Mul: case Op::Shl: {
      if (z > 8) return full(z);
      const Range x = sub(0), y = sub(1);
      if (x.none || y.none) return x.none ? x : y;
      if (x.sp || y.sp) return full(z);
      Range k = y;
      if (e->is(Op::Shl)) {
        if (y.lo != y.hi || y.lo < 0 || y.lo > 32) return full(z);
        k = one(1ll << y.lo);
      }
      const i64 c[] = {satMul(x.lo, k.lo), satMul(x.lo, k.hi), satMul(x.hi, k.lo), satMul(x.hi, k.hi)};
      return fit({*std::min_element(c, c + 4), *std::max_element(c, c + 4), false, false}, z);
    }
    case Op::Shr: case Op::Sar: case Op::UDiv: case Op::SDiv: {
      if (z > 8) return full(z);
      const Range x = sub(0), y = sub(1);
      if (x.none || y.none) return x.none ? x : y;
      if (x.sp || y.sp || y.lo != y.hi || y.lo <= 0) return full(z);
      const bool sh = e->is(Op::Shr) || e->is(Op::Sar), uns = e->is(Op::Shr) || e->is(Op::UDiv);
      if (sh && y.lo >= z * 8) return full(z);
      if (uns && x.lo < 0) {
        const u64 top = (maskOf(z)) / (sh ? 1ull << y.lo : (u64)y.lo);
        return top > (u64)highest(z) ? full(z) : Range{0, (i64)top, false, false};
      }
      if (sh && !uns) return {x.lo == kMin ? kMin : x.lo >> y.lo, x.hi == kMax ? kMax : x.hi >> y.lo, false, false};
      const i64 k = sh ? 1ll << y.lo : y.lo;
      return {x.lo == kMin ? kMin : x.lo / k, x.hi == kMax ? kMax : x.hi / k, false, false};
    }
    case Op::UMod: case Op::SMod: {
      if (z > 8) return full(z);
      const Range x = sub(0), y = sub(1);
      if (x.none || y.none) return x.none ? x : y;
      if (x.sp || y.sp || y.lo <= 0 || y.hi == kMax) return full(z);
      if (e->is(Op::UMod) || x.lo >= 0) return {0, x.lo >= 0 ? std::min(x.hi, y.hi - 1) : y.hi - 1, false, false};
      return {-(y.hi - 1), y.hi - 1, false, false};
    }
    case Op::And: {
      if (z > 8) return full(z);
      const Range x = sub(0), y = sub(1);
      if (x.none || y.none) return x.none ? x : y;
      if (x.sp || y.sp) {  // hizalama: adres en çok bir hizalama kadar aşağı iner
        const Range &p = x.sp ? x : y, &m = x.sp ? y : x;
        if (p.sp && !m.sp && m.lo == m.hi && m.lo < 0 && m.lo >= -64) return {satAdd(p.lo, m.lo + 1), p.hi, true, false};
        return full(z);
      }
      i64 hi = kMax;
      if (x.lo >= 0) hi = std::min(hi, x.hi);
      if (y.lo >= 0) hi = std::min(hi, y.hi);
      return x.lo >= 0 || y.lo >= 0 ? Range{0, std::min(hi, highest(z)), false, false} : full(z);
    }
    case Op::Or: case Op::Xor: {
      if (z > 8) return full(z);
      const Range x = sub(0), y = sub(1);
      if (x.none || y.none) return x.none ? x : y;
      if (x.sp || y.sp || x.lo < 0 || y.lo < 0) return full(z);
      u64 m = (u64)std::max(x.hi, y.hi);
      for (int s = 1; s < 64; s *= 2) m |= m >> s;
      return {e->is(Op::Or) ? std::max(x.lo, y.lo) : 0, (i64)m, false, false};
    }
    case Op::ZExt: {
      if (e->k[0]->size > 8) return full(z);
      const Range x = sub(0);
      if (x.none || x.sp || x.lo >= 0) return x;
      const int s = e->k[0]->size;
      return s >= 8 ? full(z) : Range{0, (i64)maskOf(s), false, false};
    }
    case Op::SExt: return e->k[0]->size > 8 ? full(z) : sub(0);
    case Op::Extract: {
      if (e->aux || e->k[0]->size > 8) return full(z);
      const Range x = sub(0);
      if (x.none) return x;
      return !x.sp && x.lo >= lowest(z) && x.hi <= highest(z) ? x : full(z);
    }
    case Op::Select: {
      const Range x = sub(1), y = sub(2);
      return merge(x, y);
    }
    case Op::Load:
      // Bayt okuması işaretsiz genişletilince 0..255 olur; tablo okumaları için ayrıca bakılmaz
      return full(z);
    case Op::Eq: case Op::Ne: case Op::ULt: case Op::ULe: case Op::SLt: case Op::SLe: case Op::LAnd: case Op::LOr: case Op::LNot: case Op::FEq: case Op::FNe: case Op::FLt: case Op::FLe:
      return {0, 1, false, false};
    default: return full(z);
  }
}

Range Ranges::phi(int b, const Phi& p, bool narrow) const {
  const Block& bl = f.bl[(size_t)b];
  Range r{0, 0, false, true}, init = r;
  const i64 c = step[(size_t)p.dst];
  // Kenarın koşulu, değerin türediği sayaç üzerinden de yazılmış olabilir: "x = i + 1; if (i + 1 < n)"
  auto byEdge = [&](const Fact& e, int a, int q, Range& x) {
    apply(e.cond, e.yes, a, x, 0);
    i64 off = 0;
    for (int g = 0, u = a; g < 6 && !x.none; g++) {
      const Stmt* w = def[(size_t)u];
      if (!w || w->dst != u || w->e->size > 8) break;
      E y = w->e;
      if (y->is(Op::Var)) u = y->var;
      else if ((y->is(Op::Add) || y->is(Op::Sub)) && y->k[0]->is(Op::Var) && y->k[1]->isC()) {
        const i64 k = signExt(y->k[1]->val, y->size);
        off = satAdd(off, y->is(Op::Add) ? k : -k), u = y->k[0]->var;
      } else break;
      Range o = known(u, q);
      apply(e.cond, e.yes, u, o, 0);
      if (o.none || o.sp != x.sp) continue;
      const i64 lo = std::max(x.lo, satAdd(o.lo, off)), hi = std::min(x.hi, satAdd(o.hi, off));
      if (lo <= hi) x.lo = lo, x.hi = hi;
    }
  };
  for (size_t i = 0; i < p.args.size(); i++) {
    const int q = bl.pred[i], a = p.args[i];
    if (a < 0 || d.order[(size_t)q] < 0) continue;
    if (d.dominates(b, q)) continue;
    Range x = known(a, q);
    if (const Fact e = edge(q, b); e.cond) byEdge(e, a, q, x);
    init = merge(init, x);
  }
  r = init;
  for (size_t i = 0; i < p.args.size(); i++) {
    const int q = bl.pred[i], a = p.args[i];
    if (a < 0 || d.order[(size_t)q] < 0 || !d.dominates(b, q)) continue;
    Range x = known(a, q);
    if (const Fact e = edge(q, b); e.cond) {
      byEdge(e, a, q, x);
      // "p != son" ile biten döngü: artış sona tam denk geliyorsa sınır odur
      E w = e.cond;
      bool t = e.yes;
      while (w->is(Op::LNot)) w = w->k[0], t = !t;
      if (narrow && c && !x.none && init.lo == init.hi && !init.none && (w->is(Op::Ne) ? t : w->is(Op::Eq) && !t))
        for (int side = 0; side < 2; side++) {
          i64 add = 0;
          if (!matches(w->k[side], a, add)) continue;
          const Range o = ev(w->k[1 - side], -1, 3);
          if (o.none || o.sp != init.sp || o.lo != o.hi) continue;
          const i64 k = o.lo - add;  // bu değere ulaşınca çıkılır
          if (c > 0 ? k > init.lo && (k - init.lo) % c == 0 : k < init.lo && (init.lo - k) % -c == 0) (c > 0 ? x.hi : x.lo) = c > 0 ? std::min(x.hi, k - c) : std::max(x.lo, k - c);
        }
    }
    if (c > 0 && !x.none && !init.none) x.lo = std::max(x.lo, init.lo);
    if (c < 0 && !x.none && !init.none) x.hi = std::min(x.hi, init.hi);
    if (x.lo > x.hi) continue;
    r = merge(r, x);
  }
  return r;
}

void Ranges::solve() {
  auto same = [](const Range& a, const Range& b) { return a.lo == b.lo && a.hi == b.hi && a.sp == b.sp && a.none == b.none; };
  auto pass = [&](int turn, bool narrow) {
    bool ch = false;
    auto put = [&](int v, Range r) {
      Range& o = var[(size_t)v];
      const int z = f.vars[(size_t)v].size;
      if (!r.none && !r.sp) r = fit(r, std::min(z, 8));
      if (narrow) {
        if (r.none || o.none) return;
        if (r.sp == o.sp) r.lo = std::max(r.lo, o.lo), r.hi = std::min(r.hi, o.hi);
        if (r.lo > r.hi) return;
      } else {
        r = merge(o, r);
        if (r.none || same(o, r)) return;
        if (turn >= 3 && !o.none) {  // genişletme
          if (r.lo < o.lo) r.lo = r.sp ? kMin : lowest(std::min(z, 8));
          if (r.hi > o.hi) r.hi = r.sp ? kMax : highest(std::min(z, 8));
        }
      }
      if (!same(o, r)) o = r, ch = true;
    };
    for (int b : d.rpo) {
      const Block& bl = f.bl[(size_t)b];
      for (const Phi& p : bl.phi)
        if (!p.dead) put(p.dst, phi(b, p, narrow));
      // Aynı döngüde birlikte ilerleyen sayaçlar: birinin tur sayısı diğerini de sınırlar
      if (narrow && bl.phi.size() > 1) {
        i64 turns = kMax;
        for (const Phi& p : bl.phi) {
          const i64 c = p.dead ? 0 : step[(size_t)p.dst];
          const Range &r = var[(size_t)p.dst];
          if (!c || r.none || r.lo == kMin || r.hi == kMax) continue;
          const int z = f.vars[(size_t)p.dst].size;
          if (!r.sp && z < 8 && (r.lo == lowest(z) || r.hi == highest(z))) continue;
          turns = std::min(turns, (r.hi - r.lo) / std::abs(c));
        }
        if (turns < kMax)
          for (const Phi& p : bl.phi) {
            const i64 c = p.dead ? 0 : step[(size_t)p.dst];
            Range r = var[(size_t)p.dst];
            if (!c || r.none || (c > 0 ? r.lo == kMin : r.hi == kMax)) continue;
            // Başlangıç değeri tek değilse aralığın ucundan başlanmış sayılmaz
            Range in{0, 0, false, true};
            for (size_t i = 0; i < p.args.size(); i++)
              if (const int q = bl.pred[i]; p.args[i] >= 0 && d.order[(size_t)q] >= 0 && !d.dominates(b, q)) in = merge(in, known(p.args[i], q));
            if (in.none || in.sp != r.sp) continue;
            if (c > 0) r.hi = std::min(r.hi, satAdd(in.hi, satMul(turns, c)));
            else r.lo = std::max(r.lo, satAdd(in.lo, satMul(turns, c)));
            put(p.dst, r);
          }
      }
      for (const Stmt* s : bl.st)
        if (!s->dead && s->k == Stmt::Set && s->dst >= 0) put(s->dst, s->e->size > 8 ? full(8) : ev(s->e, b, 0));
    }
    return ch;
  };
  for (int turn = 0; turn < 24; turn++)
    if (!pass(turn, false)) break;
  for (int turn = 0; turn < 4; turn++)
    if (!pass(turn, true)) break;
}

Range Ranges::at(E e, int block) const { return ev(e, block, 0); }

}  // namespace nester::ir
