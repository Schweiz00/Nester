// Sembolik hesap çekirdeğini rastgele ifadelerle sınar: aynı ifade bir kez olduğu gibi, bir kez de sadeleşmiş
// düğümüyle hesaplanır; ikisi her değer için aynı çıkmalıdır.  sembol_check [saniye] [tohum]
#include <atomic>
#include <chrono>
#include <cstdio>
#include <thread>

#include <windows.h>

#include "symeval.h"

using namespace nester;
using namespace nester::sym;

namespace {
struct Rng {
  u64 s;
  u64 next() {
    s ^= s << 13, s ^= s >> 7, s ^= s << 17;
    return s * 0x2545F4914F6CDD1Dull;
  }
  int below(int n) { return (int)(next() >> 33) % n; }
  u64 value() {  // sınır değerleri sık gelir
    switch (below(9)) {
      case 0: return 0;
      case 1: return ~0ull;
      case 2: return (u64)below(5);
      case 3: return 0ull - (u64)below(5);
      case 4: return 1ull << below(64);
      case 5: return (1ull << below(64)) - 1;
      case 6: return 0x8080808080808080ull;
      case 7: return next() >> below(64);
      default: return next();
    }
  }
};

// Sadeleşmemiş ağaç. k: işlem; flags düğümü ayrı tutulur.
struct T {
  Op op = Op::Const;
  int size = 8;
  u16 aux = 0;
  int leaf = -1;
  V val;
  std::vector<T*> k;
};
constexpr u16 kNum = 0x100;  // Cond.aux: sayı olarak bayraklar (pushf)

struct Eval : NodeEval {
  const V* leaf;
  explicit Eval(const V* l) : leaf(l) {}
  V leafValue(int id, int) override { return leaf[id]; }
  using NodeEval::eval;

  Fg flagsOf(const T* t) {
    if (t->aux == kCarry || t->aux == kMix) {
      Fg f = flagsOf(t->k[0]);
      f.c = eval(t->k[1]).lo & 1;
      if (t->aux == kMix) f.o = eval(t->k[2]).lo & 1;
      return f;
    }
    V v[3];
    for (size_t i = 0; i < t->k.size(); i++) v[i] = eval(t->k[i]);
    return fg(t->aux, v, t->k[t->aux >= (u16)Fl::Shl && t->aux <= (u16)Fl::Sar ? 1 : 0]->size);
  }
  V eval(const T* t) {
    if (t->leaf >= 0) return cut(leaf[t->leaf], t->size);
    if (t->op == Op::Const) return cut(t->val, t->size);
    if (t->op == Op::Cond) {
      if (t->aux == kNum && t->k[0]->aux == kPopf) return cut({(eval(t->k[0]->k[0]).lo & 0x8C5) | 0x202, 0}, t->size);  // popf, pushf
      const Fg f = flagsOf(t->k[0]);
      return t->aux == kNum ? cut({f.num(), 0}, t->size) : V{f.test(t->aux), 0};
    }
    if (t->op == Op::Select) return eval(t->k[eval(t->k[0]).lo ? 1 : 2]);
    const V a = eval(t->k[0]);
    if (t->k.size() == 1) return op1(t->op, t->size, a, t->k[0]->size, t->aux);
    const V b = eval(t->k[1]);
    if (t->op == Op::Insert) return insert(a, b, t->size, t->k[1]->size, t->aux);
    if (t->op == Op::Concat) return concat(a, b, t->k[1]->size, t->size);
    return op2(t->op, t->size, a, b, t->k[0]->size);
  }
};

constexpr int kLeaves = 5;

struct Maker {
  Rng& r;
  std::vector<std::unique_ptr<T>> pool;
  std::vector<T*> made[17];  // aynı alt ifade yeniden kullanılsın

