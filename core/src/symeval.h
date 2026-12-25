// Sembolik düğümün sayısal değeri: yapraklara değer verilir, ifade işlemcinin yapacağı gibi hesaplanır.
// Sembolik yürütmeyi gerçek yürütmeyle karşılaştırmak (devirt.cpp) ve çekirdeği sınamak (sembol_check) için.
#pragma once
#include <cmath>

#include "symbolic.h"

namespace nester::sym {

struct V {
  u64 lo = 0, hi = 0;
  bool operator==(const V&) const = default;
};
inline V cut(V v, int s) { return s > 8 ? v : V{v.lo & maskOf(s), 0}; }
inline V shrV(V v, unsigned n) {
  if (!n) return v;
  return n >= 128 ? V{} : n >= 64 ? V{v.hi >> (n - 64), 0} : V{v.lo >> n | v.hi << (64 - n), v.hi >> n};
}
inline V shlV(V v, unsigned n) {
  if (!n) return v;
  return n >= 128 ? V{} : n >= 64 ? V{0, v.lo << (n - 64)} : V{v.lo << n, v.hi << n | v.lo >> (64 - n)};
}
inline bool parityOf(u64 v) { return !(std::popcount((u8)v) & 1); }

struct Fg {
  bool o = false, c = false, z = false, s = false, p = false;
  static Fg of(u64 v) { return {(v >> 11 & 1) != 0, (v & 1) != 0, (v >> 6 & 1) != 0, (v >> 7 & 1) != 0, (v >> 2 & 1) != 0}; }
  u64 num() const { return 0x202 | (u64)c | (u64)p << 2 | (u64)z << 6 | (u64)s << 7 | (u64)o << 11; }
  bool test(int cc) const {
    bool r = false;
    switch (cc >> 1) {
      case 0: r = o; break;
      case 1: r = c; break;
      case 2: r = z; break;
      case 3: r = c || z; break;
      case 4: r = s; break;
      case 5: r = p; break;
      case 6: r = s != o; break;
      default: r = z || s != o; break;
    }
    return r != (cc & 1);
  }
};

class NodeEval {
 public:
  virtual ~NodeEval() = default;
  bool bad = false;   // sıfıra bölme: sonuç tanımsız
  bool miss = false;  // burada karşılığı olmayan işlem

  virtual V leafValue(int id, int size) = 0;
  virtual V loadValue(u64, int) { return miss = true, V{}; }

  V eval(N root) {
    if (root->is(Op::Const)) return {root->val, root->hi};
    if (root->is(Op::Var)) return cut(leafValue(root->leaf, root->size), root->size);
    std::vector<N> st{root};
    while (!st.empty()) {
      N n = st.back();
      if (memo.count(n)) {
        st.pop_back();
        continue;
      }
      bool ready = true;
      for (int i = 0; i < n->n; i++)
        if (n->k[i]->n && !memo.count(n->k[i])) st.push_back(n->k[i]), ready = false;
      if (!ready) continue;
      V a[6];
      for (int i = 0; i < n->n; i++) a[i] = value(n->k[i]);
      memo.emplace(n, calc(n, a));
      st.pop_back();
    }
    return memo.at(root);
  }
  void forget() { memo.clear(); }

