#include "symbolic.h"

#include <bit>
#include <optional>

namespace nester::sym {
using ir::evalBin;
using ir::evalCmp;

namespace {
// Her biti, işlenenlerinin bitlerinden hesaplanan işlemler
bool bitwise(N n) {
  switch (n->op) {
    case Op::ZExt: case Op::SExt: case Op::And: case Op::Or: case Op::Xor: case Op::Not: case Op::Insert: case Op::Concat: case Op::Select: return true;
    case Op::Extract: return n->k[0]->size <= 8;
    case Op::Shr: return n->k[1]->isC();
    default: return n->is(kBits);
  }
}
// Boy değiştirme ve kaydırmaların altında gerçekten bir bit işlemi var mı
bool composed(N n) {
  while (n->is(Op::ZExt) || n->is(Op::SExt) || (n->is(Op::Extract) && n->k[0]->size <= 8) || (n->is(Op::Shr) && n->k[1]->isC())) n = n->k[0];
  return bitwise(n);
}
bool isLogic(N n) { return n->size <= 8 && (n->is(Op::And) || n->is(Op::Or) || n->is(Op::Xor) || n->is(Op::Not)); }
// (uint8_t)x gibi: x'in alt baytları, üstü sıfır. Öyleyse x, değilse nullptr
N low(N n) { return n->is(Op::ZExt) && n->k[0]->is(Op::Extract) && !n->k[0]->aux ? n->k[0]->k[0] : nullptr; }
bool soft(N n) { return isLogic(n) || (n->is(Op::ZExt) && isLogic(n->k[0])); }
bool pow2(u64 v) { return v && !(v & (v - 1)); }

// Üç değişkenli mantık fonksiyonlarının en kısa kuruluşu. Tablo: i. bit, değişkenler i'nin bitleri iken sonuç.
struct Fns {
  u8 cost[256];
  Op op[256]{};
  u8 l[256]{}, r[256]{};
  Fns() {
    std::fill(std::begin(cost), std::end(cost), (u8)99);
    for (int t : {0x00, 0xFF, 0xAA, 0xCC, 0xF0}) cost[t] = 0;
    for (int k = 1; k < 12; k++)
      for (int a = 0; a < 256; a++) {
        if (cost[a] >= k) continue;
        auto put = [&](int t, Op o, int b) {
          if (cost[t] > k) cost[t] = (u8)k, op[t] = o, l[t] = (u8)a, r[t] = (u8)b;
        };
        if (cost[a] == k - 1) put(~a & 0xFF, Op::Not, a);
        for (int b = a + 1; b < 256; b++)
          if (cost[b] < k && cost[a] + cost[b] + 1 == k) put(a ^ b, Op::Xor, b), put(a & b, Op::And, b), put(a | b, Op::Or, b);
      }
  }
};
const Fns& fns() {
  static const Fns f;
  return f;
}
}  // namespace

// ---------------------------------------------------------------- düğümler

u64 Graph::hashOf(const Node& n) {
  u64 h = (u64)n.op << 56 ^ (u64)n.size << 48 ^ (u64)n.aux << 24 ^ (u64)(u8)n.sp << 16 ^ n.n;
  auto mix = [&](u64 v) { h = (h ^ v) * 0xFF51AFD7ED558CCDull, h ^= h >> 29; };
  if (n.val | n.hi) mix(n.val), mix(n.hi);
  mix((u64)(u32)n.leaf ^ (u64)n.name << 1);
  for (int i = 0; i < n.n; i++) mix(n.k[i]->id);
  return h ^ h >> 32;
}
bool Graph::alike(const Node& a, const Node& b) {
  if (a.op != b.op || a.size != b.size || a.aux != b.aux || a.sp != b.sp || a.n != b.n || a.val != b.val || a.hi != b.hi || a.leaf != b.leaf || a.name != b.name) return false;
  for (int i = 0; i < a.n; i++)
    if (a.k[i] != b.k[i]) return false;
  return true;
}

Graph::Graph() : set_(1 << 15), consts_(1 << 14) {}

bool Graph::isB(N n) {
  switch (n->op) {
    case Op::LNot: case Op::Eq: case Op::Ne: case Op::ULt: case Op::ULe: case Op::SLt: case Op::SLe: case Op::FEq: case Op::FNe: case Op::FLt: case Op::FLe: case Op::LAnd: case Op::LOr: case Op::Cond: return true;
    case Op::Const: return n->size == 1 && n->val <= 1;
    case Op::Intrin: return n->size == 1 && (!strcmp(n->name, "__parity") || !strcmp(n->name, "__unordered"));
    default: return false;
  }
}

N Graph::intern(Node& n) {
  const u64 h = hashOf(n);
  size_t at = h & (set_.size() - 1);
  for (; set_[at].n; at = (at + 1) & (set_.size() - 1))
    if (set_[at].hash == h && alike(*set_[at].n, n)) return set_[at].n;
  n.weight = 1, n.stk = n.sp != 0;
  for (int i = 0; i < n.n; i++) n.weight = std::min<u32>(n.weight + n.k[i]->weight, 1u << 20), n.stk |= n.k[i]->stk;
  if (n.is(Op::Const)) n.arms = n.size <= 8;
  else if (isB(&n)) n.arms = 2;
  else if (n.is(Op::Select) && n.k[1]->arms && n.k[2]->arms) n.arms = (u8)std::min(255, n.k[1]->arms + n.k[2]->arms);
  Node* p = place(n);
  set_[at] = {h, p};
  if (++others_ * 2 > set_.size()) {
    std::vector<Slot> big(set_.size() * 2);
    for (auto& s : set_) {
      if (!s.n) continue;
      size_t i = s.hash & (big.size() - 1);
      while (big[i].n) i = (i + 1) & (big.size() - 1);
      big[i] = s;
    }
    set_ = std::move(big);
  }
  return p;
}
Node* Graph::place(const Node& n) {
  constexpr size_t kChunk = 2048;
  if (pool_.empty() || used_ == kChunk) pool_.emplace_back(new Node[kChunk]), used_ = 0;
  Node* p = &pool_.back()[used_++];
  *p = n;
  p->id = (u32)++total_;
  return p;
}
N Graph::raw(Op op, int size, std::initializer_list<N> k, u16 aux) {
  Node n;
  n.op = op, n.size = (u8)size, n.aux = aux;
  for (N x : k) n.k[n.n++] = x;
  return intern(n);
}
const char* Graph::str(const char* s) { return names_.insert(s).first->c_str(); }

N Graph::c(u64 v, int size, int sp) {
  if (size > 8) return wide(v, 0, size);
  const u64 m = maskOf(size);
  if (!sp && size == ptr_) sp = ((v - lo_) & m) < len_ ? 1 : ((~v - lo_) & m) < len_ ? -1 : 0;
  v &= m, sp = std::clamp(sp, -3, 3);
  auto slot = [](u64 v, int size, int sp, size_t n) {
    u64 h = (v ^ (u64)(size * 8 + sp) << 56) * 0x9E3779B97F4A7C15ull;
    return (size_t)(h ^ h >> 32) & (n - 1);
  };
  size_t at = slot(v, size, sp, consts_.size());
  for (; consts_[at].n; at = (at + 1) & (consts_.size() - 1))
    if (consts_[at].val == v && consts_[at].n->size == size && consts_[at].n->sp == sp) return consts_[at].n;
  Node n;
  n.op = Op::Const, n.size = (u8)size, n.val = v, n.sp = (i8)sp, n.stk = sp != 0, n.arms = 1;
  Node* p = place(n);
  consts_[at] = {v, p};
  if (++constants_ * 2 > consts_.size()) {
    std::vector<ConstSlot> big(consts_.size() * 2);
    for (auto& s : consts_) {
      if (!s.n) continue;
      size_t i = slot(s.val, s.n->size, s.n->sp, big.size());
      while (big[i].n) i = (i + 1) & (big.size() - 1);
      big[i] = s;
    }
    consts_ = std::move(big);
  }
  return p;
}
N Graph::wide(u64 lo, u64 hi, int size) {
  if (size <= 8) return c(lo, size);
  Node n;
  n.op = Op::Const, n.size = (u8)size, n.val = lo, n.hi = hi;
  return intern(n);
}
N Graph::leaf(int id, int size) {
  Node n;
  n.op = Op::Var, n.size = (u8)size, n.leaf = id;
  return intern(n);
}

// ---------------------------------------------------------------- seçim ağaçları

N Graph::prune(N t, N q, bool v) {
  if (!t->is(Op::Select)) return t;
  if (t->k[0] == q) return prune(t->k[v ? 1 : 2], q, v);
  N a = prune(t->k[1], q, v), b = prune(t->k[2], q, v);
  return a == t->k[1] && b == t->k[2] ? t : sel(t->k[0], a, b);
}
N Graph::sel(N q, N a, N b) {
  if (q->isC()) return q->val ? a : b;
  if (a == b) return a;
  if (q->is(Op::LNot)) return sel(q->k[0], b, a);
  if (a->size == 1 && isB(a) && isB(b)) return lor(land(q, a), land(lnot(q), b));
  a = prune(a, q, true), b = prune(b, q, false);
  if (a == b) return a;
  // Aynı uç iki yerdeyse koşullar birleşir: q ? X : r ? X : Y  ->  q || r ? X : Y
  if (b->is(Op::Select)) {
    if (b->k[1] == a) return sel(lor(q, b->k[0]), a, b->k[2]);
    if (b->k[2] == a) return sel(lor(q, lnot(b->k[0])), a, b->k[1]);
  }
  if (a->is(Op::Select)) {
    if (a->k[1] == b) return sel(lor(lnot(q), a->k[0]), b, a->k[2]);
    if (a->k[2] == b) return sel(land(q, a->k[0]), a->k[1], b);
  }
  if (a->is(Op::Select) && b->is(Op::Select)) {  // yalnız iki uç var: tek koşul
    const bool turned = a->k[1] == b->k[2] && a->k[2] == b->k[1];
    if (turned || (a->k[1] == b->k[1] && a->k[2] == b->k[2])) return sel(lor(land(q, a->k[0]), land(lnot(q), turned ? lnot(b->k[0]) : b->k[0])), a->k[1], a->k[2]);
  }
  if (q->is(Op::LAnd) || q->is(Op::LOr))  // koşul ile tersinden kısa olanı
    if (N r = lnot(q); !r->is(Op::LNot) && (r->weight != q->weight ? r->weight < q->weight : r->id < q->id)) q = r, std::swap(a, b);
  return raw(Op::Select, a->size, {q, a, b});
}
N Graph::mapTree(N n, const std::function<N(N)>& fn) {
  if (n->isC()) return fn(n);
  if (n->is(Op::Select)) {
    N a = mapTree(n->k[1], fn), b = mapTree(n->k[2], fn);
    return sel(n->k[0], a, b);
  }
  N a = fn(c(1, 1)), b = fn(c(0, 1));
  return sel(n, a, b);
}

// ---------------------------------------------------------------- toplamlar

void Graph::gather(N n, u64 k, Lin& l, int depth) {
  if (n->isC()) {
    l.c += n->val * k;
    if (n->sp)
      if (const i64 q = signExt(k, n->size); q >= -3 && q <= 3) l.sp += n->sp * (int)q;
    return;
  }
  if (depth < 40 && l.t.size() < 24) {
    if (n->is(Op::Add)) return gather(n->k[0], k, l, depth + 1), gather(n->k[1], k, l, depth + 1);
    if (n->is(Op::Mul) && n->k[1]->isC()) return gather(n->k[0], k * n->k[1]->val, l, depth + 1);
    if (n->is(Op::Not)) return l.c -= k, gather(n->k[0], 0 - k, l, depth + 1);
  }
  for (auto& [x, q] : l.t)
    if (x == n) return (void)(q += k);
  l.t.push_back({n, k});
}

// Mantık ve aritmetik karışımı toplam, (a ^ b) + 2 * (a & b) gibi: terimlerin hepsi aynı en çok üç değerin bit işlemiyse
// toplam, değerlerin 0/1 birleşimlerindeki katsayılarla tam olarak belirlenir; oradan en kısa biçimi yeniden kurulur.
bool Graph::mba(Lin& l, int size) {
  bool any = false;
  for (auto& t : l.t) any |= soft(t.first);
  if (!any || l.t.size() < 2) return false;
  std::vector<N> a;
  int left = 60;
  for (auto& t : l.t)
    if (!atoms(t.first, size, a, 3, left)) return false;
  std::sort(a.begin(), a.end(), [](N x, N y) { return x->id < y->id; });
  const u64 m = maskOf(size);
  const int n = (int)a.size();
  u64 w[8]{};
  for (u32 s = 0; s < (1u << n); s++)
    for (auto& [x, k] : l.t) {
      const u64 v = evalLogic(x, size, a, s) & m;
      if (v && v != m) return false;  // içinde sabit maske var
      if (v) w[s] += k;
    }
  for (int i = 0; i < n; i++)
    for (u32 s = 0; s < (1u << n); s++)
      if (s >> i & 1) w[s] -= w[s ^ 1u << i];
  Lin r;
  r.c = l.c - w[0], r.sp = l.sp;
  auto nz = [&](u64 v) { return (v & m) != 0; };
  std::vector<std::pair<N, u64>> extra;
  if (!nz(n == 3 ? w[7] : 0))
    for (int i = 0; i < n; i++)
      for (int j = i + 1; j < n; j++) {
        u64 &p = w[(size_t)1 << i | (size_t)1 << j], &x = w[(size_t)1 << i], &y = w[(size_t)1 << j];
        if (!nz(p)) continue;
        // Aynı katsayılar üç biçimde yazılabilir: a & b, a | b, a ^ b
        const u64 h = (p & m) % 2 ? 0 : 0 - (u64)(signExt(p, size) / 2);
        const int plain = nz(x) + nz(y), orr = nz(x + p) + nz(y + p), xr = nz(h) ? nz(x - h) + nz(y - h) : 9;
        if (xr < plain && xr <= orr) extra.push_back({logic(Op::Xor, size, a[(size_t)i], a[(size_t)j]), h}), x -= h, y -= h, p = 0;
        else if (orr < plain) extra.push_back({logic(Op::Or, size, a[(size_t)i], a[(size_t)j]), 0 - p}), x += p, y += p, p = 0;
      }
  for (u32 s = 1; s < (1u << n); s++) {
    if (!nz(w[s])) continue;
    N x = nullptr;
    for (int i = 0; i < n; i++)
      if (s >> i & 1) x = x ? logic(Op::And, size, x, a[(size_t)i]) : a[(size_t)i];
    r.t.push_back({x, w[s]});
  }
  for (auto& e : extra) r.t.push_back(e);
  auto weight = [](const Lin& q) {
    u32 s = 0;
    for (auto& t : q.t) s += t.first->weight;
    return s;
  };
  if (r.t.size() > l.t.size() || (r.t.size() == l.t.size() && weight(r) >= weight(l))) return false;
  l = std::move(r);
  return true;
}

N Graph::build(Lin& l, int size) {
  const u64 m = maskOf(size);
  auto tidy = [&] {
    std::erase_if(l.t, [&](auto& t) { return !(t.second & m); });
    std::sort(l.t.begin(), l.t.end(), [](auto& a, auto& b) { return a.first->id < b.first->id; });
  };
  tidy();
  if (mba(l, size)) tidy();
  int arms = 1;
  for (auto& t : l.t) arms = std::min(arms * t.first->arms, 1000);
  if (arms && arms <= 16) {  // hiç bilinmeyen terim yok
    N r = c(l.c, size, l.sp);
    for (auto& [x, q] : l.t) {
      const i64 k = signExt(q, size);
      N t = mapTree(x, [&, q = q](N v) { return c(v->val * q, size, k >= -3 && k <= 3 ? v->sp * (int)k : 0); });
      r = mapTree(t, [&](N p) { return mapTree(r, [&](N s) { return c(p->val + s->val, size, p->sp + s->sp); }); });
    }
    return r;
  }
  // Ortak biti olmayan iki değerin toplamı: birleştirme
  if (l.t.size() == 2 && !(l.c & m) && !l.sp && (l.t[0].second & m) == 1 && (l.t[1].second & m) == 1 && isLogic(l.t[0].first) && isLogic(l.t[1].first))
    if (logic(Op::And, size, l.t[0].first, l.t[1].first)->isC(0)) return logic(Op::Or, size, l.t[0].first, l.t[1].first);
  N r = nullptr;
  for (auto& [x, q] : l.t) {
    N t = (q & m) == 1 ? x : raw(Op::Mul, size, {x, c(q, size)});
    r = r ? raw(Op::Add, size, {r, t}) : t;
  }
  return (l.c & m) || l.sp ? raw(Op::Add, size, {r, c(l.c, size, l.sp)}) : r;
}

// ---------------------------------------------------------------- bitler

bool Graph::asBits(N n, Bits& b) {
  if (n->size > 8 || n->stk) return false;
  b = {};
  if (n->isC()) return b.ones = n->val, true;
  if (isB(n)) return b.b[0] = n, true;
  if (n->is(kBits)) {
    b.ones = n->val;
    for (int i = 0; i < n->n; i++) b.b[n->hi >> (i * 6) & 63] = n->k[i];
    return true;
  }
  if (!n->is(Op::Select) || !n->k[1]->isC() || !n->k[2]->isC()) return false;
  const u64 x = n->k[1]->val, y = n->k[2]->val;
  if (std::popcount(x ^ y) > 4) return false;
  b.ones = x & y;
  for (u64 d = x ^ y; d; d &= d - 1) {
    const int i = std::countr_zero(d);
    b.b[(size_t)i] = x >> i & 1 ? n->k[0] : lnot(n->k[0]);
  }
  return true;
}
// Bilinmeyen biti az olan her değer
bool Graph::loose(N n, Bits& b) {
  if (asBits(n, b)) return true;
  if (n->size > 8 || n->stk) return false;
  const Known k = known(n);
  const u64 un = maskOf(n->size) & ~(k.zero | k.one);
  if (std::popcount(un) > 6) return false;
  b = {}, b.ones = k.one;
  for (u64 q = un; q; q &= q - 1) {
    const int i = std::countr_zero(q);
    N x = bitOf(n, i);
    if (!x->isC()) b.b[(size_t)i] = x;
    else if (x->val) b.ones |= 1ull << i;
  }
  return true;
}
// Değeri en çok üç bilinmeyen bite bağlıysa sabitler arasından seçim ağacı, değilse nullptr. Sanal makineler koşulu
// "(bayraklar & 0x41) + 0x7FFF >> 15" gibi aritmetikle sınar
N Graph::few(N a) {
  if (a->arms) return a->arms <= 8 ? a : nullptr;
  if (a->size > 8 || a->stk || !a->n) return nullptr;
  if (auto it = few_.find(a->id); it != few_.end()) return it->second;
  few_.emplace(a->id, nullptr);  // hesap kendine dönerse
  N r = fewTree(a);
  if (r && (!r->arms || r->arms > 8)) r = nullptr;
  return few_[a->id] = r;
}
N Graph::fewTree(N a) {
  const int s = a->size;
  if (a->is(Op::Add) || (a->is(Op::Mul) && a->k[1]->isC())) {
    Lin l;
    gather(a, 1, l, 0);
    std::vector<N> t;
    int arms = 1;
    for (auto& [x, q] : l.t) {
      N f = few(x);
      if (!f || (arms *= f->arms) > 8) return nullptr;
      t.push_back(f);
    }
    N r = c(l.c, s, l.sp);
    for (size_t i = 0; i < t.size(); i++)
      r = mapTree(t[i], [&](N p) { return mapTree(r, [&](N q) { return c(zx(p, s)->val * l.t[i].second + q->val, s, q->sp); }); });
    return r;
  }
  // Yalnız bitleri işlenenlerinin bitleri olan işlemler: ötekilerde koşul yine a'nın kendisine dayanır, hesap bitmezdi
  if (!bitwise(a)) return nullptr;
  const Known k = known(a);
  const u64 un = maskOf(s) & ~(k.zero | k.one);
  if (std::popcount(un) > 3) return nullptr;
  const std::function<N(u64, u64)> tree = [&](u64 left, u64 v) -> N {
    if (!left) return c(v, s);
    const int i = std::countr_zero(left);
    left &= left - 1;
    N yes = tree(left, v | 1ull << i), no = tree(left, v);
    return sel(bitOf(a, i), yes, no);
  };
  return tree(un, k.one);
}
// Bitlerden değer; altıdan çok bilinmeyen bit varsa nullptr
N Graph::fromBits(const Bits& b, int size) {
  Node q;
  q.op = kBits, q.size = (u8)size, q.val = b.ones & maskOf(size);
  N base = nullptr;
  bool one = true;
  for (int i = 0; i < size * 8; i++) {
    N x = b.b[(size_t)i];
    if (!x) continue;
    if (x->isC()) {
      if (x->val) q.val |= 1ull << i;
      continue;
    }
    if (q.n == 6) return nullptr;
    N p = x->is(Op::LNot) ? x->k[0] : x;
    if (!base) base = p;
    one &= base == p;
    q.hi |= (u64)i << (q.n * 6), q.k[q.n++] = x;
  }
  if (!q.n) return c(q.val, size);
  if (!one) return intern(q);
  u64 x = q.val, y = q.val;
  for (int i = 0; i < q.n; i++) (q.k[i] == base ? x : y) |= 1ull << (q.hi >> (i * 6) & 63);
  return sel(base, c(x, size), c(y, size));
}

Graph::Known Graph::known(N n, int depth) const {
  const int s = n->size;
  if (s > 8 || n->stk) return {};
  const u64 m = maskOf(s);
  if (n->isC()) return n->sp ? Known{} : Known{~n->val & m, n->val};
  if (isB(n)) return {m & ~1ull, 0};
  if (n->is(kBits)) {
    Known k{~n->val & m, n->val};
    for (int i = 0; i < n->n; i++) k.zero &= ~(1ull << (n->hi >> (i * 6) & 63));
    return k;
  }
  if (depth > 6 || !n->n) return {};
  auto of = [&](int i) { return known(n->k[i], depth + 1); };
  const bool cnt = n->n == 2 && n->k[1]->isC() && n->k[1]->val < (u64)s * 8;
  const u64 c1 = cnt ? n->k[1]->val : 0;
  switch (n->op) {
    case Op::ZExt: {
      Known k = of(0);
      k.zero |= m & ~maskOf(n->k[0]->size);
      return k;
    }
    case Op::SExt: {
      Known k = of(0);
      const u64 up = m & ~maskOf(n->k[0]->size), top = 1ull << (n->k[0]->size * 8 - 1);
      if (k.zero & top) k.zero |= up;
      if (k.one & top) k.one |= up;
      return k;
    }
    case Op::Not: {
      const Known k = of(0);
      return {k.one, k.zero};
    }
    case Op::And: {
      const Known a = of(0), b = of(1);
      return {a.zero | b.zero, a.one & b.one};
    }
    case Op::Or: {
      const Known a = of(0), b = of(1);
      return {a.zero & b.zero, a.one | b.one};
    }
    case Op::Xor: {
      const Known a = of(0), b = of(1);
      return {(a.zero & b.zero) | (a.one & b.one), (a.zero & b.one) | (a.one & b.zero)};
    }
    case Op::Add: {
      const Known a = of(0), b = of(1);
      const u64 hi = (~a.zero & m) + (~b.zero & m), lo = a.one + b.one;
      const u64 sure = (a.zero | a.one) & (b.zero | b.one) & (~(hi ^ a.zero ^ b.zero) | (lo ^ a.one ^ b.one));
      // Elde bilinmeyen en düşük bitten sonrası bilinmez
      return {~hi & sure & m, lo & sure & m};
    }
    case Op::Mul: {
      const Known a = of(0), b = of(1);
      const int t = std::countr_one(a.zero) + std::countr_one(b.zero);
      if (n->k[1]->isC() && pow2(n->k[1]->val)) {
        const int k = std::countr_zero(n->k[1]->val);
        return {(a.zero << k | ((1ull << k) - 1)) & m, a.one << k & m};
      }
      return {t >= 64 ? m : ((1ull << t) - 1) & m, 0};
    }
    case Op::Shl: {
      if (!cnt) break;
      const Known a = of(0);
      return {(a.zero << c1 | ((1ull << c1) - 1)) & m, a.one << c1 & m};
    }
    case Op::Shr: {
      if (!cnt) break;
      const Known a = of(0);
      return {a.zero >> c1 | (m & ~(m >> c1)), a.one >> c1};
    }
    case Op::Rol: case Op::Ror: {
      if (!cnt) break;
      const Known a = of(0);
      bool ok = true;
      return {evalBin(n->op, s, a.zero, c1, ok), evalBin(n->op, s, a.one, c1, ok)};
    }
    case Op::Extract: {
      if (n->k[0]->size > 8) break;
      const Known a = of(0);
      return {a.zero >> (n->aux * 8) & m, a.one >> (n->aux * 8) & m};
    }
    case Op::Insert: {
      const Known a = of(0), b = of(1);
      const u64 w = maskOf(n->k[1]->size) << (n->aux * 8);
      return {(a.zero & ~w) | (b.zero << (n->aux * 8) & w), (a.one & ~w) | (b.one << (n->aux * 8) & w)};
    }
    case Op::Concat: {
      const Known a = of(0), b = of(1);
      const int z = n->k[1]->size * 8;
      return {(a.zero << z | b.zero) & m, (a.one << z | b.one) & m};
    }
    case Op::Select: {
      const Known a = of(1), b = of(2);
      return {a.zero & b.zero, a.one & b.one};
    }
    default: break;
  }
  return {};
}

N Graph::bitOf(N v, int i) {
  if (i >= v->size * 8) return c(0, 1);
  if (v->isC()) return c((i < 64 ? v->val >> i : v->hi >> (i - 64)) & 1, 1);
  if (v->arms) return mapTree(v, [&](N x) { return c(x->val >> i & 1, 1); });
  Bits b;
  if (asBits(v, b)) return b.b[(size_t)i] ? b.b[(size_t)i] : c(b.ones >> i & 1, 1);
  switch (v->op) {
    case Op::And: case Op::Or: case Op::Xor: {
      N x = bitOf(v->k[0], i), y = bitOf(v->k[1], i), r = v->is(Op::And) ? land(x, y) : v->is(Op::Or) ? lor(x, y) : lxor(x, y);
      // İki yanda da yalnız sayının bir biti varsa parçalamak bir şey kazandırmaz: (a ^ b) & 1 öyle kalır
      auto test = [](N t) {
        if (t->is(Op::LNot)) t = t->k[0];
        return t->is(Op::Eq) && t->k[1]->isC(0) && t->k[0]->is(Op::And) && t->k[0]->k[1]->isC() && pow2(t->k[0]->k[1]->val);
      };
      if (i == v->size * 8 - 1 || v->size > 8 || !test(x) || !test(y) || r->isC() || test(r)) return r;
      const int z = i < 8 ? 1 : i < 16 ? 2 : i < 32 ? 4 : 8;
      return raw(Op::LNot, 1, {raw(Op::Eq, 1, {raw(Op::And, z, {ext(v, 0, z), c(1ull << i, z)}), c(0, z)})});
    }
    case Op::Not: return lnot(bitOf(v->k[0], i));
    case Op::ZExt: return bitOf(v->k[0], i);
    case Op::SExt: return bitOf(v->k[0], std::min(i, v->k[0]->size * 8 - 1));
    case Op::Extract:
      if (v->k[0]->size <= 8) return bitOf(v->k[0], i + v->aux * 8);
      break;
    case Op::Select: return sel(v->k[0], bitOf(v->k[1], i), bitOf(v->k[2], i));
    case Op::Insert: {
      const int o = i - v->aux * 8;
      return o >= 0 && o < v->k[1]->size * 8 ? bitOf(v->k[1], o) : bitOf(v->k[0], i);
    }
    case Op::Concat: return i < v->k[1]->size * 8 ? bitOf(v->k[1], i) : bitOf(v->k[0], i - v->k[1]->size * 8);
    case Op::Shr:
      if (v->k[1]->isC()) return bitOf(v->k[0], i + (int)v->k[1]->val);
      break;
    case Op::Mul:
      if (v->k[1]->isC() && pow2(v->k[1]->val)) {
        const int k = std::countr_zero(v->k[1]->val);
        return i < k ? c(0, 1) : bitOf(v->k[0], i - k);
      }
      if (N f = v->size <= 8 ? few(v) : nullptr) return bitOf(f, i);
      break;
    case Op::Add: {
      if (v->size > 8 || v->stk) break;
      if (N f = few(v)) return bitOf(f, i);
      const Known x = known(v->k[0]), y = known(v->k[1]);
      if (!(maskOf(v->size) & ~(x.zero | y.zero))) return lor(bitOf(v->k[0], i), bitOf(v->k[1], i));
      break;
    }
    default: break;
  }
  if (v->size > 8) return bitOf(ext(v, i / 64 * 8, 8), i % 64);
  if (i == v->size * 8 - 1) return slt(v, c(0, v->size));
  return lnot(eq(logic(Op::And, v->size, v, c(1ull << i, v->size)), c(0, v->size)));
}

// ---------------------------------------------------------------- bit işlemleri

// Bit işlemlerinin dayandığı değerler, size boyunda. Dar işlemler ZExt'in içinden de okunur.
// Toplamın bit tersi yine bir toplamdır: ~(x - y) = y - x - 1. Toplam değilse nullptr
N Graph::flip(N n) {
  if (n->is(Op::Xor) ? !flip(n->k[0]) && !flip(n->k[1]) : !n->is(Op::Add) && !(n->is(Op::Mul) && n->k[1]->isC())) return nullptr;
  if (auto it = flip_.find(n->id); it != flip_.end()) return it->second;
  N r = logic(Op::Not, n->size, n, nullptr, false);
  return flip_[n->id] = r;
}
bool Graph::atoms(N n, int size, std::vector<N>& a, size_t max, int& left) {
  if (--left < 0) return false;
  if (n->isC()) return true;
  if (soft(n)) {
    for (int i = 0; i < n->n; i++)
      if (!atoms(n->k[i], size, a, max, left)) return false;
    return true;
  }
  if (N x = low(n); x && x->size >= size) return atoms(ext(x, 0, size), size, a, max, left);
  if (n->size != size) n = n->is(Op::Extract) && !n->aux && n->k[0]->size >= size ? ext(n->k[0], 0, size) : zx(n, size);
  if (std::find(a.begin(), a.end(), n) != a.end()) return true;
  if (N f = flip(n); f && std::find(a.begin(), a.end(), f) != a.end()) return true;
  else if (f && soft(f)) return atoms(f, size, a, max, left);  // -(x & y) - 1 aslında ~(x & y)
  if (a.size() >= max) return false;
  a.push_back(n);
  return true;
}
u64 Graph::evalLogic(N n, int size, const std::vector<N>& a, u32 asg) {
  if (n->isC()) return n->val;
  auto find = [&](N x) -> std::optional<u64> {
    for (size_t i = 0; i < a.size(); i++)
      if (a[i] == x) return asg >> i & 1 ? ~0ull : 0;
    if (N f = flip(x))
      for (size_t i = 0; i < a.size(); i++)
        if (a[i] == f) return asg >> i & 1 ? 0 : ~0ull;
    return std::nullopt;
  };
  if (n->size == size)
    if (auto v = find(n)) return *v;
  if (soft(n)) {
    const u64 x = evalLogic(n->k[0], size, a, asg);
    if (n->is(Op::ZExt)) return x & maskOf(n->k[0]->size);
    if (n->is(Op::Not)) return ~x;
    const u64 y = evalLogic(n->k[1], size, a, asg);
    return n->is(Op::And) ? x & y : n->is(Op::Or) ? x | y : x ^ y;
  }
  if (N x = low(n); x && x->size >= size) return evalLogic(ext(x, 0, size), size, a, asg) & maskOf(n->k[0]->size);
  if (n->size != size) n = n->is(Op::Extract) && !n->aux && n->k[0]->size >= size ? ext(n->k[0], 0, size) : zx(n, size);
  if (const auto v = find(n)) return *v;
  N f = flip(n);
  return f && soft(f) ? ~evalLogic(f, size, a, asg) : 0;
}
// Dipteki değerler üçten çoksa ara değerler bütün sayılır: en üstteki işlemden başlayıp üç değere sığdıkça açılır,
// en az değere dayanan kesit alınır. Dönüş: açılan işlem sayısı, bulunamadıysa 0
int Graph::cutAtoms(N a, N b, int size, std::vector<N>& best) {
  auto add = [&](std::vector<N>& w, N n) {
    if (N f = soft(n) ? nullptr : flip(n); f && soft(f)) n = f;
    if (n->isC() || std::find(w.begin(), w.end(), n) != w.end()) return;
    if (N f = flip(n); f && std::find(w.begin(), w.end(), f) != w.end()) return;
    w.push_back(n);
  };
  std::vector<N> w, shut;
  add(w, a);
  if (b) add(w, b);
  int opened = 0, at = 0;
  best.clear();
  for (int step = 0; step < 16; step++) {
    N top = nullptr;
    for (N x : w)
      if (isLogic(x) && x->size == size && std::find(shut.begin(), shut.end(), x) == shut.end() && (!top || x->id > top->id)) top = x;
    if (!top) break;
    std::vector<N> z;
    for (N x : w)
      if (x != top) add(z, x);
    for (int i = 0; i < top->n; i++) add(z, top->k[i]);
    if (z.size() > 3) {
      shut.push_back(top);
      continue;
    }
    w = std::move(z), opened++;
    if (!at || w.size() <= best.size()) best = w, at = opened;
  }
  return at;
}
N Graph::fromTable(u8 t, const std::vector<N>& a, int size) {
  if (t == 0x00 || t == 0xFF) return c(t ? ~0ull : 0, size);
  if (t == 0xAA) return a[0];
  if (t == 0xCC) return a[1];
  if (t == 0xF0) return a[2];
  const Fns& f = fns();
  N l = fromTable(f.l[t], a, size);
  return logic(f.op[t], size, l, f.op[t] == Op::Not ? nullptr : fromTable(f.r[t], a, size), false);
}
// İç içe geçmiş bit işlemlerini doğruluk tablosuyla en kısa biçimine indirir. Sanal makineler her şeyi
// NAND / NOR ile kurar: ~(~(a | b) | ~(~a | ~b)) yeniden a ^ b olur. b: Not için nullptr.
N Graph::table(Op op, int size, N a, N b) {
  std::vector<N> v;
  int left = 60, old;
  if (atoms(a, size, v, 3, left) && (!b || atoms(b, size, v, 3, left))) old = 1 + (60 - left) - (int)v.size();  // kabaca işlem sayısı
  else if (old = cutAtoms(a, b, size, v); old++) {}
  else return nullptr;
  std::sort(v.begin(), v.end(), [](N x, N y) { return x->id < y->id; });
  const u64 m = maskOf(size);
  u64 r[8];
  for (u32 s = 0; s < 8; s++) {
    const u32 q = s & ((1u << v.size()) - 1);
    const u64 x = evalLogic(a, size, v, q), y = b ? evalLogic(b, size, v, q) : 0;
    r[s] = (op == Op::And ? x & y : op == Op::Or ? x | y : op == Op::Xor ? x ^ y : ~x) & m;
  }
  // Sabit maskeler yüzünden bitler ayrı fonksiyonlara düşebilir
  struct Group {
    u8 t;
    u64 mask;
  } g[3];
  int n = 0, cost = 0;
  const Fns& f = fns();
  for (u64 rest = m; rest;) {
    if (n == 3) return nullptr;
    const int i = std::countr_zero(rest);
    u64 same = rest;
    u8 t = 0;
    for (u32 s = 0; s < 8; s++) {
      const bool o = r[s] >> i & 1;
      t |= (u8)(o << s), same &= o ? r[s] : ~r[s];
    }
    cost += f.cost[t] + (same != m && t ? 1 : 0) + (n && t ? 1 : 0);
    g[n++] = {t, same}, rest &= ~same;
  }
  if (n == 2 && g[0].t == (u8)~g[1].t && f.cost[g[0].t] + 1 <= old) return logic(Op::Xor, size, fromTable(g[0].t, v, size), c(g[1].mask, size), false);  // (x & ~m) | (~x & m)
  if (cost > old) return nullptr;
  if (n == 1) return fromTable(g[0].t, v, size);
  if (n == 2)  // alt baytlar bir değerden, üstü başkasından
    for (int i = 0; i < 2; i++)
      for (int z : {1, 2, 4})
        if (z < size && g[i].mask == maskOf(z)) {
          const u8 h = g[1 - i].t;
          N lo = ext(fromTable(g[i].t, v, size), 0, z);
          if (!h) return zx(lo, size);
          if (!f.cost[h] && h != 0xFF) return ins(fromTable(h, v, size), lo, 0);
        }
  N res = nullptr;
  u64 ones = 0;
  for (int i = 0; i < n; i++) {
    if (!g[i].t) continue;
    if (g[i].t == 0xFF) {
      ones |= g[i].mask;
      continue;
    }
    N x = fromTable(g[i].t, v, size);
    x = x->isC() ? c(x->val & g[i].mask, size) : raw(Op::And, size, {x, c(g[i].mask, size)});
    res = !res ? x : res->id < x->id ? raw(Op::Or, size, {res, x}) : raw(Op::Or, size, {x, res});
  }
  return !res ? c(ones, size) : ones ? raw(Op::Or, size, {res, c(ones, size)}) : res;
}

N Graph::logic(Op op, int s, N a, N b, bool deep) {
  const u64 m = maskOf(s);
  if (s > 8) {
    if (op == Op::Not) return a->isC() && s == 16 ? wide(~a->val, ~a->hi, s) : a->is(Op::Not) ? a->k[0] : raw(Op::Not, s, {a});
    if (a == b) return op == Op::Xor ? wide(0, 0, s) : a;
    if (a->isC() && b->isC()) {
      auto f = [&](u64 x, u64 y) { return op == Op::And ? x & y : op == Op::Or ? x | y : x ^ y; };
      return wide(f(a->val, b->val), f(a->hi, b->hi), s);
    }
    for (N x : {a, b})
      if (x->isC() && !x->val && !x->hi) return op == Op::And ? x : x == a ? b : a;
    return raw(op, s, {a, b});
  }
  if (op == Op::Not) {
    if (a->isC()) return c(~a->val, s, -a->sp);
    if (a->is(Op::Not)) return a->k[0];
    if (a->arms) return mapTree(a, [&](N v) { return c(~v->val, s, -v->sp); });
    Bits p;
    if (asBits(a, p)) {
      p.ones = ~p.ones;
      for (int i = 0; i < 64; i++)
        if (p.b[(size_t)i]) p.ones &= ~(1ull << i), p.b[(size_t)i] = lnot(p.b[(size_t)i]);
      if (N r = fromBits(p, s)) return r;
    }
    if (a->is(Op::Add) || (a->is(Op::Mul) && a->k[1]->isC())) {
      Lin l;
      l.c = ~0ull;
      gather(a, ~0ull, l, 0);
      return build(l, s);
    }
    if (a->is(Op::Xor))
      for (int i = 0; i < 2; i++)
        if (N x = flip(a->k[i])) return logic(Op::Xor, s, x, a->k[1 - i], false);
    if (deep && isLogic(a))
      if (N r = table(op, s, a, nullptr)) return r;
    return raw(op, s, {a});
  }
  if (a->isC() && b->isC()) {
    const u64 v = op == Op::And ? a->val & b->val : op == Op::Or ? a->val | b->val : a->val ^ b->val;
    N x = a->sp ? a : b, y = a->sp ? b : a;  // yığın adresi hizalanınca yine yığın adresidir
    return c(v, s, x->sp && !y->sp && (v ^ x->val) < 0x10000 ? x->sp : 0);
  }
  if (a->isC()) std::swap(a, b);
  if (a == b) return op == Op::Xor ? c(0, s) : a;
  const bool bc = b->isC();
  const u64 v = b->val;
  if (bc) {
    if (op == Op::And && !v) return c(0, s);
    if (op == Op::And && v == m) return a;
    if (op == Op::Or && v == m) return c(m, s);
    if (op != Op::And && !v) return a;
    if (op == Op::Xor && v == m) return logic(Op::Not, s, a, nullptr, deep);
    if (op != Op::Xor && !a->stk && !b->sp && !a->arms) {
      const Known k = known(a);
      if (op == Op::And && (k.zero | v) == m) return a;
      if (op == Op::And && !(~k.zero & v)) return c(0, s);
      if (op == Op::And && !(~(k.zero | k.one) & v)) return c(k.one & v, s);
      if (op == Op::Or && !(v & ~k.one)) return a;
    }
  }
  if (a->arms && b->arms && a->arms * b->arms <= 8) return mapTree(a, [&](N x) { return mapTree(b, [&](N y) { return logic(op, s, zx(x, s), zx(y, s)); }); });
  Bits p, q;
  if (asBits(a, p) && asBits(b, q)) {
    Bits o;
    N bit[2] = {c(0, 1), c(1, 1)};
    for (int i = 0; i < s * 8; i++) {
      N x = p.b[(size_t)i], y = q.b[(size_t)i];
      const bool x1 = p.ones >> i & 1, y1 = q.ones >> i & 1;
      if (!x && !y) {
        if (op == Op::And ? x1 && y1 : op == Op::Or ? x1 || y1 : x1 != y1) o.ones |= 1ull << i;
        continue;
      }
      if (!x) x = bit[x1];
      if (!y) y = bit[y1];
      o.b[(size_t)i] = op == Op::And ? land(x, y) : op == Op::Or ? lor(x, y) : lxor(x, y);
    }
    if (N r = fromBits(o, s)) return r;
  }
  if (op == Op::And)  // -(x & 1) & y  ->  x & 1 ? y : 0
    for (int i = 0; i < 2; i++) {
      N x = i ? b : a, z = i ? a : b;
      if (!x->is(Op::Mul) && !x->is(Op::Add) && !x->is(Op::Select)) continue;
      N f = few(x);
      if (!f) continue;
      if (z->isC()) return mapTree(f, [&](N w) { return c(w->val & z->val, s); });
      bool mask = true;
      const std::function<N(N)> put = [&](N w) -> N {
        if (!w->is(Op::Select)) return mask &= w->isC(0) || w->isC(m), w->isC(0) ? w : z;
        N p = put(w->k[1]), q = put(w->k[2]);
        return mask ? sel(w->k[0], p, q) : z;
      };
      if (N r = put(f); mask) return r;
    }
  if (op == Op::And && bc) {
    if (a->is(Op::And) && a->k[1]->isC()) return logic(op, s, a->k[0], c(a->k[1]->val & v, s), deep);
    if (pow2(v) && !a->stk && composed(a)) {  // tek bit bir karşılaştırmanın sonucuysa öyle tutulur
      N x = bitOf(a, std::countr_zero(v));
      std::vector<N> t;
      int left = 40;
      if (batoms(x, t, left) && std::none_of(t.begin(), t.end(), [](N y) { return y->is(Op::Eq) && y->k[0]->is(Op::And) && y->k[1]->isC(0); })) return sel(x, c(v, s), c(0, s));
    }
    if (a->is(Op::ZExt)) return zx(logic(op, a->k[0]->size, a->k[0], c(v, a->k[0]->size), deep), s);
    if (a->is(Op::Shr) && a->k[1]->isC() && v == m >> a->k[1]->val) return a;
    for (int z : {1, 2, 4})
      if (z < s && !(v & ~maskOf(z))) return zx(logic(op, z, ext(a, 0, z), c(v, z), deep), s);
  }
  if (a->is(Op::ZExt) && b->is(Op::ZExt) && a->k[0]->size == b->k[0]->size) return zx(logic(op, a->k[0]->size, a->k[0], b->k[0], deep), s);
  if (a->is(Op::ZExt) && bc && v <= maskOf(a->k[0]->size)) return zx(logic(op, a->k[0]->size, a->k[0], c(v, a->k[0]->size), deep), s);
  if (op != Op::And)  // (x & ~0xFF) | y  ->  x'in alt baytı y
    for (int i = 0; i < 2; i++) {
      N x = i ? b : a, z = i ? a : b;
      if (x->is(Op::And) && x->k[1]->isC() && z->is(Op::ZExt) && x->k[1]->val == (m & ~maskOf(z->k[0]->size))) return ins(x->k[0], z->k[0], 0);
    }
  if (deep && (soft(a) || soft(b) || flip(a) == b))
    if (N r = table(op, s, a, b)) return r;
  if (op == Op::Xor && !bc) {  // ~x ^ y ile x ^ ~y aynı değerdir: tek biçim
    bool odd = false;
    for (N* z : {&a, &b})
      if ((*z)->is(Op::Not)) *z = (*z)->k[0], odd = !odd;
    for (N* z : {&a, &b})
      if (N x = flip(*z); x && (x->weight != (*z)->weight ? x->weight < (*z)->weight : x->id < (*z)->id)) *z = x, odd = !odd;
    if (a->id > b->id) std::swap(a, b);
    if (odd) {
      N& z = flip(a) ? a : b;
      if (N x = flip(z)) z = x;
      else return raw(Op::Not, s, {raw(op, s, {a, b})});
    }
  }
  return a->id > b->id && !bc ? raw(op, s, {b, a}) : raw(op, s, {a, b});
}

N Graph::shift(Op op, int s, N a, N n) {
  const u64 w = (u64)s * 8;
  if (!n->isC()) return a->isC(0) ? a : raw(op, s, {a, n});
  u64 k = n->val;
  if (op == Op::Ror) op = Op::Rol, k = (w - k % w) % w;
  if (op == Op::Rol) k %= w;
  if (!k) return a;
  if (op == Op::Sar) k = std::min(k, w - 1);
  if (k >= w) return s <= 8 ? c(0, s) : wide(0, 0, s);
  if (s > 8) return op == Op::Shr && k % 8 == 0 && s - (int)k / 8 == 8 ? zx(ext(a, (int)k / 8, 8), s) : raw(op, s, {a, c(k, 1)});
  if (a->arms) {
    return mapTree(a, [&](N v) {
      bool ok = true;
      return c(evalBin(op, s, v->val, k, ok), s);
    });
  }
  Bits p;
  if (op != Op::Sar && asBits(a, p)) {
    Bits o;
    for (u64 i = 0; i < w; i++) {
      const i64 to = op == Op::Shr ? (i64)i - (i64)k : (i64)(i + k);
      if (op != Op::Rol && (to < 0 || to >= (i64)w)) continue;
      const u64 t = (u64)to % w;
      if (p.b[i]) o.b[t] = p.b[i];
      else if (p.ones >> i & 1) o.ones |= 1ull << t;
    }
    if (N r = fromBits(o, s)) return r;
  }
  if ((op == Op::Shr || op == Op::Sar) && (a->is(Op::Add) || a->is(Op::Mul)))
    if (N f = few(a)) return shift(op, s, f, c(k, 1));
  if (op == Op::Shr && k == w - 1 && isLogic(a)) return zx(bitOf(a, (int)k), s);
  switch (op) {
    case Op::Shl: return bin(Op::Mul, s, a, c(1ull << k, s));
    case Op::Shr:
      if (a->is(Op::Shr) && a->k[1]->isC()) return shift(op, s, a->k[0], c(a->k[1]->val + k, 1));
      if (a->is(Op::Mul) && a->k[1]->isC(1ull << k)) return logic(Op::And, s, a->k[0], c(maskOf(s) >> k, s));
      if (a->is(Op::ZExt)) return k >= (u64)a->k[0]->size * 8 ? c(0, s) : zx(shift(op, a->k[0]->size, a->k[0], c(k, 1)), s);
      if (k % 8 == 0)
        if (const int z = s - (int)k / 8; z == 1 || z == 2 || z == 4) return zx(ext(a, (int)k / 8, z), s);
      if (a->is(Op::And) && a->k[1]->isC()) return logic(Op::And, s, shift(op, s, a->k[0], c(k, 1)), c(a->k[1]->val >> k, s));
      break;
    case Op::Sar:
      if (a->is(Op::ZExt)) return shift(Op::Shr, s, a, c(k, 1));
      if (a->is(Op::Sar) && a->k[1]->isC()) return shift(op, s, a->k[0], c(std::min(a->k[1]->val + k, w - 1), 1));
      if (a->is(Op::SExt)) return sx(shift(op, a->k[0]->size, a->k[0], c(k, 1)), s);
      break;
    case Op::Rol:
      if (a->is(Op::Rol) && a->k[1]->isC()) return shift(op, s, a->k[0], c((a->k[1]->val + k) % w, 1));
      break;
    default: break;
  }
  return raw(op, s, {a, c(k, 1)});
}

// ---------------------------------------------------------------- parçalar

N Graph::ext(N a, int off, int s) {
  if (off == 0 && s == a->size) return a;
  if (off >= a->size) return wide(0, 0, s);
  auto whole = [](int z) { return pow2((u64)z); };
  if (off + s > a->size) return whole(a->size - off) ? zx(ext(a, off, a->size - off), s) : raw(Op::Extract, s, {a}, (u16)off);
  if (a->isC()) {
    if (off >= 16) return wide(0, 0, s);
    const u64 hi = a->size > 8 ? a->hi : 0;
    if (s > 8) return off ? wide(off == 8 ? hi : 0, 0, s) : wide(a->val, hi, s);
    return c(off >= 8 ? hi >> ((off - 8) * 8) : off ? a->val >> (off * 8) | hi << (64 - off * 8) : a->val, s);
  }
  const u64 key = (u64)a->id << 16 | (u64)off << 8 | (u64)s;
  if (auto it = ext_.find(key); it != ext_.end()) return it->second;
  auto cut = [&]() -> N {
    N x = a->k[0];
    if (a->is(kBits)) {
      Bits p, o;
      asBits(a, p);
      for (int i = 0; i < s * 8; i++) o.b[(size_t)i] = p.b[(size_t)(i + off * 8)];
      o.ones = p.ones >> (off * 8);
      return fromBits(o, s);
    }
    switch (a->op) {
      case Op::Select:
        if (s <= 8) return sel(x, ext(a->k[1], off, s), ext(a->k[2], off, s));
        break;
      case Op::Extract: return ext(x, a->aux + off, s);
      case Op::ZExt:
        if (off >= x->size) return wide(0, 0, s);
        if (off + s <= x->size) return ext(x, off, s);
        if (!off) return zx(x, s);
        if (whole(x->size - off)) return zx(ext(x, off, x->size - off), s);
        break;
      case Op::SExt:
        if (off + s <= x->size) return ext(x, off, s);
        if (!off) return sx(x, s);
        if (off >= x->size && x->size <= 8) return sx(shift(Op::Sar, x->size, x, c((u64)x->size * 8 - 1, 1)), s);
        break;
      case Op::Concat:
        if (off + s <= a->k[1]->size) return ext(a->k[1], off, s);
        if (off >= a->k[1]->size) return ext(x, off - a->k[1]->size, s);
        break;
      case Op::Insert: {
        N v = a->k[1];
        const int o = a->aux;
        if (off + s <= o || off >= o + v->size) return ext(x, off, s);
        if (off >= o && off + s <= o + v->size) return ext(v, off - o, s);
        if (o >= off && o + v->size <= off + s) return ins(ext(x, off, s), v, o - off);
        break;
      }
      case Op::And: case Op::Or: case Op::Xor: return logic(a->op, s, ext(x, off, s), ext(a->k[1], off, s));
      case Op::Not: return logic(Op::Not, s, ext(x, off, s), nullptr);
      case Op::Add:
        if (!off && a->size <= 8) return bin(Op::Add, s, ext(x, 0, s), ext(a->k[1], 0, s));
        break;
      case Op::Mul:
        if (!off && a->size <= 8) return bin(Op::Mul, s, ext(x, 0, s), ext(a->k[1], 0, s));
        break;
      case Op::Shr: case Op::Sar:
        if (a->k[1]->isC() && a->k[1]->val % 8 == 0 && off + s + (int)(a->k[1]->val / 8) <= a->size) return ext(x, off + (int)(a->k[1]->val / 8), s);
        break;
      default: break;
    }
    return raw(Op::Extract, s, {a}, (u16)off);
  };
  N r = cut();
  ext_.emplace(key, r);
  return r;
}
N Graph::zx(N a, int s) {
  if (a->size >= s) return ext(a, 0, s);
  if (a->isC()) return s <= 8 ? c(a->val, s) : wide(a->val, a->size > 8 ? a->hi : 0, s);
  if (a->is(Op::ZExt)) return zx(a->k[0], s);
  if (s <= 8) {
    if (a->arms) return mapTree(a, [&](N v) { return c(v->val, s); });
    Bits p;
    if (asBits(a, p))
      if (N r = fromBits(p, s)) return r;
  }
  return raw(Op::ZExt, s, {a});
}
N Graph::sx(N a, int s) {
  if (a->size >= s) return ext(a, 0, s);
  if (a->isC()) {
    const i64 v = signExt(a->val, a->size);
    return s <= 8 ? c((u64)v, s) : wide((u64)v, a->size > 8 ? a->hi : (u64)(v >> 63), s);
  }
  if (a->is(Op::ZExt)) return zx(a->k[0], s);
  if (a->is(Op::SExt)) return sx(a->k[0], s);
  if (s <= 8 && a->arms) return mapTree(a, [&](N v) { return c((u64)signExt(v->val, a->size), s); });
  const bool positive = a->size <= 8 && a->k[0] && a->n == 2 && a->k[1]->isC() && ((a->is(Op::And) && a->k[1]->val <= maskOf(a->size) >> 1) || (a->is(Op::Shr) && a->k[1]->val));
  return positive ? zx(a, s) : raw(Op::SExt, s, {a});
}
N Graph::ins(N base, N v, int off) {
  const int n = base->size, s = v->size;
  if (s >= n) return ext(v, 0, n);
  if (n <= 8) {
    const u64 hole = ~(maskOf(s) << (off * 8));
    if (base->arms && v->arms && base->arms * v->arms <= 8)
      return mapTree(base, [&](N x) { return mapTree(v, [&](N y) { return c((x->val & hole) | y->val << (off * 8), n); }); });
    Bits p, q;
    if (asBits(base, p) && asBits(v, q)) {
      p.ones = (p.ones & hole) | q.ones << (off * 8);
      for (int i = 0; i < s * 8; i++) p.b[(size_t)(i + off * 8)] = q.b[(size_t)i];
      if (N r = fromBits(p, n)) return r;
    }
  } else if (base->isC() && v->isC() && s <= 8 && off + s <= 16) {
    u64 h[2] = {base->val, base->hi};
    memcpy((u8*)h + off, &v->val, (size_t)s);
    return wide(h[0], h[1], n);
  }
  if (v->is(Op::Extract) && v->aux == off && v->k[0] == base) return base;
  if (base->is(Op::Insert) && base->aux >= off && base->aux + base->k[1]->size <= off + s) return ins(base->k[0], v, off);
  if (!off && base->isC() && !(n <= 8 ? base->val >> (s * 8) : base->hi || (s < 8 && base->val >> (s * 8)))) return zx(v, n);
  if (base->is(Op::ZExt)) {
    N x = base->k[0];
    if (!off && s >= x->size) return zx(v, n);
    if (off + s <= x->size) return zx(ins(x, v, off), n);
  }
  return raw(Op::Insert, n, {base, v}, (u16)off);
}

// ---------------------------------------------------------------- mantıksal değerler

bool Graph::batoms(N n, std::vector<N>& a, int& left) const {
  if (--left < 0) return false;
  if (n->isC()) return true;
  if (n->is(Op::LNot) || n->is(Op::LAnd) || n->is(Op::LOr) || (n->is(Op::Ne) && isB(n->k[0]) && isB(n->k[1]))) {
    for (int i = 0; i < n->n; i++)
      if (!batoms(n->k[i], a, left)) return false;
    return true;
  }
  if (std::find(a.begin(), a.end(), n) != a.end()) return true;
  if (a.size() >= 4) return false;
  a.push_back(n);
  return true;
}
bool Graph::evalB(N n, const std::vector<N>& a, u32 asg) {
  if (n->isC()) return n->val != 0;
  for (size_t i = 0; i < a.size(); i++)
    if (a[i] == n) return asg >> i & 1;
  const bool x = evalB(n->k[0], a, asg);
  if (n->is(Op::LNot)) return !x;
  const bool y = evalB(n->k[1], a, asg);
  return n->is(Op::LAnd) ? x && y : n->is(Op::LOr) ? x || y : x != y;
}
N Graph::bfun(N a, N b, int tt) {
  if (!isB(a)) a = lnot(eq(a, c(0, a->size)));
  if (!isB(b)) b = lnot(eq(b, c(0, b->size)));
  std::vector<N> v;
  int left = 60;
  if (batoms(a, v, left) && (a == b || batoms(b, v, left))) {
    std::sort(v.begin(), v.end(), [](N x, N y) { return x->id < y->id; });
    u32 t = 0;
    for (u32 s = 0; s < (1u << v.size()); s++) t |= (u32)(tt >> (evalB(a, v, s) * 2 + evalB(b, v, s)) & 1) << s;
    return fromBool(t, std::move(v));
  }
  // Çok fazla değişken var: olduğu gibi
  if (a == b) return a->is(Op::LNot) && (tt & 9) == 1 ? a->k[0] : (tt & 9) == 1 ? raw(Op::LNot, 1, {a}) : (tt & 9) == 8 ? a : c(tt & 1, 1);
  for (int i = 0; i < 2; i++) {
    N k = i ? b : a, x = i ? a : b;
    if (!k->isC()) continue;
    const int z = i ? tt >> k->val & 1 : tt >> (k->val * 2) & 1, o = i ? tt >> (2 + k->val) & 1 : tt >> (k->val * 2 + 1) & 1;
    return z == o ? c((u64)z, 1) : o ? x : lnot(x);
  }
  if (a->id > b->id) std::swap(a, b);  // buraya yalnız simetrik işlemler gelir
  return raw(tt == 0b1000 ? Op::LAnd : tt == 0b1110 ? Op::LOr : Op::Ne, 1, {a, b});
}

// Doğruluk tablosundan mantıksal ifade. Aynı çıkarmanın bayrakları bir araya gelince tek karşılaştırmaya iner:
// SF != OF -> a < b,  CF | ZF -> a <= b (işaretsiz) gibi.
N Graph::fromBool(u32 t, std::vector<N> a) {
  auto cut = [](u32 q, size_t i, size_t n, u32 v) {  // i. değişken v iken kalan tablo
    u32 r = 0;
    for (u32 s = 0; s < (1u << (n - 1)); s++) {
      const u32 full = (s & ((1u << i) - 1)) | (s >> i) << (i + 1) | v << i;
      r |= (q >> full & 1) << s;
    }
    return r;
  };
  for (size_t i = 0; i < a.size();) {
    const u32 z = cut(t, i, a.size(), 0), o = cut(t, i, a.size(), 1);
    if (z == o) t = z, a.erase(a.begin() + (ptrdiff_t)i);
    else i++;
  }
  if (a.empty()) return c(t & 1, 1);
  if (a.size() == 1) return (t & 3) == 2 ? a[0] : raw(Op::LNot, 1, {a[0]});
  if (N r = ranges(t, a)) return r;
  if (N r = signs(t, a)) return r;
  for (size_t i = 0; i < a.size(); i++)
    for (size_t j = 0; j < a.size(); j++) {
      if (i == j) continue;
      N p = a[i], q = a[j];
      const bool less = p->is(Op::ULt) || p->is(Op::SLt);
      if (!less) continue;
      const bool sign = p->is(Op::SLt) && p->k[1]->isC(0) && q->is(Op::Cond) && !q->aux && (q->k[0]->aux == (u16)Fl::Sub || q->k[0]->aux == (u16)Fl::Add);
      const bool back = p->op == q->op && p->k[0] == q->k[1] && p->k[1] == q->k[0] && i < j;
      const bool same = q->is(Op::Eq) && eq(p->k[0], p->k[1]) == q;
      if (!sign && !same && !back) continue;
      const size_t hi = std::max(i, j), lo = std::min(i, j);
      auto part = [&](u32 vi, u32 vj) { return cut(cut(t, hi, a.size(), hi == i ? vi : vj), lo, a.size() - 1, lo == i ? vi : vj); };
      std::vector<N> rest = a;
      rest.erase(rest.begin() + (ptrdiff_t)hi), rest.erase(rest.begin() + (ptrdiff_t)lo);
      const u32 f00 = part(0, 0), f01 = part(0, 1), f10 = part(1, 0), f11 = part(1, 1);
      auto ite = [&](N x, u32 yes, u32 no) { return lor(land(x, fromBool(yes, rest)), land(lnot(x), fromBool(no, rest))); };
      if (sign) {
        N x = q->k[0]->k[0], y = q->k[0]->k[1], r = q->k[0]->aux == (u16)Fl::Sub ? sub(x, y) : add(x, y);
        const bool neg = p->k[0] != r;
        if ((neg && logic(Op::Not, r->size, r, nullptr) != p->k[0]) || f00 != f11 || f01 != f10) continue;
        N l = q->k[0]->aux == (u16)Fl::Sub ? slt(x, y) : raw(Op::Cond, 1, {q->k[0]}, 12);
        return neg ? ite(l, f00, f10) : ite(l, f10, f00);
      }
      if (back) {  // p: x < y, q: y < x; ikisi de yanlışsa eşittirler
        N e = eq(p->k[0], p->k[1]);
        if (f10 == f01) return ite(e, f00, f10);
        if (f01 == f00) return ite(p, f10, f00);
        if (f10 == f00) return ite(q, f01, f00);
        continue;
      }
      // p: x < y, q: x == y; ikisi birden doğru olamaz
      if (f10 == f01 && f10 != f00) return ite(lnot(compare(p->op, p->k[1], p->k[0])), f10, f00);
      if (f01 == f00) return ite(p, f10, f00);
      if (f10 == f00) return ite(q, f01, f00);
    }
  const size_t i = a.size() - 1;
  N x = a[i];
  const u32 all = i ? (1u << (1u << i)) - 1 : 1, o = cut(t, i, a.size(), 1), z = cut(t, i, a.size(), 0);
  a.pop_back();
  auto no = [&] { return raw(Op::LNot, 1, {x}); };
  if (!z) return raw(Op::LAnd, 1, {fromBool(o, a), x});
  if (!o) return raw(Op::LAnd, 1, {fromBool(z, a), no()});
  if (o == all) return raw(Op::LOr, 1, {fromBool(z, a), x});
  if (z == all) return raw(Op::LOr, 1, {fromBool(o, a), no()});
  if (o == (~z & all)) return raw(Op::Ne, 1, {fromBool(z, a), x});
  return raw(Op::LOr, 1, {raw(Op::LAnd, 1, {fromBool(o, a), x}), raw(Op::LAnd, 1, {fromBool(z, a), no()})});
}

// İşaret bitleriyle elde kurulmuş karşılaştırma: d = (x - y) < 0, a = x < 0, b = y < 0 iken
//   işaretsiz x < y: a == b ? d : b      işaretli x < y: a == b ? d : a
// Ayrıca r < 0 ile (r + 0x7FF..F) < 0 birlikte r == 0 sınamasıdır.
// x'in, sayı çemberinde [lo, hi) aralığında olması; x'e eklenen sabit en küçük kalacak biçimde yazılır
N Graph::within(N x, u64 lo, u64 hi) {
  const int s = x->size;
  const u64 m = maskOf(s), top = (m >> 1) + 1;
  lo &= m, hi &= m;
  if (((hi - lo) & m) == 1) return eq(x, c(lo, s));
  if (((lo - hi) & m) == 1) return lnot(eq(x, c(hi, s)));
  const u64 k[4] = {0 - lo, 0 - hi, top - lo, top - hi};
  int best = 0;
  auto dist = [&](int i) {
    const i64 v = signExt(k[i], s);
    return v < 0 ? 0 - (u64)v : (u64)v;
  };
  for (int i = 1; i < 4; i++)
    if (dist(i) < dist(best)) best = i;
  N y = add(x, c(k[best], s));
  N q = compare(best < 2 ? Op::ULt : Op::SLt, y, c((best & 1 ? lo : hi) + k[best], s));
  return best & 1 ? lnot(q) : q;
}
// Aynı değerin sabitlerle karşılaştırmaları çemberde aralıklardır. Koşul tek bir aralığa iniyorsa tek karşılaştırma olur:
// elle hesaplanmış işaret ve taşma bayrakları, "a < 6 || a == 6" gibi parçalar
N Graph::ranges(u32 t, const std::vector<N>& a) {
  const size_t n = a.size();
  if (n < 2) return nullptr;
  struct R {
    N x = nullptr;
    u64 lo = 0, hi = 0;
  };
  std::vector<R> r(n);
  for (size_t i = 0; i < n; i++) {
    N q = a[i];
    if (!q->is(Op::ULt) && !q->is(Op::SLt) && !q->is(Op::Eq)) continue;
    N u = q->k[0], v = q->k[1];
    const bool turned = u->isC();
    if (turned) std::swap(u, v);
    if (!v->isC() || v->sp || u->isC() || u->stk || u->size > 8 || isB(u)) continue;
    const u64 m = maskOf(u->size), low = q->is(Op::SLt) ? (m >> 1) + 1 : 0;
    u64 k = 0, lo = low, hi = v->val;
    if (q->is(Op::Eq)) lo = v->val, hi = lo + 1;
    else if (turned) lo = v->val + 1, hi = low;
    if (u->is(Op::Add) && u->k[1]->isC()) k = u->k[1]->val, u = u->k[0];
    if (((lo - hi) & m) != 0) r[i] = {u, (lo - k) & m, (hi - k) & m};
  }
  for (size_t f = 0; f + 1 < n; f++) {
    if (!r[f].x) continue;
    N x = r[f].x;
    const u64 m = maskOf(x->size);
    std::vector<size_t> in, out;
    for (size_t i = 0; i < n; i++) (r[i].x == x ? in : out).push_back(i);
    if (in.size() < 2 || in[0] != f) continue;
    std::vector<u64> p;
    for (size_t i : in) p.push_back(r[i].lo), p.push_back(r[i].hi);
    std::sort(p.begin(), p.end());
    p.erase(std::unique(p.begin(), p.end()), p.end());
    std::vector<u32> val;  // her parçada kalan değişkenlerin tablosu
    for (u64 at : p) {
      u32 full = 0, w = 0;
      for (size_t i : in) full |= (u32)(((at - r[i].lo) & m) < ((r[i].hi - r[i].lo) & m)) << i;
      for (u32 q = 0; q < (1u << out.size()); q++) {
        u32 g = full;
        for (size_t j = 0; j < out.size(); j++) g |= (q >> j & 1) << out[j];
        w |= (t >> g & 1) << q;
      }
      val.push_back(w);
    }
    std::vector<size_t> turn;  // değerin değiştiği yerler
    for (size_t i = 0; i < p.size(); i++)
      if (val[i] != val[i ? i - 1 : p.size() - 1]) turn.push_back(i);
    std::vector<N> rest;
    for (size_t j : out) rest.push_back(a[j]);
    if (turn.empty()) return fromBool(val[0], rest);
    if (turn.size() != 2) continue;
    N q = within(x, p[turn[0]], p[turn[1]]), yes = fromBool(val[turn[0]], rest), no = fromBool(val[turn[1]], rest);
    return lor(land(q, yes), land(lnot(q), no));
  }
  return nullptr;
}

N Graph::signs(u32 t, const std::vector<N>& a) {
  const size_t n = a.size();
  struct Found {  // bulunan karşılaştırmaların en kısası
    Op op = Op::ULt;
    bool le = false;
    N x = nullptr, y = nullptr;
    std::vector<N> rest;
    u32 yes = 0, no = 0;
    u64 weight = ~0ull;
  } best;
  for (size_t turn = 0; turn < n * 2; turn++) {  // önce bütün r == 0 sınamaları
    const size_t i = turn % n;
    N d = a[i];
    if (!d->is(Op::SLt) || !d->k[1]->isC(0) || !d->k[0]->is(Op::Add) || d->k[0]->stk) continue;
    const int s = d->k[0]->size;
    const u64 m = maskOf(s);
    N zero = c(0, s);
    Lin l;
    gather(d->k[0], 1, l, 0);
    struct Pos {
      int at = -1;  // -1: yok, -2: sabit
      bool flip = false;
      bool on(u32 v) const { return ((v != 0) != flip); }
    };
    auto find = [&](N q) {
      Pos p;
      if (q->isC()) return p.at = -2, p.flip = q->val != 0, p;
      if (q->is(Op::LNot)) p.flip = true, q = q->k[0];
      for (size_t j = 0; j < n; j++)
        if (j != i && a[j] == q) p.at = (int)j;
      return p;
    };
    // Tabloyu verilen üç yerin değerine göre daraltır, kalan değişkenler üzerinden yazar
    std::vector<N> rest;
    auto part = [&](std::array<std::pair<int, u32>, 3> fix) {
      u32 r = 0;
      const u32 k = (u32)rest.size();
      for (u32 q = 0; q < (1u << k); q++) {
        u32 full = 0, bit = 0;
        for (size_t j = 0; j < n; j++) {
          bool set = false;
          for (auto& [w, v] : fix)
            if (w == (int)j) full |= v << j, set = true;
          if (!set) full |= (q >> bit++ & 1) << j;
        }
        r |= (t >> full & 1) << q;
      }
      return r;
    };
    auto others = [&](std::initializer_list<int> skip) {
      rest.clear();
      for (size_t j = 0; j < n; j++)
        if (std::find(skip.begin(), skip.end(), (int)j) == skip.end()) rest.push_back(a[j]);
    };
    auto ite = [&](N q, u32 yes, u32 no) { return lor(land(q, fromBool(yes, rest)), land(lnot(q), fromBool(no, rest))); };
    if (turn < n) {
      Lin r = l;
      r.c -= m >> 1;
      N x = build(r, s), sg = slt(x, zero);
      if (const Pos p = find(sg); p.at >= 0) {
        others({(int)i, p.at});
        auto at = [&](u32 neg, u32 v) { return part({{{p.at, neg ^ (u32)p.flip}, {(int)i, v}, {-9, 0}}}); };
        if (at(1, 0) == at(1, 1)) {
          const u32 f1 = at(1, 0), f01 = at(0, 1), f00 = at(0, 0);
          N z = eq(x, zero), in = ite(z, f00, f01);
          return lor(land(sg, fromBool(f1, rest)), land(lnot(sg), in));
        }
      }
      continue;
    }
    // x ya da y, öteki işaret bitlerinden birinin değeridir; kalanı farktan bulunur (le: d = (x - y - 1) < 0, x <= y)
    for (size_t w = 0; w < n * 8; w++) {
      N z = a[w / 8];
      if (w / 8 == i || !z->is(Op::SLt) || !z->k[1]->isC(0) || z->k[0]->size != s || z->k[0]->stk) continue;
      const bool le = w & 1, second = w & 2;
      Lin lz, lo = l;
      gather(z->k[0], w & 4 ? ~0ull : 1, lz, 0);
      if (w & 4) lz.c -= 1;  // ~z
      if (second) lo.c += le, gather(z->k[0], w & 4 ? ~0ull : 1, lo, 0), lo.c -= w & 4 ? 1 : 0;  // x = d + y (+ 1)
      else {  // y = x - d (- 1)
        lo = lz;
        for (auto& q : l.t) {
          bool hit = false;
          for (auto& e : lo.t)
            if (e.first == q.first) e.second -= q.second, hit = true;
          if (!hit) lo.t.push_back({q.first, 0 - q.second});
        }
        lo.c -= l.c + le;
      }
      N Z = build(lz, s), O = build(lo, s), X = second ? O : Z, Y = second ? Z : O;
      const Pos pa = find(slt(X, zero)), pb = find(slt(Y, zero));
      if (pa.at == -1 || pb.at == -1 || (pa.at == -2 && pb.at == -2) || pa.at == pb.at) continue;
      others({(int)i, pa.at, pb.at});
      i64 u[2] = {-1, -1}, g[2] = {-1, -1};
      bool uok = true, gok = true;
      for (u32 v = 0; v < 8; v++) {
        const u32 A = v & 1, B = v >> 1 & 1, D = v >> 2;
        if ((pa.at == -2 && A != (u32)pa.flip) || (pb.at == -2 && B != (u32)pb.flip)) continue;
        const i64 f = part({{{pa.at, A ^ (u32)(pa.at >= 0 && pa.flip)}, {pb.at, B ^ (u32)(pb.at >= 0 && pb.flip)}, {(int)i, D}}});
        const u32 iu = A == B ? D : B, ig = A == B ? D : A;
        uok &= u[iu] < 0 || u[iu] == f, u[iu] = f;
        gok &= g[ig] < 0 || g[ig] == f, g[ig] = f;
      }
      if (!uok && !gok) continue;
      const i64* f = uok ? u : g;
      if (f[0] < 0 || f[1] < 0) continue;
      if (const u64 cost = (u64)X->weight + Y->weight; cost < best.weight) best = {uok ? Op::ULt : Op::SLt, le, X, Y, rest, (u32)f[1], (u32)f[0], cost};
    }
  }
  if (!best.x) return nullptr;
  N r = best.le ? lnot(compare(best.op, best.y, best.x)) : compare(best.op, best.x, best.y);
  return lor(land(r, fromBool(best.yes, best.rest)), land(lnot(r), fromBool(best.no, best.rest)));
}

N Graph::eq(N a, N b) {
  if (a == b) return c(1, 1);
  const int s = a->size;
  if (a->isC() && b->isC()) return c(a->val == b->val && (s <= 8 || a->hi == b->hi), 1);
  if (a->isC()) std::swap(a, b);
  auto plain = [&](N x, N y) { return x->id > y->id && !y->isC() ? raw(Op::Eq, 1, {y, x}) : raw(Op::Eq, 1, {x, y}); };
  if (s > 8) return plain(a, b);
  if (a->arms && b->arms && a->arms * b->arms <= 16) return mapTree(a, [&](N x) { return mapTree(b, [&](N y) { return c(x->val == y->val, 1); }); });
  if (b->isC()) {
    const u64 v = b->val, m = maskOf(s);
    if (!a->stk && !b->sp)
      if (const Known k = known(a); (k.zero & v) || (k.one & ~v)) return c(0, 1);
    Bits p;
    if (asBits(a, p)) {
      N r = c(1, 1);
      for (int i = 0; i < s * 8; i++) {
        const bool want = v >> i & 1;
        N x = p.b[(size_t)i];
        if (!x) {
          if ((p.ones >> i & 1) != want) return c(0, 1);
        } else {
          r = land(r, want ? x : lnot(x));
        }
      }
      return r;
    }
    if (a->is(Op::Add) || a->is(Op::Mul))
      if (N f = few(a)) return mapTree(f, [&](N w) { return c(w->val == v, 1); });
    N x = a->k[0];
    switch (a->op) {
      case Op::ZExt: return v > maskOf(x->size) ? c(0, 1) : eq(x, c(v, x->size));
      case Op::SExt: return ((u64)signExt(v & maskOf(x->size), x->size) & m) != v ? c(0, 1) : eq(x, c(v, x->size));
      case Op::Not: return eq(x, c(~v, s));
      case Op::Xor:
        if (a->k[1]->isC()) return eq(x, c(v ^ a->k[1]->val, s));
        if (!v) return eq(x, a->k[1]);
        break;
      case Op::And:
        if (a->k[1]->isC() && pow2(a->k[1]->val)) {
          if (v && v != a->k[1]->val) return c(0, 1);
          if (v) return lnot(eq(a, c(0, s)));
          if (a->k[1]->val == (m >> 1) + 1) return lnot(slt(x, c(0, s)));
        }
        break;
      default: break;
    }
  }
  auto linear = [](N x) { return x->is(Op::Add) || x->is(Op::Not) || (x->is(Op::Mul) && x->k[1]->isC()); };
  if (linear(a) || linear(b)) {
    Lin l;
    gather(a, 1, l, 0), gather(b, ~0ull, l, 0);
    const u64 m = maskOf(s);
    std::erase_if(l.t, [&](auto& t) { return !(t.second & m); });
    if (l.t.empty()) return c(!(l.c & m), 1);
    std::sort(l.t.begin(), l.t.end(), [](auto& x, auto& y) { return x.first->id < y.first->id; });
    auto unit = [&](u64 k) { return (k & m) == 1 || (k & m) == m; };
    if (l.t.size() == 1 && unit(l.t[0].second)) return eq(l.t[0].first, c((l.t[0].second & m) == 1 ? 0 - l.c : l.c, s));
    if (l.t.size() >= 2 && unit(l.t[0].second)) {  // ilk terim bir yana, kalanı öbür yana
      const bool neg = (l.t[0].second & m) != 1;
      N x = l.t[0].first;
      Lin r;
      r.c = neg ? l.c : 0 - l.c, r.sp = neg ? l.sp : -l.sp;
      for (size_t i = 1; i < l.t.size(); i++) r.t.push_back({l.t[i].first, neg ? l.t[i].second : 0 - l.t[i].second});
      return plain(x, build(r, s));
    }
    return plain(build(l, s), c(0, s));
  }
  if (a->op == b->op && (a->is(Op::ZExt) || a->is(Op::SExt)) && a->k[0]->size == b->k[0]->size) return eq(a->k[0], b->k[0]);
  return plain(a, b);
}

N Graph::compare(Op op, N a, N b) {  // ULt, SLt
  if (a == b) return c(0, 1);
  const int s = a->size;
  if (s > 8) return raw(op, 1, {a, b});
  const u64 m = maskOf(s);
  if (a->isC() && b->isC()) return c(evalCmp(op, s, a->val, b->val), 1);
  if (a->arms && b->arms && a->arms * b->arms <= 16) return mapTree(a, [&](N x) { return mapTree(b, [&](N y) { return c(evalCmp(op, s, x->val, y->val), 1); }); });
  if (!a->stk && !b->stk && (a->isC() || b->isC())) {
    Known x = known(a), y = known(b);
    if (op == Op::SLt) {  // işaret biti ters çevrilince işaretsiz karşılaştırma olur
      const u64 t = (m >> 1) + 1;
      for (Known* k : {&x, &y}) {
        const u64 z = k->zero & t, o = k->one & t;
        k->zero = (k->zero & ~t) | o, k->one = (k->one & ~t) | z;
      }
    }
    if ((~x.zero & m) < y.one) return c(1, 1);
    if (x.one >= (~y.zero & m)) return c(0, 1);
    if (N f = few(b->isC() ? a : b)) return mapTree(f, [&](N w) { return c(b->isC() ? evalCmp(op, s, w->val, b->val) : evalCmp(op, s, a->val, w->val), 1); });
    if (op == Op::SLt && b->isC(0) && (a->is(Op::Add) || (a->is(Op::Mul) && a->k[1]->isC()))) {
      const u64 top = (m >> 1) + 1;
      Lin l;
      gather(a, 1, l, 0);
      auto plus = [&](u64 k) {
        Lin r = l;
        r.c += k;
        return build(r, s);
      };
      // Eksi olmayan x için x + 0x7FF..F'nin işareti: x != 0
      if (N r = plus(0 - (m >> 1)); known(r).zero & top) return lnot(eq(r, b));
      // x ile ~x'in işareti ters: ilk terimin katsayısı artı olan biçim tutulur
      if (const u64 q = l.t.empty() ? 0 : l.t[0].second & m; (q & top) && q != top) return lnot(slt(logic(Op::Not, s, a, nullptr), b));
      // İkisi de eksi olmayan iki değerin farkı
      if (l.t.size() == 2 && !(l.c & m) && !l.sp && (l.t[0].second & m) == 1 && (l.t[1].second & m) == m)
        if (N p = l.t[0].first, q = l.t[1].first; known(p).zero & known(q).zero & top) return ult(p, q);
    }
  }
  if (op == Op::ULt) {
    if (b->isC(0) || (a->isC() && a->val == m)) return c(0, 1);
    if (b->isC(1)) return eq(a, c(0, s));
    if (a->isC(0)) return lnot(eq(b, c(0, s)));
    if (!b->isC() && !b->is(Op::Add) && !b->is(Op::Mul) && !b->is(Op::Not)) {  // ~x < y: x + y taşıyor
      N x = a->is(Op::Not) ? a->k[0] : a->is(Op::Add) && a->k[1]->isC(m) && a->k[0]->is(Op::Mul) && a->k[0]->k[1]->isC(m) ? a->k[0]->k[0] : nullptr;
      if (x && x != b && !x->isC() && !x->is(Op::Add) && !x->is(Op::Mul)) return raw(Op::ULt, 1, {add(x, b), b});
    }
    if (a->is(Op::ZExt) && b->is(Op::ZExt) && a->k[0]->size == b->k[0]->size) return ult(a->k[0], b->k[0]);
    if (a->is(Op::ZExt) && b->isC()) return b->val > maskOf(a->k[0]->size) ? c(1, 1) : ult(a->k[0], c(b->val, a->k[0]->size));
    if (b->is(Op::ZExt) && a->isC()) return a->val >= maskOf(b->k[0]->size) ? c(0, 1) : ult(c(a->val, b->k[0]->size), b->k[0]);
  } else {
    if (a->isC() && a->val == m >> 1) return c(0, 1);
    if (b->isC() && b->val == (m >> 1) + 1) return c(0, 1);
    auto nonneg = [&](N x) { return x->is(Op::ZExt) || (x->isC() && x->val <= m >> 1) || (x->is(Op::And) && x->k[1]->isC() && x->k[1]->val <= m >> 1) || (x->is(Op::Shr) && x->k[1]->isC() && x->k[1]->val); };
    if (nonneg(a) && nonneg(b)) return ult(a, b);
    if (b->isC(0)) {  // işaret biti, bit işleminin içinden okunur: (x & ~7) < 0 ile x < 0 aynı sınamadır
      if (a->is(Op::Not)) return lnot(slt(a->k[0], b));
      if (a->is(Op::And)) return land(slt(a->k[0], b), slt(a->k[1], b));
      if (a->is(Op::Or)) return lor(slt(a->k[0], b), slt(a->k[1], b));
      if (a->is(Op::Xor)) return lxor(slt(a->k[0], b), slt(a->k[1], b));
    }
    if (a->is(Op::SExt) && b->is(Op::SExt) && a->k[0]->size == b->k[0]->size) return slt(a->k[0], b->k[0]);
    auto fits = [&](N k, int z) { return k->isC() && ((u64)signExt(k->val & maskOf(z), z) & m) == k->val; };
    if (a->is(Op::SExt) && fits(b, a->k[0]->size)) return slt(a->k[0], c(b->val, a->k[0]->size));
    if (b->is(Op::SExt) && fits(a, b->k[0]->size)) return slt(c(a->val, b->k[0]->size), b->k[0]);
  }
  return raw(op, 1, {a, b});
}
N Graph::ult(N a, N b) { return compare(Op::ULt, a, b); }
N Graph::slt(N a, N b) { return compare(Op::SLt, a, b); }

// ---------------------------------------------------------------- bayraklar

N Graph::flags(u16 kind, std::span<const N> a) {
  Node n;
  n.op = Op::Flags, n.size = 1, n.aux = kind;
  for (N x : a) n.k[n.n++] = x;
  return intern(n);
}
N Graph::flag(N fl, int cc) {
  auto whole = [&] { return raw(Op::Cond, 1, {fl}, (u16)cc); };
  if (fl->is(Op::Select)) return sel(fl->k[0], flag(fl->k[1], cc), flag(fl->k[2], cc));
  if (!fl->is(Op::Flags)) return whole();
  const auto& k = fl->k;
  auto zero = [&](N x) { return c(0, x->size); };
  auto res = [&](N r) -> N {
    if (cc == 4) return eq(r, zero(r));
    if (cc == 8) return slt(r, zero(r));
    N p = ext(r, 0, 1);
    return intrin("__parity", 1, {&p, 1});
  };
  // Toplamadaki değerin asıl biçimi ~x mi? (a - b, sanal makinede ~(~a + b) diye hesaplanır)
  auto inner = [&](N x) -> N {
    if (x->is(Op::Not)) return x->k[0];
    if (!x->is(Op::Add) && !x->is(Op::Mul)) return nullptr;
    N y = logic(Op::Not, x->size, x, nullptr);
    return y->weight < x->weight ? y : nullptr;
  };
  auto over = [&](Fl f, N a, N b) -> N {  // OF
    if (f == Fl::Add) {
      if (N x = inner(a)) return raw(Op::Cond, 1, {flags((u16)Fl::Sub, std::array{x, b})}, 0);
      if (N x = inner(b)) return raw(Op::Cond, 1, {flags((u16)Fl::Sub, std::array{x, a})}, 0);
    }
    return raw(Op::Cond, 1, {flags((u16)f, std::array{a, b})}, 0);
  };
  auto calc = [&](Fl f, N a, N b) -> N {
    const int s = a->size;
    const u64 top = (maskOf(s) >> 1) + 1;
    if (a->arms && b->arms && a->arms * b->arms <= 16)
      return mapTree(a, [&](N x) {
        return mapTree(b, [&](N y) {
          const u64 r = f == Fl::Sub ? x->val - y->val : x->val + y->val, t = f == Fl::Sub ? x->val ^ y->val : ~(x->val ^ y->val);
          return c((t & (x->val ^ r) & top) != 0, 1);
        });
      });
    return b->isC(0) || (f == Fl::Sub && a == b) ? c(0, 1) : over(f, a, b);
  };
  auto carry = [&](N a, N b) -> N {  // a + b taşıyor mu?
    if (a->isC()) std::swap(a, b);
    if (b->isC()) return b->val ? lnot(ult(a, c(0 - b->val, b->size))) : c(0, 1);
    if (N x = inner(a)) return ult(x, b);
    if (N x = inner(b)) return ult(x, a);
    return ult(add(a, b), b);
  };
  switch (fl->aux) {
    case (u16)Fl::Sub: return cc == 2 ? ult(k[0], k[1]) : cc == 4 ? eq(k[0], k[1]) : cc == 0 ? calc(Fl::Sub, k[0], k[1]) : res(sub(k[0], k[1]));
    case (u16)Fl::Add: return cc == 2 ? carry(k[0], k[1]) : cc == 0 ? calc(Fl::Add, k[0], k[1]) : res(add(k[0], k[1]));
    case (u16)Fl::Logic: return cc == 0 || cc == 2 ? c(0, 1) : res(k[0]);
    case (u16)Fl::Inc: case (u16)Fl::Dec: {
      const bool inc = fl->aux == (u16)Fl::Inc;
      const u64 m = maskOf(k[0]->size);
      if (cc == 2) return whole();
      return cc == 0 ? eq(k[0], c(inc ? m >> 1 : (m >> 1) + 1, k[0]->size)) : res(add(k[0], c(inc ? 1 : m, k[0]->size)));
    }
    case (u16)Fl::Shl: case (u16)Fl::Shr: case (u16)Fl::Sar: {
      if (cc != 0 && cc != 2) return res(k[0]);
      if (!k[2]->isC()) return whole();
      const int w = k[1]->size * 8, n = (int)std::min<u64>(k[2]->val, 200);
      const bool left = fl->aux == (u16)Fl::Shl;
      if (!n || n > w) return fl->aux == (u16)Fl::Sar && n && cc == 2 ? bitOf(k[1], w - 1) : c(0, 1);
      if (cc == 2) return bitOf(k[1], left ? w - n : n - 1);
      if (n > 1 || fl->aux == (u16)Fl::Sar) return c(0, 1);  // birden çok kaydırmada OF tanımsızdır
      return left ? lxor(bitOf(k[1], w - 1), bitOf(k[1], w - 2)) : bitOf(k[1], w - 1);
    }
    case (u16)Fl::MulU: case (u16)Fl::MulS: {
      if (cc != 0 && cc != 2) return c(0, 1);
      if (!k[0]->isC() || !k[1]->isC()) return raw(Op::Cond, 1, {fl}, 2);
      const int s = k[0]->size;
      bool ok = true;
      const u64 lo = evalBin(Op::Mul, s, k[0]->val, k[1]->val, ok), hi = evalBin(fl->aux == (u16)Fl::MulU ? Op::MulHU : Op::MulHS, s, k[0]->val, k[1]->val, ok);
      return c(fl->aux == (u16)Fl::MulU ? hi != 0 : hi != (lo >> (s * 8 - 1) ? maskOf(s) : 0), 1);
    }
    case (u16)Fl::Fcmp: return cc == 0 || cc == 8 ? c(0, 1) : whole();
    case (u16)Fl::Bt: {
      if (cc != 2) return c(0, 1);
      if (k[1]->isC()) return bitOf(k[0], (int)(k[1]->val & (u64)(k[0]->size * 8 - 1)));
      return bitOf(shift(Op::Shr, k[0]->size, k[0], logic(Op::And, 1, ext(k[1], 0, 1), c((u64)k[0]->size * 8 - 1, 1))), 0);
    }
    case (u16)Fl::Zero: return cc == 4 || cc == 2 ? eq(k[0], zero(k[0])) : c(0, 1);
    case (u16)Fl::Adc: case (u16)Fl::Sbb: {
      const bool plus = fl->aux == (u16)Fl::Adc;
      N a = k[0], b = k[1], cy = k[2];
      if (cy->isC(0)) return flag(flags((u16)(plus ? Fl::Add : Fl::Sub), std::array{a, b}), cc);
      N x = zx(cy, a->size), r = plus ? add(add(a, b), x) : sub(sub(a, b), x);
      if (cc == 4 || cc == 8 || cc == 10) return res(r);
      if (cc == 0) return a->isC() && b->isC() && r->isC() ? c((((plus ? ~(a->val ^ b->val) : a->val ^ b->val) & (a->val ^ r->val)) >> (a->size * 8 - 1)) & 1, 1) : whole();
      if (plus) return lor(carry(a, b), land(eq(add(a, b), c(~0ull, a->size)), cy));
      return lor(ult(a, b), land(eq(a, b), cy));
    }
    case kPopf: return bitOf(k[0], cc == 2 ? 0 : cc == 10 ? 2 : cc == 4 ? 6 : cc == 8 ? 7 : 11);
    case kCarry: return cc == 2 ? k[1] : flag(k[0], cc);
    case kMix: return cc == 2 ? k[1] : cc == 0 ? k[2] : flag(k[0], cc);
    default: return whole();
  }
}
N Graph::cond(int cc, N fl) {
  const int b = cc & ~1;
  N r = nullptr;
  if (fl->is(Op::Select)) return sel(fl->k[0], cond(cc, fl->k[1]), cond(cc, fl->k[2]));
  const bool whole = !fl->is(Op::Flags) || fl->aux == (u16)Fl::Fcmp || fl->aux == (u16)Fl::Unknown || fl->aux == (u16)Fl::Fsw;
  if (whole) r = b == 0 || b == 2 || b == 4 || b == 8 || b == 10 ? flag(fl, b) : raw(Op::Cond, 1, {fl}, (u16)b);
  else if (b == 6) r = lor(flag(fl, 2), flag(fl, 4));
  else if (b == 12) r = lxor(flag(fl, 8), flag(fl, 0));
  else if (b == 14) r = lor(flag(fl, 4), lxor(flag(fl, 8), flag(fl, 0)));
  else r = flag(fl, b);
  return cc & 1 ? lnot(r) : r;
}
N Graph::eflags(N fl, int size) {
  if (fl->is(Op::Flags) && fl->aux == kPopf) {  // işlemci ayrılmış bitleri kendi değerleriyle yazar
    N x = fl->k[0]->size >= size ? ext(fl->k[0], 0, size) : zx(fl->k[0], size);
    return logic(Op::Or, size, logic(Op::And, size, x, c(0x8C5, size)), c(0x202, size));
  }
  Bits b;
  b.ones = 0x202;
  b.b[0] = flag(fl, 2), b.b[2] = flag(fl, 10), b.b[6] = flag(fl, 4), b.b[7] = flag(fl, 8), b.b[11] = flag(fl, 0);
  return fromBits(b, size);
}

// ---------------------------------------------------------------- genel girişler

N Graph::un(Op op, int s, N a) {
  switch (op) {
    case Op::Neg: return bin(Op::Sub, s, wide(0, 0, s), a);
    case Op::Not: return logic(Op::Not, s, a, nullptr);
    case Op::LNot: return lnot(a);
    case Op::ZExt: return zx(a, s);
    case Op::SExt: return sx(a, s);
    case Op::Extract: return ext(a, 0, s);
    case Op::Bswap: {
      auto swap = [&](u64 v) {
        u64 r = 0;
        for (int i = 0; i < s; i++) r |= (v >> (i * 8) & 0xFF) << ((s - 1 - i) * 8);
        return r;
      };
      if (a->is(Op::Bswap)) return a->k[0];
      return a->arms ? mapTree(a, [&](N v) { return c(swap(v->val), s); }) : raw(op, s, {a});
    }
    default: return raw(op, s, {a});
  }
}
N Graph::bin(Op op, int s, N a, N b) {
  switch (op) {
    case Op::Add: case Op::Sub: {
      if (s > 8) break;
      const bool plus = op == Op::Add;
      if (a->isC() && b->isC()) return c(plus ? a->val + b->val : a->val - b->val, s, plus ? a->sp + b->sp : a->sp - b->sp);
      if (b->isC(0)) return a;
      if (plus && a->isC(0)) return b;
      if (plus && (a->is(kBits) || b->is(kBits) || a->arms || b->arms) && !a->isC() && !a->stk && !b->stk) {  // aynı yerde biti olmayan bayrak sayıları: birleştirme
        const Known x = known(a), y = known(b);
        if (Bits p, q; !(maskOf(s) & ~(x.zero | y.zero)) && loose(a, p) && loose(b, q)) {
          p.ones |= q.ones;
          for (size_t i = 0; i < 64; i++)
            if (q.b[i]) p.b[i] = q.b[i];
          if (N r = fromBits(p, s)) return r;
        }
      }
      Lin l;
      gather(a, 1, l, 0), gather(b, plus ? 1 : ~0ull, l, 0);
      return build(l, s);
    }
    case Op::Mul:
      if (s > 8) break;
      if (a->isC()) std::swap(a, b);
      if (a->isC()) return c(a->val * b->val, s);
      if (b->isC()) {
        if (b->isC(0)) return b;
        if (b->isC(1)) return a;
        Lin l;
        gather(a, b->val, l, 0);
        return build(l, s);
      }
      return a->id > b->id ? raw(op, s, {b, a}) : raw(op, s, {a, b});
    case Op::And: case Op::Or: case Op::Xor: return logic(op, s, a, b);
    case Op::Shl: case Op::Shr: case Op::Sar: case Op::Rol: case Op::Ror: return shift(op, s, a, b);
    case Op::Eq: return eq(a, b);
    case Op::Ne: return lnot(eq(a, b));
    case Op::ULt: return ult(a, b);
    case Op::ULe: return lnot(ult(b, a));
    case Op::SLt: return slt(a, b);
    case Op::SLe: return lnot(slt(b, a));
    case Op::LAnd: return land(a, b);
    case Op::LOr: return lor(a, b);
    case Op::Concat: {
      const int z = b->size;
      if (a->isC() && b->isC() && z <= 8) return s <= 8 ? c(a->val << (z * 8) | b->val, s) : wide(b->val, a->val, s);
      if (a->isC(0)) return zx(b, s);
      if (a->is(Op::Extract) && b->is(Op::Extract) && a->k[0] == b->k[0] && a->aux == b->aux + z) return ext(a->k[0], b->aux, s);
      if (b->is(Op::Extract) && !b->aux && b->k[0]->size == s && a == ext(b->k[0], z, a->size)) return b->k[0];
      if (s <= 8 && a->arms && b->arms && a->arms * b->arms <= 8) return mapTree(a, [&](N x) { return mapTree(b, [&](N y) { return c(x->val << (z * 8) | y->val, s); }); });
      break;
    }
    case Op::UDiv: case Op::UMod: case Op::SDiv: case Op::SMod: {
      const bool sg = op == Op::SDiv || op == Op::SMod;
      if (s <= 8) break;
      // 128 bitlik bölme, işlenenler 64 bite sığıyorsa
      auto low = [&](N x) -> N {
        if (x->isC()) return sg ? (x->hi == (u64)((i64)x->val >> 63) ? c(x->val, 8) : nullptr) : x->hi ? nullptr : c(x->val, 8);
        if (x->is(sg ? Op::SExt : Op::ZExt) && x->k[0]->size <= 8) return sg ? sx(x->k[0], 8) : zx(x->k[0], 8);
        return nullptr;
      };
      N x = low(a), y = low(b);
      if (x && y) return sg ? sx(bin(op, 8, x, y), s) : zx(bin(op, 8, x, y), s);
      return raw(op, s, {a, b});
    }
    default: break;
  }
  if (s <= 8 && a->isC() && b->isC() && op >= Op::MulHU && op <= Op::SMod) {
    bool ok = true;
    if (const u64 v = evalBin(op, s, a->val, b->val, ok); ok) return c(v, s);
  }
  return raw(op, s, {a, b});
}

N Graph::intrin(const char* name, int size, std::span<const N> k) {
  auto is = [&](const char* s) { return !strcmp(name, s); };
  if (!k.empty() && k[0]->size <= 8 && k[0]->arms && k.size() == 1) {
    const N a = k[0];
    const int w = a->size * 8;
    std::function<u64(u64)> f;
    if (is("__parity")) f = [](u64 v) { return (u64)!(std::popcount(v & 0xFF) & 1); };
    else if (is("__bsf32") || is("__bsf64")) f = [](u64 v) { return v ? (u64)std::countr_zero(v) : 0; };
    else if (is("__bsr32") || is("__bsr64")) f = [](u64 v) { return v ? 63 - (u64)std::countl_zero(v) : 0; };
    else if (is("_tzcnt_u32") || is("_tzcnt_u64")) f = [w](u64 v) { return v ? (u64)std::countr_zero(v) : (u64)w; };
    else if (is("__lzcnt") || is("__lzcnt64")) f = [w](u64 v) { return v ? (u64)std::countl_zero(v) - (64 - (u64)w) : (u64)w; };
    else if (is("__popcnt") || is("__popcnt64")) f = [](u64 v) { return (u64)std::popcount(v); };
    if (f) return mapTree(a, [&](N v) { return c(f(v->val), size); });
  }
  if (k.size() == 3 && k[0]->isC() && k[1]->isC() && k[2]->isC()) {
    const u64 n = k[2]->val & 63;
    if (is("__shiftleft128")) return c(__shiftleft128(k[0]->val, k[1]->val, (u8)n), size);
    if (is("__shiftright128")) return c(__shiftright128(k[0]->val, k[1]->val, (u8)n), size);
  }
  if (k.size() == 2 && k[0]->isC() && k[1]->isC() && !strncmp(name, "_mm_crc32_u", 11)) {
    u32 r = (u32)k[0]->val;
    for (int i = 0; i < k[1]->size; i++) {
      r ^= (u8)(k[1]->val >> (i * 8));
      for (int j = 0; j < 8; j++) r = r >> 1 ^ (r & 1 ? 0x82F63B78u : 0);
    }
    return c(r, size);
  }
  Node n;
  n.op = Op::Intrin, n.size = (u8)size, n.name = str(name);
  for (N x : k)
    if (n.n < 5) n.k[n.n++] = x;
  return intern(n);
}

N Graph::load(N a, int size) {
  if (a->isC() || (a->arms && a->arms <= 64)) {
    bool ok = true;
    N r = mapTree(a, [&](N v) {
      u64 o[2]{};
      ok = ok && size <= 16 && !v->sp && rom && rom(v->val, size, o);
      return wide(o[0], o[1], size);
    });
    if (ok) return r;
  }
  return raw(Op::Load, size, {a});
}

N Graph::remake(N n, std::span<const N> k) {
  if (n->is(kBits)) {
    Bits b;
    b.ones = n->val;
    for (int i = 0; i < n->n; i++) b.b[n->hi >> (i * 6) & 63] = k[(size_t)i];
    return fromBits(b, n->size);
  }
  switch (n->op) {
    case Op::Const: case Op::Var: case Op::Undef: return n;
    case Op::Extract: return ext(k[0], n->aux, n->size);
    case Op::Insert: return ins(k[0], k[1], n->aux);
    case Op::Select: return sel(k[0], k[1], k[2]);
    case Op::Flags: return flags(n->aux, k);
    case Op::Cond: return cond(n->aux, k[0]);
    case Op::Intrin: return intrin(n->name, n->size, k);
    case Op::Load: return load(k[0], n->size);
    default: break;
  }
  if (n->n == 1) return un(n->op, n->size, k[0]);
  if (n->n == 2) return bin(n->op, n->size, k[0], k[1]);
  return n;
}
N Graph::subst(N n, N from, N to, std::unordered_map<N, N>& memo) {
  if (n == from) return to;
  if (!n->n || n->id < from->id) return n;  // from'dan önce kurulmuş düğüm onu içeremez
  if (auto it = memo.find(n); it != memo.end()) return it->second;
  N k[6];
  bool ch = false;
  for (int i = 0; i < n->n; i++) k[i] = subst(n->k[i], from, to, memo), ch |= k[i] != n->k[i];
  N r = ch ? remake(n, {k, (size_t)n->n}) : n;
  memo.emplace(n, r);
  return r;
}

}  // namespace nester::sym