  T* node(Op op, int size, std::vector<T*> k, u16 aux = 0) {
    pool.push_back(std::make_unique<T>());
    T* t = pool.back().get();
    t->op = op, t->size = size, t->k = std::move(k), t->aux = aux;
    if (op != Op::Flags) made[size].push_back(t);
    return t;
  }
  T* con(u64 v, int size, u64 hi = 0) {
    T* t = node(Op::Const, size, {});
    t->val = cut({v, hi}, size);
    return t;
  }
  T* leaf(int size) {
    T* t = node(Op::Var, size, {});
    t->leaf = r.below(kLeaves);
    return t;
  }
  int size() { return 1 << r.below(4); }
  T* flags(int d) {
    static const Fl kinds[] = {Fl::Sub, Fl::Sub, Fl::Sub, Fl::Add, Fl::Add, Fl::Logic, Fl::Logic, Fl::Shl, Fl::Shr, Fl::Sar, Fl::Bt, Fl::Adc, Fl::Sbb, Fl::Inc, Fl::Dec};
    const int q = r.below(19), s = size();
    if (q == 15) return node(Op::Flags, 1, {num(d - 1, 2 << r.below(3))}, kPopf);
    if (q == 16) return node(Op::Flags, 1, {flags(d - 1), cond(d - 1), cond(d - 1)}, kMix);
    if (q >= 17) return node(Op::Flags, 1, {flags(d - 1), cond(d - 1)}, kCarry);
    const Fl f = kinds[std::min(q, 14)];
    if (f == Fl::Logic) return node(Op::Flags, 1, {num(d - 1, s)}, (u16)f);
    if (f == Fl::Inc || f == Fl::Dec) {  // inc/dec CF'ye dokunmaz
      T* in = node(Op::Flags, 1, {num(d - 1, s)}, (u16)f);
      return node(Op::Flags, 1, {in, cond(d - 1)}, kCarry);
    }
    if (f == Fl::Shl || f == Fl::Shr || f == Fl::Sar) {
      T *x = num(d - 1, s), *n = con((u64)(1 + r.below(s * 8 - 1)), 1);
      return node(Op::Flags, 1, {node(f == Fl::Shl ? Op::Shl : f == Fl::Shr ? Op::Shr : Op::Sar, s, {x, n}), x, n}, (u16)f);
    }
    T *a = num(d - 1, s), *b = num(d - 1, s);
    if (f == Fl::Adc || f == Fl::Sbb) return node(Op::Flags, 1, {a, b, cond(d - 1)}, (u16)f);
    return node(Op::Flags, 1, {a, b}, (u16)f);
  }
  T* cond(int d) {
    if (d <= 0) return node(Op::ULt, 1, {leaf(4), con(r.value(), 4)});
    switch (r.below(8)) {
      case 0: case 1: case 2: return node(Op::Cond, 1, {flags(d - 1)}, (u16)r.below(16));
      case 3: case 4: {
        const int s = size();
        return node((Op)((int)Op::Eq + r.below(6)), 1, {num(d - 1, s), num(d - 1, s)});
      }
      case 5: return node(Op::LNot, 1, {cond(d - 1)});
      case 6: return node(Op::LAnd, 1, {cond(d - 1), cond(d - 1)});
      default: return node(Op::LOr, 1, {cond(d - 1), cond(d - 1)});
    }
  }
  T* num(int d, int s) {
    if (!made[s].empty() && r.below(4) == 0) return made[s][(size_t)r.below((int)made[s].size())];
    if (d <= 0) return r.below(3) ? leaf(s) : con(r.value(), s, s > 8 ? r.value() : 0);
    if (s == 16) {
      switch (r.below(9)) {
        case 0: return node(Op::Concat, 16, {num(d - 1, 8), num(d - 1, 8)});
        case 1: return node(Op::ZExt, 16, {num(d - 1, size())});
        case 2: return node(Op::SExt, 16, {num(d - 1, size())});
        case 3: return node((Op)((int)Op::And + r.below(3)), 16, {num(d - 1, 16), num(d - 1, 16)});
        case 4: return node(Op::Not, 16, {num(d - 1, 16)});
        case 5: return node(r.below(2) ? Op::Shr : Op::Shl, 16, {num(d - 1, 16), con((u64)r.below(16) * 8, 1)});
        case 6: {
          const bool sg = r.below(2);
          T *x = node(sg ? Op::SExt : Op::ZExt, 16, {num(d - 1, 8)}), *y = node(sg ? Op::SExt : Op::ZExt, 16, {num(d - 1, 8)});
          return node(sg ? (r.below(2) ? Op::SDiv : Op::SMod) : (r.below(2) ? Op::UDiv : Op::UMod), 16, {x, y});
        }
        case 7: {
          const int v = size();
          return node(Op::Insert, 16, {num(d - 1, 16), num(d - 1, v)}, (u16)(r.below(16 / v) * v));
        }
        default: return leaf(16);
      }
    }
    switch (r.below(22)) {
      case 0: case 1: case 2: return node(Op::Add, s, {num(d - 1, s), num(d - 1, s)});
      case 3: case 4: return node(Op::Sub, s, {num(d - 1, s), num(d - 1, s)});
      case 5: return node(Op::Mul, s, {num(d - 1, s), r.below(2) ? con(r.value(), s) : num(d - 1, s)});
      case 6: case 7: return node(Op::And, s, {num(d - 1, s), num(d - 1, s)});
      case 8: case 9: return node(Op::Or, s, {num(d - 1, s), num(d - 1, s)});
      case 10: case 11: return node(Op::Xor, s, {num(d - 1, s), num(d - 1, s)});
      case 12: case 13: return node(Op::Not, s, {num(d - 1, s)});
      case 14: return node(Op::Neg, s, {num(d - 1, s)});
      case 15: case 16: {
        static const Op ops[] = {Op::Shl, Op::Shr, Op::Sar, Op::Rol, Op::Ror};
        return node(ops[r.below(5)], s, {num(d - 1, s), r.below(4) ? con((u64)r.below(s * 8 + 2), 1) : num(d - 1, 1)});
      }
      case 17: {
        if (s == 1) return node(Op::Extract, 1, {num(d - 1, 8)}, (u16)r.below(8));
        const int v = 1 << r.below(s == 8 ? 3 : s == 4 ? 2 : 1);
        return r.below(3) ? node(r.below(2) ? Op::ZExt : Op::SExt, s, {num(d - 1, v)}) : node(Op::Concat, s, {num(d - 1, s / 2), num(d - 1, s / 2)});
      }
      case 18: {
        if (s == 8) return node(Op::Extract, 8, {num(d - 1, 16)}, (u16)r.below(9));
        const int from = 8;
        return node(Op::Extract, s, {num(d - 1, from)}, (u16)r.below(from - s + 1));
      }
      case 19: {
        if (s == 1) return node(Op::Select, 1, {cond(d - 1), num(d - 1, 1), num(d - 1, 1)});
        const int v = 1 << r.below(s == 8 ? 3 : s == 4 ? 2 : 1);
        return node(Op::Insert, s, {num(d - 1, s), num(d - 1, v)}, (u16)r.below(s - v + 1));
      }
      case 20: return node(Op::Select, s, {cond(d - 1), num(d - 1, s), num(d - 1, s)});
      default:
        if (s > 1 && r.below(3) == 0) return node(Op::Cond, s, {flags(d - 1)}, kNum);
        if (s > 1 && r.below(3) == 0) return node(Op::Bswap, s, {num(d - 1, s)});
        if (r.below(4) == 0) return node((Op)((int)Op::MulHU + r.below(6)), s, {num(d - 1, s), num(d - 1, s)});
        return s == 1 ? cond(d - 1) : node(Op::ZExt, s, {cond(d - 1)});
    }
  }
};

struct Build {
  Graph& g;
  std::unordered_map<const T*, N> memo;
  N flags(const T* t) {
    std::vector<N> k;
    for (T* x : t->k) k.push_back(x->op == Op::Flags ? flags(x) : (*this)(x));
    return g.flags(t->aux, k);
  }
  N operator()(const T* t) {
    if (auto it = memo.find(t); it != memo.end()) return it->second;
    N r;
    if (t->leaf >= 0) r = g.leaf(t->leaf, t->size);
    else if (t->op == Op::Const) r = g.wide(t->val.lo, t->val.hi, t->size);
    else if (t->op == Op::Cond) r = t->aux == kNum ? g.eflags(flags(t->k[0]), t->size) : g.cond(t->aux, flags(t->k[0]));
    else {
      N a = (*this)(t->k[0]);
      if (t->op == Op::Select) r = g.sel(a, (*this)(t->k[1]), (*this)(t->k[2]));
      else if (t->op == Op::Extract) r = g.ext(a, t->aux, t->size);
      else if (t->op == Op::Insert) r = g.ins(a, (*this)(t->k[1]), t->aux);
      else if (t->k.size() == 1) r = g.un(t->op, t->size, a);
      else r = g.bin(t->op, t->size, a, (*this)(t->k[1]));
    }
    memo.emplace(t, r);
    return r;
  }
};

std::string show(const T* t) {
  static const char* names[] = {"Const", "Stack", "Var", "Undef", "Load", "Neg", "Not", "LNot", "ZExt", "SExt", "Extract", "Bswap", "FNeg", "FAbs", "FSqrt", "I2F", "U2F", "F2I", "F2F", "Add", "Sub", "Mul", "MulHU", "MulHS", "UDiv", "SDiv", "UMod", "SMod", "And", "Or", "Xor", "Shl", "Shr", "Sar", "Rol", "Ror", "Concat", "Eq", "Ne", "ULt", "ULe", "SLt", "SLe", "FEq", "FNe", "FLt", "FLe", "LAnd", "LOr", "FAdd", "FSub", "FMul", "FDiv", "Select", "Insert", "Flags", "Cond"};
  char b[96];
  if (t->leaf >= 0) return snprintf(b, sizeof b, "v%d:%d", t->leaf, t->size), b;
  if (t->op == Op::Const) return snprintf(b, sizeof b, "%llX:%d", t->val.lo, t->size), b;
  snprintf(b, sizeof b, "%s%d.%X(", names[(int)t->op], t->size, t->aux);
  std::string s = b;
  for (size_t i = 0; i < t->k.size(); i++) s += (i ? ", " : "") + show(t->k[i]);
  return s + ")";
}
std::string show(N n) {
  char b[96];
  if (n->is(Op::Var)) return snprintf(b, sizeof b, "v%d:%d", n->leaf, n->size), b;
  if (n->is(Op::Const)) return snprintf(b, sizeof b, "%llX:%d%s", n->val, n->size, n->sp ? "+sp" : ""), b;
  T t;
  t.op = n->is(kBits) || n->is(Op::Intrin) ? Op::Undef : n->op, t.size = n->size, t.aux = n->aux;
  std::string s = n->is(kBits) ? "Bits(" : n->is(Op::Intrin) ? std::string(n->name) + "(" : show(&t);
  if (!s.empty() && s.back() == ')') s.pop_back();
  for (int i = 0; i < n->n; i++) s += (i ? ", " : "") + show(n->k[i]);
  return s + ")";
}

// Sırası önemsiz işlemlerin (+ * & | ^) terimleri açılıp sıralanmış yazılışı: a^(b^c) ile (c^a)^b aynı metni verir
std::string canon(N n) {
  if (!n->is(Op::Add) && !n->is(Op::Mul) && !n->is(Op::And) && !n->is(Op::Or) && !n->is(Op::Xor)) {
    if (!n->n) return show(n);
    std::string s = std::to_string((int)n->op) + "." + std::to_string(n->size) + "." + std::to_string(n->aux) + (n->name ? n->name : "") + "(";
    for (int i = 0; i < n->n; i++) s += (i ? ", " : "") + canon(n->k[i]);
    return s + ")";
  }
  std::vector<std::string> t;
  auto add = [&](auto&& self, N x) -> void {
    if (x->op != n->op || x->size != n->size) return t.push_back(canon(x));
    for (int i = 0; i < x->n; i++) self(self, x->k[i]);
  };
  add(add, n);
  std::sort(t.begin(), t.end());
  std::string s = std::to_string((int)n->op) + "." + std::to_string(n->size) + "{";
  for (const std::string& x : t) s += x + ", ";
  return s + "}";
}

std::atomic<u64> gDone{0}, gBad{0};

// Bozulan en küçük alt ifade: işlenenleri doğru, sonucu yanlış olan ilk işlem
bool blame(const T* t, const std::unordered_map<const T*, N>& memo, const V* v) {
  for (const T* k : t->k)
    if (k->op != Op::Flags ? blame(k, memo, v) : std::any_of(k->k.begin(), k->k.end(), [&](const T* q) { return q->op != Op::Flags && blame(q, memo, v); })) return true;
  auto it = memo.find(t);
  if (it == memo.end()) return false;
  Eval e(v), f(v);
  if (const V x = e.eval(t), y = f.eval(it->second); e.bad || x == y) return false;
  T top = *t;
  top.k.clear();
  printf("  SUÇLU %s", show(&top).c_str());
  for (const T* k : t->k)
    if (auto q = memo.find(k); q != memo.end()) printf("\n     işlenen %s", show(q->second).c_str());
  printf("\n     sonuç %s\n", show(it->second).c_str());
  return true;
}

void work(u64 seed, double secs) {
  Rng r{seed * 0x9E3779B97F4A7C15ull | 1};
  const auto t0 = std::chrono::steady_clock::now();
  std::unique_ptr<Graph> g;
  for (u64 it = 0; gBad < 5; it++) {
    if (it % 64 == 0 && std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() > secs) break;
    if (it % 512 == 0) g = std::make_unique<Graph>();
    Maker m{r, {}, {}};
    const int d = 1 + r.below(7), s = r.below(12) ? m.size() : 16;
    const T* t = r.below(5) ? m.num(d, s) : m.cond(d);
    Build b{*g, {}};
    N n = b(t);
    if (n->size != t->size) {
      gBad++;
      printf("BOY FARKI: %s\n -> %s\n", show(t).c_str(), show(n).c_str());
      continue;
    }
    for (int j = 0; j < 12; j++) {
      V v[kLeaves];
      for (V& x : v) x = {r.value(), r.value()};
      Eval e(v), f(v);
      const V x = e.eval(t), y = f.eval(n);
      if (e.bad) continue;
      if (e.miss || f.miss || !(x == y)) {  // f.bad önemsiz: alınmayan dalın da hesaplanması sonucu değiştirmez
        gBad++;
        printf("FARK%s: beklenen %llX:%llX, çıkan %llX:%llX\n  %s\n  -> %s\n  ", e.miss || f.miss ? " (bilinmeyen işlem)" : "", x.hi, x.lo, y.hi, y.lo, show(t).substr(0, 1500).c_str(), show(n).substr(0, 1500).c_str());
        for (V q : v) printf("%llX:%llX ", q.hi, q.lo);
        printf("\n");
        blame(t, b.memo, v);
        break;
      }
    }
    gDone++;
  }
}

// Sanal makinelerin ürettiği dolambaçlı biçimler gerçekten kısalıyor mu?
int shapes() {
  Graph g;
  int bad = 0;
  const N a = g.leaf(0, 8), b = g.leaf(1, 8), x = g.leaf(2, 4), y = g.leaf(3, 4);
  auto is = [&](const char* what, N got, N want) {
    if (got != want && canon(got) != canon(want)) bad++, printf("KISALMADI %s: %s, beklenen %s\n", what, show(got).c_str(), show(want).c_str());
  };
  auto nor = [&](N p, N q) { return g.bin(Op::And, p->size, g.un(Op::Not, p->size, p), g.un(Op::Not, q->size, q)); };
  auto nand = [&](N p, N q) { return g.bin(Op::Or, p->size, g.un(Op::Not, p->size, p), g.un(Op::Not, q->size, q)); };
  auto B = [&](Op o, N p, N q) { return g.bin(o, p->size, p, q); };
  auto K = [&](u64 v) { return g.c(v, 8); };
  is("nor nor -> and", nor(nor(a, a), nor(b, b)), B(Op::And, a, b));
  is("nor -> or", nor(nor(a, b), nor(a, b)), B(Op::Or, a, b));
  is("nor -> xor", nor(nor(a, b), nor(nor(a, a), nor(b, b))), B(Op::Xor, a, b));
  is("nand -> xor", nand(nand(a, nand(a, b)), nand(b, nand(a, b))), B(Op::Xor, a, b));
  is("sub", nor(g.add(nor(a, a), b), g.add(nor(a, a), b)), g.sub(a, b));
  is("neg", g.un(Op::Not, 8, g.add(a, -1)), g.un(Op::Neg, 8, a));
  is("mba add", g.add(B(Op::Xor, a, b), B(Op::Mul, B(Op::And, a, b), K(2))), g.add(a, b));
  is("mba add2", g.add(B(Op::Or, a, b), B(Op::And, a, b)), g.add(a, b));
  is("mba sub", g.sub(B(Op::Xor, a, b), B(Op::Mul, B(Op::And, g.un(Op::Not, 8, a), b), K(2))), g.sub(a, b));
  is("mba xor", g.sub(g.add(a, b), B(Op::Mul, B(Op::And, a, b), K(2))), B(Op::Xor, a, b));
  is("mba or", g.sub(g.add(a, b), B(Op::And, a, b)), B(Op::Or, a, b));
  is("maske", B(Op::Or, B(Op::And, a, K(0xFF00FF)), B(Op::And, a, K(~0xFF00FFull))), a);
  is("çift xor", B(Op::Xor, B(Op::Xor, a, K(0x1234)), K(0x1234)), a);
  is("alt bayt", g.ext(g.ins(a, g.leaf(4, 1), 0), 0, 1), g.leaf(4, 1));
  // cmp + pushf + and 0x40 + shr 3 -> tablo seçimi
  const N f = g.flags((u16)Fl::Sub, std::array{x, y}), e = g.eflags(f, 8);
  const N z = B(Op::Shr, B(Op::And, e, K(0x40)), g.c(3, 1));
  is("ZF seçimi", z, g.sel(g.eq(x, y), K(8), K(0)));
  is("ZF seçimi + yığın", g.add(z, g.c(0x1000, 8, 1)), g.sel(g.eq(x, y), g.c(0x1008, 8, 1), g.c(0x1000, 8, 1)));
  // a < b (işaretli): SF ile OF'yi ayrı ayrı çekip karşılaştırmak
  const N sf = B(Op::Shr, B(Op::And, e, K(0x80)), g.c(7, 1)), of = B(Op::Shr, B(Op::And, e, K(0x800)), g.c(11, 1));
  is("SF != OF", g.lnot(g.eq(B(Op::Xor, sf, of), K(0))), g.slt(x, y));
  // sub'ın sanal makinedeki bayrakları: ~a + b ve sonucun tersinden toplanır
  const N na = g.un(Op::Not, 4, x), sum = g.add(na, y), f1 = g.eflags(g.flags((u16)Fl::Add, std::array{na, y}), 8), f2 = g.eflags(g.flags((u16)Fl::Logic, std::array{g.un(Op::Not, 4, sum)}), 8);
  const N mix = g.add(B(Op::And, f1, K(0x815)), B(Op::And, f2, K(~0x815ull)));
  is("sanal sub ZF", g.bitOf(mix, 6), g.eq(x, y));
  is("sanal sub CF", g.bitOf(mix, 0), g.ult(x, y));
  is("sanal sub l", g.lxor(g.bitOf(mix, 7), g.bitOf(mix, 11)), g.slt(x, y));
  is("sanal sub be", g.lor(g.bitOf(mix, 6), g.bitOf(mix, 0)), g.lnot(g.ult(y, x)));
  is("sanal sub le", g.lor(g.bitOf(mix, 6), g.lxor(g.bitOf(mix, 7), g.bitOf(mix, 11))), g.lnot(g.slt(y, x)));
  // Sabit maskeyle xor'un parçaları, toplamın bit tersi, tek aralığa inen karşılaştırmalar, iki uçlu seçim ağacı
  auto D = [&](u64 v) { return g.c(v, 4); };
  const N lo = g.zx(g.ext(x, 0, 2), 4), dif = g.sub(x, y), inv = g.sub(g.sub(y, x), D(1));
  is("parçalı xor", B(Op::Or, B(Op::And, x, D(0xFFFFAA55)), B(Op::And, g.un(Op::Not, 4, x), D(0x55AA))), B(Op::Xor, x, D(0x55AA)));
  is("parçalı xor, kısa", B(Op::Or, B(Op::And, x, D(0xFFFFAA55)), B(Op::And, g.un(Op::Not, 4, lo), D(0x55AA))), B(Op::Xor, x, D(0x55AA)));
  is("parçalı xor, dar", B(Op::Or, B(Op::And, x, D(0xFFFFAA55)), g.zx(B(Op::And, g.un(Op::Not, 2, g.ext(x, 0, 2)), g.c(0x55AA, 2)), 4)), B(Op::Xor, x, D(0x55AA)));
  is("parçalı xor, uzun yazmaçtan", B(Op::Or, B(Op::And, g.ext(a, 0, 4), D(0xFFFFAA55)), g.zx(B(Op::And, g.un(Op::Not, 2, g.ext(a, 0, 2)), g.c(0x55AA, 2)), 4)), B(Op::Xor, g.ext(a, 0, 4), D(0x55AA)));
  is("toplam ve tersi", B(Op::Or, dif, inv), D(~0u));
  is("toplamlarla xor", B(Op::And, B(Op::Or, dif, g.un(Op::Not, 4, g.leaf(5, 4))), B(Op::Or, inv, g.leaf(5, 4))), g.un(Op::Not, 4, B(Op::Xor, dif, g.leaf(5, 4))));
  const N an = B(Op::And, x, y), nan1 = g.sub(g.un(Op::Neg, 4, an), D(1));
  is("n ^ (-n - 1)", B(Op::Xor, an, nan1), D(~0u));
  is("n + (~n & z)", g.add(an, B(Op::And, nan1, g.leaf(5, 4))), B(Op::Or, an, g.leaf(5, 4)));
  is("bir bit", g.bitOf(B(Op::Xor, x, y), 3), g.lnot(g.eq(B(Op::And, B(Op::Xor, x, y), D(8)), D(0))));
  is("ara değerle xor", B(Op::Or, B(Op::And, B(Op::Xor, dif, B(Op::And, g.leaf(6, 4), g.leaf(7, 4))), g.leaf(5, 4)), B(Op::And, B(Op::Xor, inv, B(Op::And, g.leaf(6, 4), g.leaf(7, 4))), g.un(Op::Not, 4, g.leaf(5, 4)))),
     B(Op::Xor, g.leaf(5, 4), B(Op::Xor, inv, B(Op::And, g.leaf(6, 4), g.leaf(7, 4)))));
  const N t1 = g.sub(x, D(11)), t2 = g.add(x, D(1));
  is("x + 1 < 12", g.lor(g.land(g.slt(t2, D(0x8000000C)), g.lnot(g.slt(t1, D(0)))), g.land(g.lnot(g.slt(t2, D(0x8000000C))), g.slt(t1, D(0)))), g.slt(t2, D(12)));
  is("a < 6 || a == 6", g.lor(g.ult(x, D(6)), g.eq(x, D(6))), g.ult(x, D(7)));
  // Döngü sınırı: i + 8 < (n & ~7), işaret bitlerinden
  const N ni = B(Op::And, g.ext(b, 0, 4), D(~7u)), ii = g.ext(a, 0, 4), sa = g.slt(ni, D(0)), sb = g.slt(g.add(ii, 8), D(0)), sc = g.slt(g.sub(g.sub(ni, ii), D(9)), D(0));
  is("i + 8 < (n & ~7)", g.lor(g.land(g.lor(g.lnot(sa), sb), sc), g.land(g.land(g.lnot(sa), sb), g.lnot(sc))), g.lnot(g.ult(g.add(ii, 8), ni)));
  is("i + 8 < (n & ~7), işaretli", g.lor(g.land(g.lor(sa, g.lnot(sb)), sc), g.land(g.land(sa, g.lnot(sb)), g.lnot(sc))), g.lnot(g.slt(g.add(ii, 8), ni)));
  const N q1 = g.eq(x, D(1)), q2 = g.eq(y, D(2)), u = K(0x1000), v = K(0x2000);
  is("iki uçlu ağaç", g.sel(q1, u, g.sel(q2, u, v)), g.sel(g.lor(q1, q2), u, v));
  is("iki uçlu ağaç, çapraz", g.sel(q1, g.sel(q2, u, v), g.sel(q2, v, u)), g.sel(g.lxor(q1, g.lnot(q2)), u, v));
  return bad;
}
}  // namespace

int main(int argc, char** argv) {
  SetConsoleOutputCP(65001);
  const double secs = argc > 1 ? atof(argv[1]) : 10;
  const u64 seed = argc > 2 ? strtoull(argv[2], nullptr, 0) : 1;
  const int bad = shapes();
  std::vector<std::thread> t;
  const unsigned n = std::max(1u, std::min(6u, std::thread::hardware_concurrency() - 2));
  for (unsigned i = 0; i < n; i++) t.emplace_back(work, seed * 1000 + i, secs);
  for (auto& x : t) x.join();
  printf("biçim: %d kısalmayan; rastgele: %llu ifade, %llu hata\n", bad, gDone.load(), gBad.load());
  return bad || gBad ? 1 : 0;
}