  // Bayrakları üreten işlem; v: işlenenler, s: boy
  Fg fg(u16 kind, const V* v, int s) {
    Fg f;
    const u64 m = maskOf(s), top = (m >> 1) + 1, a = v[0].lo, b = v[1].lo;
    auto res = [&](u64 r) { r &= m, f.z = !r, f.s = (r & top) != 0, f.p = parityOf(r); };
    switch (kind) {
      case (u16)Fl::Sub: res(a - b), f.c = a < b, f.o = ((a ^ b) & (a ^ (a - b)) & top) != 0; break;
      case (u16)Fl::Add: res(a + b), f.c = ((a + b) & m) < a, f.o = (~(a ^ b) & (a ^ (a + b)) & top) != 0; break;
      case (u16)Fl::Logic: res(a); break;
      case (u16)Fl::Zero: f.z = !a; break;
      case (u16)Fl::Inc: res(a + 1), f.o = a == top - 1; break;
      case (u16)Fl::Dec: res(a - 1), f.o = a == top; break;
      case (u16)Fl::Shl: case (u16)Fl::Shr: case (u16)Fl::Sar: {
        const u64 n = v[2].lo, x = v[1].lo, w = (u64)s * 8;
        res(a);
        if (!n) break;
        if (kind == (u16)Fl::Shl) f.c = n <= w && (x >> (w - n) & 1), f.o = n == 1 && ((x >> (w - 1) ^ x >> (w - 2)) & 1);
        else if (kind == (u16)Fl::Shr) f.c = n <= w && (x >> (n - 1) & 1), f.o = n == 1 && (x >> (w - 1) & 1);
        else f.c = (u64)signExt(x, s) >> std::min<u64>(n - 1, 63) & 1;
        break;
      }
      case (u16)Fl::Bt: f.c = a >> (b & ((u64)s * 8 - 1)) & 1; break;
      case (u16)Fl::Adc: {
        const u64 cy = v[2].lo, r = (a + b + cy) & m;
        res(r), f.c = r < a || (cy && r == a), f.o = (~(a ^ b) & (a ^ r) & top) != 0;
        break;
      }
      case (u16)Fl::Sbb: {
        const u64 cy = v[2].lo, r = (a - b - cy) & m;
        res(r), f.c = a < b || (cy && a == b), f.o = ((a ^ b) & (a ^ r) & top) != 0;
        break;
      }
      case (u16)Fl::Fcmp: {  // comisd: sırasızsa üçü de bir
        const double x = s == 4 ? std::bit_cast<float>((u32)a) : std::bit_cast<double>(a), y = s == 4 ? std::bit_cast<float>((u32)b) : std::bit_cast<double>(b);
        const bool nan = std::isnan(x) || std::isnan(y);
        f.z = nan || x == y, f.c = nan || x < y, f.p = nan;
        break;
      }
      case kPopf: f = Fg::of(a); break;
      default: miss = true;
    }
    return f;
  }

  V op2(Op op, int s, V a, V b, int as) {
    if (s > 8 || as > 8) {
      switch (op) {
        case Op::And: return {a.lo & b.lo, a.hi & b.hi};
        case Op::Or: return {a.lo | b.lo, a.hi | b.hi};
        case Op::Xor: return {a.lo ^ b.lo, a.hi ^ b.hi};
        case Op::Shl: return shlV(a, (unsigned)std::min<u64>(b.lo, 200));
        case Op::Shr: return shrV(a, (unsigned)std::min<u64>(b.lo, 200));
        case Op::Eq: return {a == b, 0};
        case Op::UDiv: case Op::UMod: {
          if (b.hi || !b.lo || a.hi >= b.lo) return bad = true, V{};
          u64 r;
          const u64 q = _udiv128(a.hi, a.lo, b.lo, &r);
          return {op == Op::UDiv ? q : r, 0};
        }
        case Op::SDiv: case Op::SMod: {
          if (a.hi != (u64)((i64)a.lo >> 63) || b.hi != (u64)((i64)b.lo >> 63) || !b.lo || (b.lo == ~0ull && a.lo == 1ull << 63)) return bad = true, V{};
          const i64 q = op == Op::SDiv ? (i64)a.lo / (i64)b.lo : (i64)a.lo % (i64)b.lo;
          return {(u64)q, (u64)(q >> 63)};
        }
        default: miss = true; return {};
      }
    }
    if (op >= Op::Eq && op <= Op::SLe) return {ir::evalCmp(op, as, a.lo, b.lo), 0};
    if (op == Op::LAnd) return {a.lo && b.lo, 0};
    if (op == Op::LOr) return {a.lo || b.lo, 0};
    if ((op >= Op::FEq && op <= Op::FLe) || (op >= Op::FAdd && op <= Op::FDiv)) {
      if (as != 4 && as != 8) return miss = true, V{};
      const double x = real(a, as), y = real(b, as);
      switch (op) {
        case Op::FEq: return {x == y, 0};
        case Op::FNe: return {x != y, 0};
        case Op::FLt: return {x < y, 0};
        case Op::FLe: return {x <= y, 0};
        case Op::FAdd: return num(x + y, s);
        case Op::FSub: return num(x - y, s);
        case Op::FMul: return num(x * y, s);
        default: return num(x / y, s);
      }
    }
    bool ok = true;
    const u64 v = ir::evalBin(op, s, a.lo, b.lo, ok);
    if (!ok) bad = true;
    return {v, 0};
  }
  V op1(Op op, int s, V a, int as, int off) {
    switch (op) {
      case Op::Neg: return cut({0 - a.lo, 0}, s);
      case Op::Not: return cut({~a.lo, ~a.hi}, s);
      case Op::LNot: return {!a.lo, 0};
      case Op::ZExt: return cut(a, s);
      case Op::SExt: {
        const i64 v = signExt(a.lo, as);
        return cut({(u64)v, (u64)(v >> 63)}, s);
      }
      case Op::Extract: return cut(shrV(a, (unsigned)off * 8), s);
      case Op::Bswap: {
        u64 r = 0;
        for (int i = 0; i < s; i++) r |= (a.lo >> (i * 8) & 0xFF) << ((s - 1 - i) * 8);
        return {r, 0};
      }
      case Op::FNeg: return {a.lo ^ (s == 4 ? 0x80000000ull : 1ull << 63), 0};
      case Op::FAbs: return {a.lo & (s == 4 ? 0x7FFFFFFFull : ~(1ull << 63)), 0};
      case Op::FSqrt: return num(std::sqrt(real(a, as)), s);
      case Op::I2F: return s == 4 ? V{std::bit_cast<u32>((float)signExt(a.lo, as)), 0} : V{std::bit_cast<u64>((double)signExt(a.lo, as)), 0};
      case Op::F2F: return num(real(a, as), s);
      default: miss = true; return {};
    }
  }
  static V insert(V a, V b, int as, int bs, int off) {
    const V m = shlV(cut({~0ull, ~0ull}, bs), off * 8u), x = shlV(b, off * 8u);
    return cut({(a.lo & ~m.lo) | x.lo, (a.hi & ~m.hi) | x.hi}, as);
  }
  static V concat(V a, V b, int bs, int s) {
    const V h = shlV(a, (unsigned)bs * 8);
    return cut({h.lo | b.lo, h.hi | b.hi}, s);
  }

 private:
  std::unordered_map<N, V> memo;
  static double real(V a, int s) { return s == 4 ? std::bit_cast<float>((u32)a.lo) : std::bit_cast<double>(a.lo); }
  static V num(double v, int s) { return s == 4 ? V{std::bit_cast<u32>((float)v), 0} : V{std::bit_cast<u64>(v), 0}; }
  V value(N n) { return n->is(Op::Const) ? V{n->val, n->hi} : n->is(Op::Var) ? cut(leafValue(n->leaf, n->size), n->size) : memo.at(n); }

  V calc(N n, const V* a) {
    if (n->is(kBits)) {
      V r{n->val, 0};
      for (int i = 0; i < n->n; i++) r.lo |= (a[i].lo & 1) << (n->hi >> (i * 6) & 63);
      return r;
    }
    switch (n->op) {
      case Op::Flags: {  // sayı olarak
        if (n->aux == kCarry || n->aux == kMix) {
          Fg f = Fg::of(a[0].lo);
          f.c = a[1].lo & 1;
          if (n->aux == kMix) f.o = a[2].lo & 1;
          return {f.num(), 0};
        }
        return {fg(n->aux, a, n->k[n->aux >= (u16)Fl::Shl && n->aux <= (u16)Fl::Sar ? 1 : 0]->size).num(), 0};
      }
      case Op::Cond: return {Fg::of(a[0].lo).test(n->aux), 0};
      case Op::Select: return a[a[0].lo ? 1 : 2];
      case Op::Load: return loadValue(a[0].lo, n->size);
      case Op::Intrin:
        if (!strcmp(n->name, "__parity")) return {parityOf(a[0].lo), 0};
        return miss = true, V{};
      case Op::Insert: return insert(a[0], a[1], n->size, n->k[1]->size, n->aux);
      case Op::Concat: return concat(a[0], a[1], n->k[1]->size, n->size);
      default: return n->n == 1 ? op1(n->op, n->size, a[0], n->k[0]->size, n->aux) : op2(n->op, n->size, a[0], a[1], n->k[0]->size);
    }
  }
};

}  // namespace nester::sym
