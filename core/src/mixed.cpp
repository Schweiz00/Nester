// Karışık matematik: (x ^ y) + 2 * (x & y) gibi, toplama ile bit işlemlerinin bilerek dolaştırıldığı ifadeleri kısaltır (x + y).
//
// Her değer tek bir kesin biçime açılır: sabit + yaprak kümelerinin "ve"lerinin bit bit ağırlıkları + bunların çarpımları.
//   x ^ y = x + y - 2 (x & y),   x | y = x + y - (x & y),   ~x = -x - 1,   x & 0xFF = x'in yalnız ilk sekiz biti
// Aynı değeri veren iki ifadenin biçimi de aynıdır; en kısa yazılış biçimden yeniden kurulur. Kısalmıyorsa ifadeye dokunulmaz,
// kısalan her ifade eskisiyle rastgele değerlerde karşılaştırılır.
#include <array>
#include <bit>
#include <deque>
#include <map>
#include <optional>

#include "ir.h"

namespace nester::ir {
namespace {
using Set = u32;  // yaprak kümesi
using Weights = std::array<u64, 64>;
constexpr size_t kMaxVars = 6, kMaxAtoms = 30;
constexpr int kMaxSteps = 1500;
constexpr u64 kCol[6] = {0xAAAAAAAAAAAAAAAA, 0xCCCCCCCCCCCCCCCC, 0xF0F0F0F0F0F0F0F0, 0xFF00FF00FF00FF00, 0xFFFF0000FFFF0000, 0xFFFFFFFF00000000};

// Toplama, çarpma ve bit işlemlerinden kurulu ağacın düğümü mü (değilse yapraktır)
bool inner(E e) {
  if (e->size > 8 || !e->n || e->k[0]->size > 8) return false;
  switch (e->op) {
    case Op::Neg: case Op::Not: case Op::Add: case Op::Sub: case Op::Mul: case Op::And: case Op::Or: case Op::Xor: case Op::ZExt: case Op::SExt: case Op::Extract: case Op::Bswap: case Op::Concat: case Op::Insert: return true;
    case Op::Shl: case Op::Shr: case Op::Sar: case Op::Rol: case Op::Ror: return e->k[1]->isC();
    default: return false;
  }
}
// Yazılışın uzunluğu: işlem sayısı gibi
float costOf(E e) {
  if (e->isC()) return e->val < 10 || (0 - e->val & maskOf(e->size)) < 10 ? 0.1f : 0.3f;
  float s = 0;
  for (u32 i = 0; i < e->n; i++) s += costOf(e->k[i]);
  switch (e->op) {
    case Op::Var: case Op::Undef: case Op::Stack: return 0;
    case Op::Neg: case Op::Not: case Op::LNot: return s + 0.6f;
    case Op::ZExt: case Op::SExt: case Op::Extract: return s + 0.3f;
    case Op::Load: return 0.2f;  // okunan yerin adresi iki yazılışta da aynıdır
    case Op::Mul:
      if (e->k[1]->isC()) {  // * 262145 okunmaz: (x << 18) ^ x öyle kalsın
        const u64 k = e->k[1]->val, m = std::min(k, 0 - k & maskOf(e->size));
        return s + (m <= 100 || !(m & (m - 1)) ? 1.f : 3.2f);
      }
      return s + 1;
    default: return s + 1;
  }
}

// En çok dört değişkenli bit fonksiyonlarının en ucuz kuruluşu. Tablonun i. biti: değişkenler i'nin bitleri iken sonuç
class Shapes {
 public:
  struct Way {
    Op op = Op::Undef;  // Undef: değişkenin kendisi ya da sabit
    u16 l = 0, r = 0;
  };
  explicit Shapes(int n) : full_((1u << (1 << n)) - 1), cost_(full_ + 1, 99.f), way_(full_ + 1) {
    std::vector<u8> level(full_ + 1, 99);
    std::vector<std::vector<u16>> at(8);
    auto put = [&](u32 t, int k, Way w) {
      if (level[t] <= k) return;
      level[t] = (u8)k, way_[t] = w, at[(size_t)k].push_back((u16)t);
    };
    // Tersler bedava sayılarak işlem sayısına göre genişler; tersin bedeli sonra eklenir
    for (u32 t : {0u, full_}) put(t, 0, {});
    for (int i = 0; i < n; i++) put((u32)kCol[i] & full_, 0, {}), put(~(u32)kCol[i] & full_, 0, {Op::Not, (u16)((u32)kCol[i] & full_), 0});
    for (int k = 1; k < 8; k++)
      for (int i = 0; 2 * i <= k - 1; i++)
        for (size_t p = 0; p < at[(size_t)i].size(); p++)
          for (u16 b : at[(size_t)(k - 1 - i)]) {
            const u32 a = at[(size_t)i][p];
            put(a & b, k, {Op::And, (u16)a, b}), put(a | b, k, {Op::Or, (u16)a, b}), put(a ^ b, k, {Op::Xor, (u16)a, b});
          }
    for (auto& v : at)
      for (u16 t : v) {
        const Way& w = way_[t];
        cost_[t] = w.op == Op::Undef ? 0 : w.op == Op::Not ? 0.6f : cost_[w.l] + cost_[w.r] + 1;
      }
    for (auto& v : at)  // ~a & ~b yerine ~(a | b)
      for (u16 t : v)
        if (const u32 o = ~(u32)t & full_; cost_[o] + 0.6f < cost_[t]) cost_[t] = cost_[o] + 0.6f, way_[t] = {Op::Not, (u16)o, 0};
    for (int a = 0; a < n; a++)  // seçim her zaman (s & a) | (~s & b) yazılır, b ^ (s & (a ^ b)) değil
      for (int b = 0; b < n; b++)
        for (int s = 0; s < n; s++) {
          if (a == b || a == s || b == s) continue;
          const u32 x = (u32)(kCol[s] & kCol[a]) & full_, y = (u32)(~kCol[s] & kCol[b]) & full_;
          way_[x | y] = {Op::Or, (u16)x, (u16)y}, cost_[x | y] = cost_[x] + cost_[y] + 1;
        }
  }
  float cost(u32 t) const { return cost_[t & full_]; }
  const Way& way(u32 t) const { return way_[t & full_]; }
  u32 full() const { return full_; }

 private:
  u32 full_;
  std::vector<float> cost_;
  std::vector<Way> way_;
};
const Shapes& shapes(size_t n) {
  static const Shapes three(3);
  if (n <= 3) return three;
  static const Shapes four(4);
  return four;
}

struct Form {
  int size = 0;
  u64 c = 0;
  std::map<Set, Weights> lin;             // kümedeki yaprakların "ve"si: i. bitinin toplama kattığı
  std::map<std::vector<Set>, u64> high;  // kümelerin çarpımları
  bool operator==(const Form&) const = default;
};
// Her biti yaprakların tek bir bitine bağlı değer
struct Bits {
  std::vector<int> v;  // yapraklar (en çok altı)
  std::array<i8, 64> src;
  Weights t;  // çıkan bitin doğruluk tablosu; src < 0 ise 0 ya da ~0
  Bits() { src.fill(-1), t.fill(0); }
};
struct Text {
  E e = nullptr;
  float cost = 1e9f;
  explicit operator bool() const { return e != nullptr; }
};

class Solver {
 public:
  // solo: yalnız bu ifadenin okuduğu değişkenler; kalırlarsa tanımları da kalır, onun için bedava sayılmazlar
  Solver(Func& fn, bool open, std::unordered_set<int> solo = {}) : f(fn), open_(open), solo_(std::move(solo)) {}

  Text solve(E e) {
    const int r = of(e);
    if (bad_) return {};
    Text t = show(r);
    return bad_ ? Text{} : t;
  }
  bool bad() const { return bad_; }
  int steps() const { return steps_; }
  // a == b hiç olamaz mı (0), her zaman mı (1), bilinmiyor mu (-1)
  int equal(E a, E b) {
    Form q = at(of(a)).q;
    if (bad_) return -1;
    add(q, at(of(b)).q, ~0ull);
    if (bad_) return -1;
    if (q.lin.empty() && q.high.empty()) return q.c == 0;
    if (q.high.empty()) return -1;
    std::vector<int> v = atomsOf(q);
    for (int k = 1; k <= 4 && (int)v.size() * k <= 12; k++) {
      bool zero = false;
      for (u32 s = 0; s < 1u << ((int)v.size() * k) && !zero; s++) zero = !(low(q, v, k, s) & ((1ull << k) - 1));
      if (!zero) return 0;
    }
    return -1;
  }
  // Değişkenin tanımı yerine konabilir mi: bellek okumayan tamsayı hesabı
  static E opened(const Func& f, int id) {
    const Var& v = f.vars[(size_t)id];
    if (v.phi >= 0 || !v.def || v.def->dead || v.def->k != Stmt::Set || v.def->dst != id || !inner(v.def->e) || v.def->e->size != v.size) return nullptr;
    if (!pure(v.def->e) || countNodes(v.def->e, 80) >= 80) return nullptr;
    bool step = false;  // döngü sayacının artışı (i = i + 1) açılmaz: eski değeri döngüden sonra da yaşatırdı
    walk(v.def->e, [&](E x) {
      if (!x->is(Op::Var) || step) return;
      const Var& w = f.vars[(size_t)x->var];
      if (w.phi < 0 || w.block < 0 || (size_t)w.phi >= f.bl[(size_t)w.block].phi.size()) return;
      const Phi& p = f.bl[(size_t)w.block].phi[(size_t)w.phi];
      step = p.dst == x->var && std::find(p.args.begin(), p.args.end(), id) != p.args.end();
    });
    return step ? nullptr : v.def->e;
  }

 private:
  struct Atom {
    E e = nullptr;
    int size = 0, form = -1;    // form: bit işlemine giren aritmetik sonuç ya da tanımı açılmış değişken
    int left = -1, right = -1;  // toplamına açılamayan çarpımın çarpanları
    u64 known = 0, value = 0;  // değeri hep aynı olan alt bitler: x * (x - 1) çifttir
  };
  struct Entry {
    Form q;
    std::optional<Bits> bits;
    bool tried = false, busy = false, done = false;
    Text best;
  };
  Func& f;
  bool open_, bad_ = false;
  std::unordered_set<int> solo_;
  float price(E e) const {
    float r = costOf(e);
    if (!solo_.empty())
      walk(e, [&](E x) {
        if (x->is(Op::Var) && solo_.count(x->var)) r += 0.3f;
      });
    return r;
  }
  int steps_ = 0;
  std::vector<Atom> atoms_;
  std::deque<Entry> all_;
  std::map<std::string, int> index_;
  std::unordered_map<E, int> seen_;
  Entry& at(int id) { return all_[(size_t)id]; }

  // ---------------------------------------------------------------- biçimler
  static void add(Form& a, const Form& b, u64 k) {
    const u64 m = maskOf(a.size);
    a.c = (a.c + b.c * k) & m;
    for (auto& [s, w] : b.lin) {
      Weights& d = a.lin[s];
      u64 any = 0;
      for (size_t i = 0; i < 64; i++) any |= d[i] = (d[i] + w[i] * k) & m;
      if (!any) a.lin.erase(s);
    }
    for (auto& [s, w] : b.high) {
      u64& d = a.high[s];
      if (!(d = (d + w * k) & m)) a.high.erase(s);
    }
  }
  static Form cut(const Form& q, int size) {
    Form r;
    r.size = size;
    add(r, q, 1);
    return r;
  }
  int width(Set s) const {
    int w = 64;
    for (; s; s &= s - 1) w = std::min(w, atoms_[(size_t)std::countr_zero(s)].size * 8);
    return w;
  }
  // Ağırlıklar tek bir çarpandan mı geliyor: k * (kümenin "ve"si)
  bool plain(Set s, const Weights& w, int size, u64& k) const {
    const u64 m = maskOf(size);
    k = w[0];
    for (int i = 1, n = width(s); i < n; i++)
      if (w[(size_t)i] != ((k << i) & m)) return false;
    return true;
  }
  void single(Form& q, const std::vector<Set>& s, u64 k) {
    if (s.empty()) q.c = (q.c + k) & maskOf(q.size);
    else if (s.size() == 1) {
      Form t;
      t.size = q.size;
      Weights& w = t.lin[s[0]] = {};
      for (int i = 0, n = width(s[0]); i < n; i++) w[(size_t)i] = 1ull << i;
      add(q, t, k);
    } else {
      u64& d = q.high[s];
      if (!(d = (d + k) & maskOf(q.size))) q.high.erase(s);
    }
  }
  using Poly = std::vector<std::pair<std::vector<Set>, u64>>;
  bool poly(const Form& q, Poly& p) const {
    if (q.c) p.push_back({{}, q.c});
    for (auto& [s, w] : q.lin) {
      u64 k;
      if (!plain(s, w, q.size, k)) return false;
      p.push_back({{s}, k});
    }
    for (auto& x : q.high) p.push_back(x);
    return true;
  }
  std::optional<Form> mul(const Form& a, const Form& b) {
    Poly x, y;
    if (!poly(a, x) || !poly(b, y) || x.size() * y.size() > 120) return std::nullopt;
    Form r;
    r.size = a.size;
    for (auto& [s, k] : x)
      for (auto& [t, l] : y) {
        std::vector<Set> z = s;
        z.insert(z.end(), t.begin(), t.end());
        if (z.size() > 4) return std::nullopt;
        std::sort(z.begin(), z.end());
        single(r, z, k * l);
      }
    return r;
  }
  // Kendi biçimi olan yaprak tek başınaysa yerine biçimi konur; başka yapraklarla "ve"lenmişse yaprak kalır
  bool replace(Form& q) {
    for (auto& [s, w] : q.lin) {
      if (!std::has_single_bit(s)) continue;
      const Atom& a = atoms_[(size_t)std::countr_zero(s)];
      u64 k;
      if (a.form < 0 || a.size < q.size || !plain(s, w, q.size, k)) continue;
      const Form t = cut(at(a.form).q, q.size);
      Form r = q;
      r.lin.erase(s), add(r, t, k), q = std::move(r);
      return true;
    }
    for (auto& [s, k] : q.high)
      for (size_t i = 0; i < s.size(); i++) {
        if (!std::has_single_bit(s[i])) continue;
        const Atom& a = atoms_[(size_t)std::countr_zero(s[i])];
        if (a.form < 0 || a.size < q.size) continue;
        std::vector<Set> rest = s;
        rest.erase(rest.begin() + (ptrdiff_t)i);
        Form x;
        x.size = q.size;
        single(x, rest, k);
        const auto z = mul(x, cut(at(a.form).q, q.size));
        if (!z) continue;
        Form r = q;
        r.high.erase(s), add(r, *z, 1), q = std::move(r);
        return true;
      }
    return false;
  }
  // Açılamayan iki çarpım: p * (p + r + s) + r * s = (p + r) * (p + s)
  bool regroup(Form& q) {
    std::vector<std::pair<int, u64>> v;
    for (auto& [s, w] : q.lin) {
      if (!std::has_single_bit(s)) continue;
      const int i = std::countr_zero(s);
      if (u64 k; atoms_[(size_t)i].left >= 0 && atoms_[(size_t)i].size == q.size && plain(s, w, q.size, k)) v.push_back({i, k});
    }
    for (auto& [i, k] : v)
      for (auto& [j, l] : v) {
        if (i == j || k != l) continue;
        for (int turn = 0; turn < 2; turn++) {
          const Atom &a = atoms_[(size_t)i], &b = atoms_[(size_t)j];
          const Form p = at(turn ? a.right : a.left).q, o = at(turn ? a.left : a.right).q, r = at(b.left).q, s = at(b.right).q;
          Form rest = o, x = p, y = p;
          add(rest, p, ~0ull), add(rest, r, ~0ull), add(rest, s, ~0ull);
          if (rest.c || !rest.lin.empty() || !rest.high.empty()) continue;
          add(x, r, 1), add(y, s, 1);
          auto z = mul(x, y);
          if (!z) {
            const int m = product(put(x), put(y), q.size);
            if (bad_) return false;
            z.emplace(), z->size = q.size;
            single(*z, {1u << m}, 1);
          }
          q.lin.erase(1u << i), q.lin.erase(1u << j);
          add(q, *z, k);
          return true;
        }
      }
    return false;
  }
  // Çarpanları bilinen, açılamayan çarpım: kendi başına bir yaprak
  int product(int x, int y, int size, E e = nullptr) {
    for (size_t i = 0; i < atoms_.size(); i++)
      if (const Atom& a = atoms_[i]; a.left >= 0 && a.size == size && ((a.left == x && a.right == y) || (a.left == y && a.right == x))) return (int)i;
    Atom a{e, size};
    a.left = x, a.right = y;
    return newAtom(a);
  }
  int put(Form q) {
    for (int g = 0; g < 40 && !bad_ && (replace(q) || regroup(q));) g++;
    std::string key;
    auto w = [&](const void* p, size_t n) { key.append((const char*)p, n); };
    w(&q.size, 4), w(&q.c, 8);
    for (auto& [s, x] : q.lin) w(&s, 4), w(x.data(), sizeof x);
    for (auto& [s, x] : q.high) w("*", 1), w(s.data(), s.size() * 4), w(&x, 8);
    const auto [it, fresh] = index_.try_emplace(std::move(key), (int)all_.size());
    if (fresh) all_.emplace_back().q = std::move(q);
    return it->second;
  }
  int constant(u64 v, int size) {
    Form q;
    q.size = size, q.c = v & maskOf(size);
    return put(std::move(q));
  }
  std::vector<int> atomsOf(const Form& q) const {
    Set all = 0;
    for (auto& x : q.lin) all |= x.first;
    for (auto& x : q.high)
      for (Set s : x.first) all |= s;
    std::vector<int> v;
    for (; all; all &= all - 1) v.push_back(std::countr_zero(all));
    return v;
  }
  // Yaprakların yalnız alt k biti s'den verilirken biçimin değeri (alt k biti doğrudur: elde aşağı inmez)
  u64 low(const Form& q, const std::vector<int>& v, int k, u32 s) const {
    auto of = [&](Set z) {
      u64 r = ~0ull;
      for (size_t i = 0; i < v.size(); i++)
        if (z >> v[i] & 1) r &= s >> ((int)i * k) & ((1u << k) - 1);
      return r;
    };
    u64 r = q.c;
    for (auto& [z, w] : q.lin)
      for (u64 x = of(z); x; x &= x - 1) r += w[(size_t)std::countr_zero(x)];
    for (auto& [z, w] : q.high) {
      u64 x = w;
      for (Set y : z) x *= of(y);
      r += x;
    }
    return r;
  }

  int newAtom(Atom a) {
    if (atoms_.size() >= kMaxAtoms) return bad_ = true, 0;
    if (a.form >= 0) {  // çarpımların alt bitleri: bütün küçük değerler denenir
      const Form& q = at(a.form).q;
      const std::vector<int> v = atomsOf(q);
      bool ring = !q.high.empty() && v.size() <= 3;
      for (auto& [s, w] : q.lin)
        if (u64 k; ring) ring = plain(s, w, q.size, k);
      if (ring) {
        u64 one = 7, zero = 7;
        for (u32 s = 0; s < 1u << (v.size() * 3); s++) {
          const u64 x = low(q, v, 3, s);
          one &= x, zero &= ~x;
        }
        a.known = one | zero, a.value = one;
      }
    }
    atoms_.push_back(a);
    return (int)atoms_.size() - 1;
  }
  int leaf(E e) {
    for (size_t i = 0; i < atoms_.size(); i++)
      if (atoms_[i].form < 0 && atoms_[i].e && atoms_[i].size == e->size && sameExpr(atoms_[i].e, e)) return (int)i;
    return newAtom({e, e->size});
  }
  Bits alone(int atom, int size, bool inv) const {
    const Atom& a = atoms_[(size_t)atom];
    Bits b;
    b.v = {atom};
    for (int i = 0; i < size * 8; i++) {
      if (i < a.size * 8 && !(a.known >> i & 1)) b.src[(size_t)i] = (i8)i, b.t[(size_t)i] = inv ? ~kCol[0] : kCol[0];
      else b.t[(size_t)i] = (i < a.size * 8 && a.value >> i & 1) != inv ? ~0ull : 0;
    }
    return b;
  }
  // Bit işlemine giren değer: bitlerine ayrılamıyorsa bütün hâliyle bir yaprak olur
  Bits need(int id) {
    if (const Bits* b = bitsOf(id)) return *b;
    return whole(id);
  }
  Bits whole(int id) {
    const Form& q = at(id).q;
    for (size_t i = 0; i < atoms_.size(); i++)
      if (atoms_[i].form == id) return alone((int)i, q.size, false);
    Form n;
    n.size = q.size, n.c = ~0ull;
    add(n, q, ~0ull);
    const int other = put(std::move(n));  // tersi zaten yapraksa o
    for (size_t i = 0; i < atoms_.size(); i++)
      if (atoms_[i].form == other) return alone((int)i, at(id).q.size, true);
    for (size_t w = 0; w < all_.size(); w++) {  // aynı hesabın daha geniş olanı görüldüyse onun alt parçası
      const Form& big = all_[w].q;
      if (big.size > at(id).q.size && (big.lin.size() || big.high.size()) && !bitsOf((int)w) && cut(all_[w].q, at(id).q.size) == at(id).q) {
        for (size_t i = 0; i < atoms_.size(); i++)
          if (atoms_[i].form == (int)w) return alone((int)i, at(id).q.size, false);
        return alone(newAtom({nullptr, all_[w].q.size, (int)w}), at(id).q.size, false);
      }
    }
    for (size_t i = 0; i < atoms_.size(); i++) {  // darı yaprak olmuşsa o yaprak genişler: alt bitleri aynıdır
      Atom& a = atoms_[i];
      if (a.form < 0 || a.size >= at(id).q.size || !(cut(at(id).q, a.size) == at(a.form).q)) continue;
      a.e = nullptr, a.size = at(id).q.size, a.form = id;
      return alone((int)i, a.size, false);
    }
    return alone(newAtom({nullptr, at(id).q.size, id}), at(id).q.size, false);
  }

  static u64 pick(const std::vector<int>& from, const std::vector<int>& to, u64 t) {  // tabloyu yeni değişken sırasına taşır
    if (!t || !~t) return t;
    u64 r = 0;
    for (u32 s = 0; s < 64; s++) {
      u32 o = 0;
      for (size_t i = 0; i < from.size(); i++)
        for (size_t j = 0; j < to.size(); j++)
          if (from[i] == to[j]) o |= (s >> j & 1) << i;
      r |= (t >> o & 1) << s;
    }
    return r;
  }
  static bool uses(u64 t, size_t i) { return ((t >> (1u << i) ^ t) & ~kCol[i]) != 0; }

  int fromBits(Bits b, int size) {
    for (size_t i = 0; i < b.v.size();) {  // artık gerekmeyen yapraklar
      bool any = false;
      for (int j = 0; j < size * 8; j++) any |= uses(b.t[(size_t)j], i);
      if (any) {
        i++;
        continue;
      }
      std::vector<int> v = b.v;
      v.erase(v.begin() + (ptrdiff_t)i);
      for (int j = 0; j < size * 8; j++) b.t[(size_t)j] = pick(b.v, v, b.t[(size_t)j]);
      b.v = std::move(v);
    }
    for (int j = 0; j < 64; j++)
      if (j >= size * 8 || !b.t[(size_t)j] || !~b.t[(size_t)j]) b.src[(size_t)j] = -1, b.t[(size_t)j] = j < size * 8 && b.t[(size_t)j] ? ~0ull : 0;
    Form q;
    q.size = size;
    const u64 m = maskOf(size);
    const u32 rows = 1u << b.v.size();
    std::vector<u64> g(rows);
    for (int j = 0; j < size * 8; j++) {
      const u64 t = b.t[(size_t)j];
      if (t & 1) q.c |= 1ull << j;
      if (b.src[(size_t)j] < 0) continue;
      for (u32 s = 0; s < rows; s++) g[s] = ((t >> s & 1) - (t & 1)) << j;
      for (size_t i = 0; i < b.v.size(); i++)
        for (u32 s = 0; s < rows; s++)
          if (s >> i & 1) g[s] -= g[s ^ 1u << i];
      for (u32 s = 1; s < rows; s++) {
        if (!(g[s] & m)) continue;
        Set z = 0;
        for (size_t i = 0; i < b.v.size(); i++)
          if (s >> i & 1) z |= 1u << b.v[i];
        u64& d = q.lin.try_emplace(z, Weights{}).first->second[(size_t)b.src[(size_t)j]];
        d = (d + g[s]) & m;
      }
    }
    std::erase_if(q.lin, [](auto& x) { return std::all_of(x.second.begin(), x.second.end(), [](u64 w) { return !w; }); });
    const int id = put(std::move(q));
    Entry& e = at(id);
    if (!e.tried) e.tried = true, e.bits = std::move(b);
    return id;
  }
  std::optional<Bits> split(const Form& q) const {
    if (!q.high.empty()) return std::nullopt;
    Bits b;
    b.v = atomsOf(q);
    if (b.v.size() > kMaxVars) return std::nullopt;
    const int n = q.size * 8;
    const u64 m = maskOf(q.size);
    const u32 rows = 1u << b.v.size();
    std::array<bool, 64> driven{};
    std::vector<std::pair<u32, const Weights*>> sets;
    for (auto& [s, w] : q.lin) {
      u32 z = 0;
      for (size_t i = 0; i < b.v.size(); i++) z |= (s >> b.v[i] & 1) << i;
      sets.push_back({z, &w});
    }
    for (size_t i = 0; i < 64; i++) {
      u32 left = 0;
      for (auto& [z, w] : sets)
        if ((*w)[i]) left |= z;
      u64 value = 0, on = 0;
      auto gather = [&](u32 group) {  // bu yaprakların i. bitinin sürdüğü değer: hep aynı olmalı
        value = on = 0;
        for (u32 s = 1; s < rows; s++) {
          u64 g = 0;
          for (auto& [z, w] : sets)
            if (z & group && (s & z) == z) g += (*w)[i];
          if (!(g &= m)) continue;
          if (value && value != g) return false;
          value = g, on |= 1ull << s;
        }
        return true;
      };
      const bool together = gather(left);
      while (left) {  // hepsi tek biti sürmüyorsa: birbirine bağlı yapraklar bir arada, ötekiler başka bir biti sürer (yüksek:alçak)
        u32 group = together ? left : left & (0 - left);
        for (u32 old = 0; old != group;) {
          old = group;
          for (auto& [z, w] : sets)
            if ((*w)[i] && z & group) group |= z;
        }
        left &= ~group;
        if (!together && !gather(group)) return std::nullopt;
        if (!value) continue;
        for (u32 s = rows; s < 64; s++) on |= (on >> (s & (rows - 1)) & 1) << s;
        // +2^j: 0'dan 1'e çıkan j. bit; -2^j: 1'den 0'a inen. Başlangıç değeri tersini söylüyorsa j'den yukarısı işaret bitidir
        const u64 neg = (0 - value) & m;
        const bool up = std::has_single_bit(value);
        if (!up && !std::has_single_bit(neg)) return std::nullopt;
        const int j = std::countr_zero(value);
        const bool first = q.c >> j & 1;
        const int top = j == n - 1 || first != up ? j + 1 : n;
        for (int k = j; k < top; k++) {
          if (driven[(size_t)k] || (q.c >> k & 1) != (u64)first) return std::nullopt;
          driven[(size_t)k] = true, b.src[(size_t)k] = (i8)i, b.t[(size_t)k] = first ? ~on : on;
        }
      }
    }
    for (int j = 0; j < n; j++)
      if (!driven[(size_t)j]) b.t[(size_t)j] = q.c >> j & 1 ? ~0ull : 0;
    return b;
  }
  const Bits* bitsOf(int id) {
    Entry& e = at(id);
    if (!e.tried) {
      e.tried = true;
      e.bits = split(e.q);
      if (!e.bits && e.q.high.empty())
        if (const Form r = contract(e.q); !(r == e.q)) e.bits = split(r);
    }
    return e.bits ? &*e.bits : nullptr;
  }
  // replace()'in tersi: başka yapraklarla "ve"lenmiş yaprağın biçimi toplamda da duruyorsa yaprağın kendisi yazılır
  Form contract(const Form& q) const {
    Form r = q;
    Set mixed = 0;
    for (auto& [s, w] : q.lin)
      if (u64 k; !std::has_single_bit(s) || !plain(s, w, q.size, k)) mixed |= s;
    for (; mixed; mixed &= mixed - 1) {
      const int i = std::countr_zero(mixed);
      if (atoms_[(size_t)i].form >= 0) fold(r, i, true);
    }
    return r;
  }
  bool fold(Form& r, int atom, bool force) const {
    const Atom& a = atoms_[(size_t)atom];
    if (a.size < r.size) return false;
    const Form t = cut(all_[(size_t)a.form].q, r.size);
    const u64 m = maskOf(r.size);
    std::vector<u64> ks;  // her ortak terim bir çarpan önerir
    auto offer = [&](u64 have, u64 own) {
      if (!(own & 1)) return;
      u64 inv = own;  // tek sayının tersi (2^64'e göre)
      for (int k = 0; k < 6; k++) inv *= 2 - own * inv;
      const u64 k = (have * inv) & m;
      if (k && std::find(ks.begin(), ks.end(), k) == ks.end()) ks.push_back(k);
    };
    for (auto& [s, w] : t.lin)
      if (const auto it = r.lin.find(s); it != r.lin.end())
        if (u64 own, have; plain(s, w, r.size, own) && plain(s, it->second, r.size, have)) offer(have, own);
    for (auto& [s, w] : t.high)
      if (const auto it = r.high.find(s); it != r.high.end()) offer(it->second, w);
    std::optional<Form> best;
    size_t least = 0;
    for (u64 k : ks) {  // en az yaprak, sonra en az terim bırakan
      Form z = r;
      add(z, t, 0 - k);
      if (!force && z.lin.size() + z.high.size() + 1 >= r.lin.size() + r.high.size()) continue;
      Form one;
      one.size = r.size;
      Weights& w = one.lin[1u << atom] = {};
      for (int i = 0; i < a.size * 8; i++) w[(size_t)i] = 1ull << i;
      add(z, one, k);
      const size_t n = atomsOf(z).size() * 100 + z.lin.size() + z.high.size();
      if (!best || n < least) best = std::move(z), least = n;
    }
    if (!best) return false;
    r = std::move(*best);
    return true;
  }

  // Toplamın en alt biti eldesizdir: tek çarpanlı terimlerin en alt bitlerinin xor'u
  std::optional<Bits> lowest(int id, bool deep = true) const {
    const Form& q = all_[(size_t)id].q;
    Bits b;
    b.v = atomsOf(q);
    if (b.v.size() > kMaxVars) return std::nullopt;
    int src = -1;
    std::vector<Set> odd;
    for (auto& [s, w] : q.lin)
      for (size_t i = 0; i < 64; i++)
        if (w[i] & 1) {
          if (src >= 0 && src != (int)i) return std::nullopt;
          src = (int)i, odd.push_back(s);
        }
    for (auto& [s, w] : q.high)
      if (w & 1) {
        if (src > 0) return std::nullopt;
        Set all = 0;
        for (Set x : s) all |= x;
        src = 0, odd.push_back(all);
      }
    u64 t = q.c & 1 ? ~0ull : 0;
    for (Set s : odd) {
      u64 all = ~0ull;
      for (size_t i = 0; i < b.v.size(); i++)
        if (s >> b.v[i] & 1) all &= kCol[i];
      t ^= all;
    }
    if (src == 0)  // bilinen alt bitler yerine konur
      for (size_t i = 0; i < b.v.size(); i++)
        if (const Atom& a = atoms_[(size_t)b.v[i]]; a.known & 1) {
          const u64 on = (t & kCol[i]) | (t & kCol[i]) >> (1u << i), off = (t & ~kCol[i]) | (t & ~kCol[i]) << (1u << i);
          t = a.value & 1 ? on : off;
        }
    b.src[0] = (i8)src, b.t[0] = t;
    if (src < 0) return b.t[0] = t ? ~0ull : 0, b;
    if (src == 0 && deep)  // en alt biti aynı (ya da tersi) olan bir yaprak zaten varsa o: -x ile x gibi
      for (size_t i = 0; i < atoms_.size(); i++) {
        const Atom& a = atoms_[i];
        if (a.form < 0 || a.form == id || a.known & 1) continue;
        const auto z = lowest(a.form, false);
        if (!z || z->src[0] != 0) continue;
        std::vector<int> v = b.v;
        for (int x : z->v)
          if (std::find(v.begin(), v.end(), x) == v.end()) v.push_back(x);
        if (v.size() > kMaxVars) continue;
        const u64 p = pick(b.v, v, t), q1 = pick(z->v, v, z->t[0]);
        if (p != q1 && p != ~q1) continue;
        b.v = {(int)i}, b.t[0] = p == q1 ? kCol[0] : ~kCol[0];
        break;
      }
    return b;
  }

  // ---------------------------------------------------------------- ifadeden biçime
  int logic(Op op, int x, int y) {
    const int size = at(x).q.size;
    if (op == Op::And)
      for (int i = 0; i < 2; i++) {
        const Form& k = at(i ? x : y).q;
        const int o = i ? y : x;
        if (!k.lin.empty() || !k.high.empty() || !k.c || bitsOf(o)) continue;
        const u64 c = k.c;
        int n = 1;  // maskenin boyu: üstü hesaba katılmaz, o boyda bitlerine ayrılıyor olabilir
        while (n < size && c >> (n * 8)) n *= 2;
        if (n < size)
          if (const Bits* b = bitsOf(put(cut(at(o).q, n)))) {
            Bits r;
            r.v = b->v;
            for (size_t j = 0; j < (size_t)n * 8; j++)
              if (c >> j & 1) r.src[j] = b->src[j], r.t[j] = b->t[j];
            return bad_ ? 0 : fromBits(std::move(r), size);
          }
        if (c == 1)
          if (auto b = lowest(o)) return fromBits(std::move(*b), size);
      }
    Bits a = need(x), b = need(y);
    std::vector<int> v;
    auto join = [&] {
      v = a.v;
      for (int i : b.v)
        if (std::find(v.begin(), v.end(), i) == v.end()) v.push_back(i);
      if (v.size() > kMaxVars) return false;
      for (size_t j = 0; j < (size_t)size * 8; j++)
        if (a.src[j] >= 0 && b.src[j] >= 0 && a.src[j] != b.src[j]) return false;
      return true;
    };
    if (!join()) {  // bitler farklı yerlerden geliyor (kaydırma) ya da yaprak çok: biri bütün sayılır
      auto shifted = [&](const Bits& z) {
        for (size_t j = 0; j < (size_t)size * 8; j++)
          if (z.src[j] >= 0 && z.src[j] != (i8)j) return true;
        return false;
      };
      const Bits a0 = a, b0 = b;
      const bool first = shifted(a) != shifted(b) ? shifted(a) : a.v.size() > b.v.size();
      (first ? a : b) = whole(first ? x : y);
      if (!join()) {
        a = a0, b = b0, (first ? b : a) = whole(first ? y : x);
        if (!join()) a = whole(x), b = whole(y), join();
      }
      if (bad_) return 0;
    }
    Bits r;
    for (size_t j = 0; j < (size_t)size * 8; j++) {
      const u64 p = pick(a.v, v, a.t[j]), q = pick(b.v, v, b.t[j]);
      r.t[j] = op == Op::And ? p & q : op == Op::Or ? p | q : p ^ q;
      r.src[j] = a.src[j] >= 0 ? a.src[j] : b.src[j];
    }
    r.v = std::move(v);
    return fromBits(std::move(r), size);
  }
  // Bitleri taşır: from(j) çıkan j. bitin eski yeri, -1 ise 0
  template <class Fn>
  int move(int x, int size, Fn from) {
    const Bits b = need(x);
    Bits r;
    r.v = b.v;
    for (int j = 0; j < size * 8; j++)
      if (const int i = from(j); i >= 0) r.src[(size_t)j] = b.src[(size_t)i], r.t[(size_t)j] = b.t[(size_t)i];
    return bad_ ? 0 : fromBits(std::move(r), size);
  }
  int of(E e) {
    if (bad_ || ++steps_ > kMaxSteps) return bad_ = true, constant(0, 8);
    if (const auto it = seen_.find(e); it != seen_.end()) return it->second;
    const int r = calc(e);
    if (bad_) return r;
    if (const float c = price(e); c < at(r).best.cost) at(r).best = {e, c};
    return seen_[e] = r;
  }
  int calc(E e) {
    const int s = e->size, w = s * 8;
    if (!s || s > 8) return bad_ = true, constant(0, 8);
    if (e->isC()) return constant(e->val, s);
    if (open_ && e->is(Op::Var))
      if (E d = opened(f, e->var)) {
        const int r = of(d);
        if (!bad_ && at(r).q.lin.size() + at(r).q.high.size() > 1 && std::none_of(atoms_.begin(), atoms_.end(), [&](auto& a) { return a.form == r; })) newAtom({e, s, r});
        return r;
      }
    if (!inner(e)) {
      const int a = leaf(e);
      return bad_ ? constant(0, 8) : fromBits(alone(a, s, false), s);
    }
    const int x = of(e->k[0]), z = e->k[0]->size * 8;
    if (bad_) return x;
    const u64 n = e->n > 1 && e->k[1]->isC() ? e->k[1]->val : 0;
    Form q;
    q.size = s;
    switch (e->op) {
      case Op::Neg: add(q, at(x).q, ~0ull); return put(std::move(q));
      case Op::Not: add(q, at(x).q, ~0ull), q.c = (q.c - 1) & maskOf(s); return put(std::move(q));
      case Op::Add: case Op::Sub: {
        const int y = of(e->k[1]);
        if (bad_) return y;
        add(q, at(x).q, 1), add(q, at(y).q, e->is(Op::Add) ? 1 : ~0ull);
        return put(std::move(q));
      }
      case Op::Mul: {
        const int y = of(e->k[1]);
        if (bad_) return y;
        if (auto r = mul(at(x).q, at(y).q)) return put(std::move(*r));
        for (int i = 0; i < 2; i++)
          if (const Form& k = at(i ? x : y).q; k.lin.empty() && k.high.empty()) return add(q, at(i ? y : x).q, k.c), put(std::move(q));
        const int a = product(x, y, s, e);
        return bad_ ? 0 : fromBits(alone(a, s, false), s);
      }
      case Op::Shl:
        if (n < (u64)w) add(q, at(x).q, 1ull << n);
        return put(std::move(q));
      case Op::And: case Op::Or: case Op::Xor: {
        const int y = of(e->k[1]);
        return bad_ ? y : logic(e->op, x, y);
      }
      case Op::Extract: {
        const int o = e->aux * 8;
        if (!o && !bitsOf(x)) return put(cut(at(x).q, s));
        return move(x, s, [&](int j) { return j + o < z ? j + o : -1; });
      }
      case Op::ZExt: return move(x, s, [&](int j) { return j < z ? j : -1; });
      case Op::SExt: return move(x, s, [&](int j) { return std::min(j, z - 1); });
      case Op::Shr: return move(x, s, [&](int j) { return (u64)j + n < (u64)w ? j + (int)n : -1; });
      case Op::Sar: return move(x, s, [&](int j) { return (int)std::min<u64>((u64)j + n, (u64)w - 1); });
      case Op::Rol: return move(x, s, [&](int j) { return (j + w - (int)(n % (u64)w)) % w; });
      case Op::Ror: return move(x, s, [&](int j) { return (j + (int)(n % (u64)w)) % w; });
      case Op::Bswap: return move(x, s, [&](int j) { return w - 8 - j / 8 * 8 + j % 8; });
      case Op::Concat: {
        const int y = of(e->k[1]), o = e->k[1]->size * 8;
        if (bad_) return y;
        const int hi = move(x, s, [&](int j) { return j < z ? j : -1; }), lo = move(y, s, [&](int j) { return j < o ? j : -1; });
        if (bad_) return 0;
        add(q, at(lo).q, 1), add(q, at(hi).q, 1ull << o);
        return put(std::move(q));
      }
      default: {  // Insert
        const int y = of(e->k[1]), o = e->aux * 8, m = e->k[1]->size * 8;
        if (bad_) return y;
        const int base = move(x, s, [&](int j) { return j < o || j >= o + m ? j : -1; }), v = move(y, s, [&](int j) { return j < m ? j : -1; });
        if (bad_) return 0;
        add(q, at(base).q, 1), add(q, at(v).q, 1ull << o);
        return put(std::move(q));
      }
    }
  }

  // ---------------------------------------------------------------- biçimden ifadeye
  struct Term {
    Text x;
    u64 k = 1;
  };
  Text take(E e, float extra = 0) const { return {e, e ? price(e) + extra : 1e9f}; }
  // Yaprak, istenen boyda
  Text leafText(int i, int size) {
    const Atom a = atoms_[(size_t)i];
    Text t = a.form >= 0 ? show(a.form) : take(a.e);
    if (a.left >= 0) {
      const Text x = show(a.left), y = show(a.right);
      if (x && y)
        if (const float c = x.cost + y.cost + 1; !t || c < t.cost) t = take(f.bin(Op::Mul, a.size, f.clone(x.e), f.clone(y.e)));
    }
    if (!t) return {};
    E e = f.clone(t.e);
    return take(f.zx(e, size));
  }
  // Doğruluk tablosu: v'deki yaprakların bit işlemi
  Text logicText(u64 t, const std::vector<int>& v, int size) {
    const size_t n = v.size();
    if (!t || !~t) return take(f.c(t, size));
    for (size_t i = 0; i < n; i++)
      if (!uses(t, i)) {
        std::vector<int> z = v;
        z.erase(z.begin() + (ptrdiff_t)i);
        return logicText(pick(v, z, t), z, size);
      }
    if (n > 4) {  // tek tek ayrılabilen yaprak: x ^ G, x & G, x | G, ~x & G, ~x | G
      for (size_t i = 0; i < n; i++) {
        std::vector<int> z = v;
        z.erase(z.begin() + (ptrdiff_t)i);
        const u64 lo = t & ~kCol[i], hi = (t & kCol[i]) >> (1u << i), all = ~kCol[i], l = lo | lo << (1u << i), h = hi | hi << (1u << i);
        Op op = Op::Undef;
        u64 g = 0;
        bool inv = false;
        if (lo == (~hi & all)) op = Op::Xor, g = l;
        else if (!lo) op = Op::And, g = h;
        else if (hi == all) op = Op::Or, g = l;
        else if (!hi) op = Op::And, g = l, inv = true;
        else if (lo == all) op = Op::Or, g = h, inv = true;
        else continue;
        Text a = leafText(v[i], size), b = logicText(pick(v, z, g), z, size);
        if (!a || !b) return {};
        return take(f.bin(op, size, inv ? f.un(Op::Not, size, a.e) : a.e, b.e));
      }
      return {};
    }
    const Shapes& s = shapes(n);
    const std::function<E(u32)> make = [&](u32 q) -> E {
      q &= s.full();
      if (!q || q == s.full()) return f.c(q ? ~0ull : 0, size);
      const Shapes::Way& w = s.way(q);
      if (w.op == Op::Not) {
        E a = make(w.l);
        return a ? f.un(Op::Not, size, a) : nullptr;
      }
      if (w.op == Op::Undef) {
        for (size_t i = 0; i < n; i++)
          if (((u32)kCol[i] & s.full()) == q) return leafText(v[i], size).e;
        return nullptr;
      }
      E a = make(w.l), b = make(w.r);
      return a && b ? f.bin(w.op, size, a, b) : nullptr;
    };
    return take(make((u32)t));
  }
  float logicCost(u64 t, size_t n) const { return n <= 4 ? shapes(n).cost((u32)t) : 9; }

  // Bit bit verilen değer: tablolar maskelere ayrılır
  Text bitsText(const Bits& b, int size) {
    const int n = size * 8;
    // Sola kaymış değer: önce maske sonra kaydırma, (x & ~15) * 2 gibi; dizi adımı görünür kalır
    if (int up = 0; [&] {
          for (int j = 0; j < n; j++)
            if (b.src[(size_t)j] >= 0) {
              const int d = j - b.src[(size_t)j];
              if (d <= 0 || (up && d != up)) return false;
              up = d;
            }
          return up > 0;
        }()) {
      Bits z;
      z.v = b.v;
      u64 low = 0;
      for (int j = 0; j < n; j++) {
        const int o = std::min(j + up, n - 1);  // yukarı taşan bitler serbest: en üstteki kuralı izler
        if (j < up && b.t[(size_t)j]) low |= 1ull << j;
        z.src[(size_t)j] = b.src[(size_t)o] < 0 ? -1 : (i8)j, z.t[(size_t)j] = b.t[(size_t)o];
      }
      for (int j = 0; j < n; j++)  // yaprağın boyunu aşan bit yoktur
        if (z.src[(size_t)j] >= 0 && j + up >= n && std::none_of(b.v.begin(), b.v.end(), [&](int i) { return atoms_[(size_t)i].size * 8 > j; })) z.src[(size_t)j] = -1, z.t[(size_t)j] = z.t[(size_t)j] & 1 ? ~0ull : 0;
      const Text t = bitsText(z, size);
      if (!t) return {};
      E e = f.bin(Op::Mul, size, t.e, f.c(1ull << up, size));
      return take(low ? f.bin(Op::Or, size, e, f.c(low, size)) : e);
    }
    std::map<u64, u64> by;  // tablo -> çıkan bitler
    u64 ones = 0;
    int shift = 99, last = 0, most = 1;
    for (int j = 0; j < n; j++)
      if (b.src[(size_t)j] >= 0) {
        const int d = j - b.src[(size_t)j];
        if (shift != 99 && shift != d) return {};
        shift = d;
      }
    for (int i : b.v) most = std::max(most, atoms_[(size_t)i].size);
    // Bir yaprağın o biti belliyse (boyunu aşan ya da çarpımda hep 0 olan bit) tablonun yalnız o değere uyan satırları önemlidir
    auto care = [&](int bit) {
      u64 r = ~0ull;
      for (size_t i = 0; i < b.v.size(); i++) {
        const Atom& a = atoms_[(size_t)b.v[i]];
        if (bit >= a.size * 8) r &= ~kCol[i];
        else if (a.known >> bit & 1) r &= a.value >> bit & 1 ? kCol[i] : ~kCol[i];
      }
      return r;
    };
    auto fit = [&](int j, u64 rows) {  // eldeki tablolardan uyanı
      for (auto& [t, m] : by)
        if (!((t ^ b.t[(size_t)j]) & rows)) return m |= 1ull << j, true;
      return false;
    };
    for (bool sure : {true, false})  // önce bütün satırları önemli olanlar
      for (int j = 0; j < n; j++) {
        const int k = shift == 99 ? -1 : j - shift;
        const u64 rows = k >= 0 && k < most * 8 ? care(k) : 0;
        if (sure ? b.src[(size_t)j] < 0 || ~rows : b.src[(size_t)j] >= 0 && !~rows) continue;
        if (rows && fit(j, rows)) last = std::max(last, k);
        else if (b.src[(size_t)j] >= 0) by[b.t[(size_t)j]] |= 1ull << j, last = std::max(last, k);
        else if (b.t[(size_t)j]) ones |= 1ull << j;
      }
    if (by.empty()) return take(f.c(ones, size));
    if (by.size() > 3) return {};
    const u64 own = by.begin()->second;
    if (by.size() > 1 || std::popcount(own) != std::min(n, most * 8 + shift) - std::max(shift, 0))  // maske kalıyorsa olduğu gibi: 0x57 değil 0x55
      for (auto& [t, mask] : by)
        for (int j = 0; j < n; j++)
          if (b.src[(size_t)j] < 0 && !b.t[(size_t)j]) mask &= ~(1ull << j);
    // Hesabın boyu: bütün bitleri görecek kadar
    int wide = 1;
    while (wide * 8 <= last) wide *= 2;
    if (!shift) wide = std::max(wide, size);
    if (most < wide) {
      bool above = false;  // yaprakların bittiği yerden yukarısı bir mi (~x): o zaman bütün boyda hesaplanır
      for (int j = std::max(0, most * 8 + shift); j < n && !above; j++) above = ones >> j & 1 && by.size() == 1 && by.begin()->first & 1;
      if (!above || shift) wide = most;  // yaprakların hepsi bu boydan küçük: o boyda hesaplanır, üstü sıfırdır
      else
        for (int j = most * 8; j < n; j++)
          if (ones >> j & 1) ones &= ~(1ull << j), by.begin()->second |= 1ull << j;
    }
    auto place = [&](E e) {  // hesap boyundan çıkan yere
      if (shift < 0) e = f.bin(Op::Shr, wide, e, f.c((u64)-shift, 1));
      e = f.zx(e, size);
      return shift > 0 ? f.bin(Op::Shl, size, e, f.c((u64)shift, 1)) : e;
    };
    u64 cover = 0;  // hesabın dokunduğu çıkan bitler
    for (int j = 0; j < n; j++)
      if (j - shift >= 0 && j - shift < wide * 8) cover |= 1ull << j;
    auto masked = [&](E e, u64 have, u64 want) { return have == want ? e : f.bin(Op::And, size, e, f.c(want, size)); };
    const auto [t0, m0] = *by.begin();
    Text a = logicText(t0, b.v, wide);
    if (!a) return {};
    if (by.size() == 2 && by.count(~t0)) {  // bir bölümü ters: sabitle xor
      const u64 m1 = by.at(~t0);
      const bool swap = std::popcount(m1) > std::popcount(m0) || (std::popcount(m1) == std::popcount(m0) && logicCost(~t0, b.v.size()) < logicCost(t0, b.v.size()));
      if (swap) a = logicText(~t0, b.v, wide);
      if (!a) return {};
      const u64 turn = swap ? m0 : m1, rest = cover & ~(m0 | m1), fix = rest & ones;
      E e = place(a.e);
      if (rest & ~ones) e = masked(e, cover, m0 | m1), e = f.bin(Op::Xor, size, e, f.c(turn | fix, size));
      else {
        e = f.bin(Op::Xor, size, e, f.c(turn, size));
        if (rest) e = f.bin(Op::Or, size, e, f.c(rest, size));
      }
      if (ones & ~cover) e = f.bin(Op::Or, size, e, f.c(ones & ~cover, size));
      return take(e);
    }
    if (by.size() == 1) {
      const u64 rest = cover & ~m0;
      E e = place(a.e);
      if (rest && !(rest & ~ones)) return take(f.bin(Op::Or, size, e, f.c(ones, size)));
      e = masked(e, cover, m0);
      if (ones) e = f.bin(Op::Or, size, e, f.c(ones, size));
      return take(e);
    }
    E e = nullptr;
    for (auto& [t, m] : by) {
      Text x = logicText(t, b.v, wide);
      if (!x) return {};
      E y = masked(place(x.e), cover, m);
      e = e ? f.bin(Op::Or, size, e, y) : y;
    }
    if (ones) e = f.bin(Op::Or, size, e, f.c(ones, size));
    return take(e);
  }

  // Terimlerin toplamı
  Text sum(std::vector<Term> t, u64 c, int size) {
    const u64 m = maskOf(size);
    auto sg = [&](u64 k) { return signExt(k & m, size); };
    c &= m;
    for (auto& x : t)
      if (!x.x) return {};
    // k * F + k = -k * ~F: sabit kaybolur
    if (c)
      for (auto& x : t)
        if (((x.k ^ c) & m) == 0 && (sg(c) == -1 || (sg(c) == 1 && t.size() > 1))) {
          x.x = take(x.x.e->is(Op::Not) ? x.x.e->k[0] : f.un(Op::Not, size, x.x.e)), x.k = 0 - x.k, c = 0;
          break;
        }
    // Ortak çarpan dışarı alınır: 2x + 2y = 2 (x + y)
    u64 common = 1;
    if (t.size() > 1) {
      const u64 a = (u64)std::abs(sg(t[0].k));
      if (a > 1 && std::all_of(t.begin(), t.end(), [&](auto& x) { return (u64)std::abs(sg(x.k)) == a; }) && sg(c) % (i64)a == 0) {
        common = a, c = (u64)(sg(c) / (i64)a) & m;
        for (auto& x : t) x.k = sg(x.k) < 0 ? ~0ull : 1;
      }
    }
    E e = nullptr;
    auto times = [&](const Term& x, u64 k) {
      if (k == 1) return x.x.e;
      if (k > 100 && std::popcount(k) == 2) {  // iki bitli çarpan: x * 0x400001 yerine (x << 22) + x
        auto up = [&](int n) { return n ? f.bin(Op::Shl, size, f.clone(x.x.e), f.c((u64)n, 1)) : f.clone(x.x.e); };
        E y = f.bin(Op::Add, size, up(63 - std::countl_zero(k)), up(std::countr_zero(k)));
        if (costOf(y) < x.x.cost + 3.2f) return y;
      }
      return f.bin(Op::Mul, size, x.x.e, f.c(k, size));
    };
    for (auto& x : t)
      if (sg(x.k) > 0) {
        E y = times(x, x.k & m);
        e = e ? f.bin(Op::Add, size, e, y) : y;
      }
    if (!e && c) e = f.c(c, size), c = 0;
    for (auto& x : t)
      if (sg(x.k) < 0) {
        const u64 k = (0 - x.k) & m;
        E y = times(x, k);
        e = e ? f.bin(Op::Sub, size, e, y) : f.un(Op::Neg, size, y);
      }
    if (!e) e = f.c(0, size);
    if (c) e = sg(c) < 0 && sg(c) != -sg(c) ? f.bin(Op::Sub, size, e, f.c(0 - c, size)) : f.bin(Op::Add, size, e, f.c(c, size));
    if (common != 1) e = f.bin(Op::Mul, size, e, f.c(common, size));
    return take(e);
  }

  // Birbirine bağlı yaprakların toplamdaki payı
  bool part(const std::vector<int>& v, const std::map<Set, Weights>& lin, int size, std::vector<Term>& out, u64& c) {
    const u64 m = maskOf(size);
    const size_t n = v.size();
    if (n > kMaxVars) return false;
    std::vector<std::pair<u32, u64>> ks;
    bool even = true;
    for (auto& [s, w] : lin) {
      u32 z = 0;
      for (size_t i = 0; i < n; i++) z |= (s >> v[i] & 1) << i;
      u64 k = 0;
      even &= plain(s, w, size, k);
      ks.push_back({z, k});
    }
    if (!even) return masks(v, lin, size, out, c);
    const u32 rows = 1u << n;
    std::vector<u64> sig(rows);
    for (u32 s = 1; s < rows; s++)
      for (auto& [z, k] : ks)
        if ((s & z) == z) sig[s] = (sig[s] + k) & m;
    auto spread = [&](u64 t) {
      for (u32 s = rows; s < 64; s++) t |= (t >> (s & (rows - 1)) & 1) << s;
      return t;
    };
    // Kalan tek bir terim mi: sıfır olmayan değerlerin hepsi aynı
    auto one = [&](const u64* q, u64& k, u64& t) {
      k = t = 0;
      for (u32 s = 1; s < rows; s++) {
        if (!q[s]) continue;
        if (k && k != q[s]) return false;
        k = q[s], t |= 1ull << s;
      }
      return true;
    };
    auto times = [&](u64 k) { return !k || k == 1 || k == m ? 0.f : 1.1f; };
    struct Pick {
      float cost = 1e9f;
      std::vector<std::pair<u64, u64>> t;  // çarpan, tablo
    } best;
    auto offer = [&](std::initializer_list<std::pair<u64, u64>> t) {
      Pick p;
      p.cost = -1;
      for (auto& [k, q] : t)
        if (k && q) p.t.push_back({k, spread(q)}), p.cost += 1 + times(k) + logicCost(spread(q), n);
      if (p.cost < best.cost) best = std::move(p);
    };
    u64 k = 0, t = 0;
    if (one(sig.data(), k, t)) offer({{k, t}});
    else if (n <= 3) {
      std::vector<u64> ways;
      for (u32 a = 0; a < rows; a++)
        for (u32 b = 0; b < rows; b++)
          if (const u64 d = (sig[a] - sig[b]) & m; d && std::find(ways.begin(), ways.end(), d) == ways.end()) ways.push_back(d);
      u64 rest[8], two[8];
      const Shapes& sh = shapes(n);
      for (u32 a = 2; a < 1u << rows; a += 2) {
        if (sh.cost((u32)spread(a)) > 3) continue;
        for (u64 w : ways) {
          for (u32 s = 0; s < rows; s++) rest[s] = (sig[s] - (a >> s & 1 ? w : 0)) & m;
          if (one(rest, k, t)) offer({{w, a}, {k, t}});
        }
      }
      if (best.cost > 1e8f && ways.size() <= 40)
        for (u32 a = 2; a < 1u << rows; a += 2) {
          if (sh.cost((u32)spread(a)) > 1) continue;
          for (u64 w : ways) {
            for (u32 s = 0; s < rows; s++) rest[s] = (sig[s] - (a >> s & 1 ? w : 0)) & m;
            for (u32 b = a + 2; b < 1u << rows; b += 2) {
              if (sh.cost((u32)spread(b)) > 1) continue;
              for (u64 x : ways) {
                for (u32 s = 0; s < rows; s++) two[s] = (rest[s] - (b >> s & 1 ? x : 0)) & m;
                if (one(two, k, t)) offer({{w, a}, {x, b}, {k, t}});
              }
            }
          }
        }
    }
    {  // her zaman yazılabilen biçim: kümelerin "ve"leri
      Pick p;
      p.cost = -1;
      for (auto& [z, w] : ks) {
        u64 q = ~0ull;
        for (size_t i = 0; i < n; i++)
          if (z >> i & 1) q &= kCol[i];
        p.t.push_back({w, q}), p.cost += 1 + times(w) + (float)std::popcount(z) - 1;
      }
      if (p.cost < best.cost) best = std::move(p);
    }
    for (auto& [w, q] : best.t) out.push_back({logicText(q, v, size), w});
    return true;
  }
  // Sabit maskeli pay: K * F + sabit; F'nin her biti kendi tablosundan
  bool masks(const std::vector<int>& v, const std::map<Set, Weights>& lin, int size, std::vector<Term>& out, u64& c) {
    Form q;
    q.size = size, q.lin = lin;
    const u64 m = maskOf(size);
    // Çarpan: ilk ağırlığın tek kısmı
    u64 odd = 1;
    for (auto& [s, w] : lin)
      for (size_t i = 0; i < 64; i++)
        if (w[i]) {
          odd = w[i] >> std::countr_zero(w[i]);
          goto found;
        }
  found:
    for (u64 k : {odd & m, (0 - odd) & m}) {
      if (!(k & 1)) continue;
      u64 inv = k;
      for (int i = 0; i < 6; i++) inv *= 2 - k * inv;
      Form r;
      r.size = size;
      add(r, q, inv);
      // Başlangıç değeri serbesttir: aşağı inen bitler 1'den başlar
      const u32 rows = 1u << v.size();
      std::vector<std::pair<u32, const Weights*>> sets;
      for (auto& [s, w] : r.lin) {
        u32 z = 0;
        for (size_t i = 0; i < v.size(); i++) z |= (s >> v[i] & 1) << i;
        sets.push_back({z, &w});
      }
      for (size_t i = 0; i < 64; i++)
        for (u32 s = 1; s < rows; s++) {
          u64 g = 0;
          for (auto& [z, w] : sets)
            if ((s & z) == z) g += (*w)[i];
          if (!(g &= m)) continue;
          if (!std::has_single_bit(g) && std::has_single_bit((0 - g) & m)) r.c |= (0 - g) & m;
          break;
        }
      const u64 start = r.c;
      auto b = split(r);
      if (!b) continue;
      const u64 left = (c - start * k) & m;
      Text x;
      if (k == 1 && left && !(left & ~[&] {  // hiçbir yaprağın sürmediği bitler sabiti içine alabilir
            u64 free = 0;
            for (int j = 0; j < size * 8; j++)
              if (b->src[(size_t)j] < 0) free |= 1ull << j;
            return free;
          }())) {
        for (int j = 0; j < size * 8; j++)
          if (left >> j & 1) b->t[(size_t)j] = ~0ull;
        if (x = bitsText(*b, size); x) return out.push_back({x, 1}), c = 0, true;
      }
      if (x = bitsText(*b, size); x) return out.push_back({x, k}), c = left, true;
    }
    if (deep_) return false;
    // Bütün bitlerde aynı bir terim + maskeli kalan: (x ^ y) + (x | 3)
    if (const size_t n = v.size(); n <= 3) {
      const u32 rows = 1u << n;
      std::vector<u64> ways;
      for (auto& [s, w] : lin)
        for (size_t i = 0; i < 64 && ways.size() < 6; i++)
          if (w[i])
            for (u64 z : {(u64)(signExt(w[i], size) >> i), 0 - (u64)(signExt(w[i], size) >> i)})
              if (std::abs((i64)z) <= 4 && std::find(ways.begin(), ways.end(), z) == ways.end()) ways.push_back(z);
      std::vector<Term> least;
      u64 left = 0;
      float cost = 1e9f;
      for (u32 a = 2; a < 1u << rows; a += 2) {
        u64 t = a;
        for (u32 s = rows; s < 64; s++) t |= (t >> (s & (rows - 1)) & 1) << s;
        if (const float price = logicCost(t, n); price > (n == 3 ? 1.f : 2.f) || price + 1 >= cost) continue;
        std::vector<i64> g(rows);  // tablonun küme katsayıları
        for (u32 s = 0; s < rows; s++) g[s] = a >> s & 1;
        for (size_t i = 0; i < n; i++)
          for (u32 s = 0; s < rows; s++)
            if (s >> i & 1) g[s] -= g[s ^ 1u << i];
        for (u64 k : ways) {
          Form one;
          one.size = size;
          for (u32 s = 1; s < rows; s++) {
            if (!g[s]) continue;
            Set z = 0;
            for (size_t i = 0; i < n; i++)
              if (s >> i & 1) z |= 1u << v[i];
            single(one, {z}, k * (u64)g[s]);
          }
          Form r;
          r.size = size, r.lin = lin;
          add(r, one, ~0ull);
          if (r.lin.empty()) continue;
          std::vector<Term> x{{logicText(t, v, size), k}};
          u64 c1 = c;
          deep_ = true;
          const bool ok = masks(v, r.lin, size, x, c1);
          deep_ = false;
          if (!ok) continue;
          float all = 0;
          for (auto& y : x) all += y.x.cost + 1 + (y.k == 1 || !~y.k ? 0.f : 1.f);
          if (c1) all += 1.2f;
          if (all < cost) cost = all, least = std::move(x), left = c1;
        }
      }
      if (!least.empty()) return c = left, out.insert(out.end(), least.begin(), least.end()), true;
    }
    // Çoğu bitin ortak kuralı + maskeli kalan
    std::map<std::vector<u64>, int> votes;
    const int n = std::min(size * 8, 64);
    auto rule = [&](size_t i) {
      std::vector<u64> r;
      for (auto& [s, w] : lin) r.push_back((w[i] & m) >> i & maskOf(size) >> i);
      return r;
    };
    for (int i = 0; i < n / 2; i++) votes[rule((size_t)i)]++;
    const auto top = std::max_element(votes.begin(), votes.end(), [](auto& a, auto& b) { return a.second < b.second; });
    std::map<Set, Weights> common, rest = lin;
    size_t at = 0;
    for (auto& [s, w] : lin) {
      const u64 k = top->first[at++];
      if (!k) continue;
      Weights& d = common[s] = {};
      for (int i = 0, z = width(s); i < z; i++) d[(size_t)i] = (k << i) & m;
      Weights& r = rest[s];
      u64 any = 0;
      for (size_t i = 0; i < 64; i++) any |= r[i] = (r[i] - d[i]) & m;
      if (!any) rest.erase(s);
    }
    if (common.empty() || rest.empty()) return false;
    deep_ = true;
    std::vector<Term> t;
    u64 c1 = c;
    const bool ok = part(v, common, size, t, c1) && masks(v, rest, size, t, c1);
    deep_ = false;
    if (!ok) return false;
    c = c1, out.insert(out.end(), t.begin(), t.end());
    return true;
  }
  bool deep_ = false;

  // Yaprakların yazılış sırası: parametreler, değişkenler, ötekiler
  u64 rank(int i) const {
    const E e = atoms_[(size_t)i].e;
    if (!e || !e->is(Op::Var)) return 1ull << 40 | (u64)i;
    const Var& v = f.vars[(size_t)e->var];
    return v.kind == VK::Param ? (u64)v.slot : 1ull << 20 | (u64)e->var;
  }
  // x86: 64 bitlik değer iki yarımın yapraklarıyla yazılmışsa her (yüksek:alçak) çifti tek yaprak olur
  std::optional<Form> pairs(const Form& q) {
    if (f.x64 || q.size != 8 || !q.high.empty() || q.lin.size() < 2) return std::nullopt;
    std::vector<int> half[2];
    std::map<Set, u64> ks;
    for (auto& [s, w] : q.lin) {
      u64 k;
      if (!plain(s, w, 8, k)) return std::nullopt;
      ks[s] = k;
      auto& v = half[!(u32)k];
      for (Set z = s; z; z &= z - 1) {
        const int i = std::countr_zero(z);
        if (atoms_[(size_t)i].size != 4 || atoms_[(size_t)i].form >= 0 || !atoms_[(size_t)i].e) return std::nullopt;
        if (std::find(v.begin(), v.end(), i) == v.end()) v.push_back(i);
      }
    }
    auto &lo = half[0], &hi = half[1];
    if (lo.size() != hi.size() || lo.empty() || lo.size() > 3) return std::nullopt;
    for (auto& v : half) std::sort(v.begin(), v.end(), [&](int a, int b) { return rank(a) < rank(b); });
    std::vector<int> turn(lo.size());
    for (size_t i = 0; i < turn.size(); i++) turn[i] = (int)i;
    do {
      std::map<Set, u64> low;
      size_t match = 0;
      for (auto& [s, k] : ks) {
        if (!(u32)k) continue;
        Set t = 0;
        for (size_t i = 0; i < lo.size(); i++)
          if (s >> lo[i] & 1) t |= 1u << hi[(size_t)turn[i]];
        const auto it = ks.find(t);
        if (it == ks.end() || it->second != k << 32) break;
        low[s] = k, match++;
      }
      if (match * 2 != ks.size()) continue;
      std::vector<int> made;
      for (size_t i = 0; i < lo.size(); i++) {
        E e = f.bin(Op::Concat, 8, f.clone(atoms_[(size_t)hi[(size_t)turn[i]]].e), f.clone(atoms_[(size_t)lo[i]].e));
        made.push_back(leaf(e));
        if (bad_) return std::nullopt;
      }
      Form r;
      r.size = 8, r.c = q.c;
      for (auto& [s, k] : low) {
        Set t = 0;
        for (size_t i = 0; i < lo.size(); i++)
          if (s >> lo[i] & 1) t |= 1u << made[i];
        single(r, {t}, k);
      }
      return r;
    } while (std::next_permutation(turn.begin(), turn.end()));
    return std::nullopt;
  }

  Text linear(const Form& q) {
    std::vector<Term> t;
    u64 c = q.c;
    std::vector<std::pair<Set, std::map<Set, Weights>>> parts;  // ortak yaprağı olan kümeler bir arada
    for (auto& [s, w] : q.lin) {
      std::pair<Set, std::map<Set, Weights>> p{s, {{s, w}}};
      for (size_t i = 0; i < parts.size();) {
        if (!(parts[i].first & p.first)) {
          i++;
          continue;
        }
        p.first |= parts[i].first, p.second.merge(parts[i].second);
        parts.erase(parts.begin() + (ptrdiff_t)i);
      }
      parts.push_back(std::move(p));
    }
    auto listed = [&](Set s) {
      std::vector<int> v;
      for (; s; s &= s - 1) v.push_back(std::countr_zero(s));
      std::sort(v.begin(), v.end(), [&](int a, int b) { return rank(a) < rank(b); });
      return v;
    };
    std::sort(parts.begin(), parts.end(), [&](auto& a, auto& b) { return rank(listed(a.first)[0]) < rank(listed(b.first)[0]); });
    for (auto& [all, lin] : parts) {
      const std::vector<int> v = listed(all);
      if (!part(v, lin, q.size, t, c)) return {};
    }
    return sum(std::move(t), c, q.size);
  }
  Bits ordered(Bits b) const {
    std::vector<int> v = b.v;
    std::sort(v.begin(), v.end(), [&](int x, int y) { return rank(x) < rank(y); });
    if (v != b.v)
      for (u64& t : b.t) t = pick(b.v, v, t);
    b.v = std::move(v);
    return b;
  }
  Text times(const Form& a, const Form& b) {
    const Text x = show(put(a)), y = show(put(b));
    return x && y ? take(f.bin(Op::Mul, a.size, f.clone(x.e), f.clone(y.e))) : Text{};
  }
  // Çarpımlı biçim: önce tek bir çarpım mı diye bakılır, değilse ortak çarpanlar sırayla dışarı alınır
  Text products(const Form& q, int depth) {
    Poly p;
    const bool ring = poly(q, p);
    Text best;
    auto offer = [&](const Text& t) {
      if (t && t.cost < best.cost) best = t;
    };
    auto row = [&](Set s, bool half) {  // s'nin çarpanı
      Form r;
      r.size = q.size;
      for (auto& [z, k] : p) {
        const auto it = std::find(z.begin(), z.end(), s);
        if (it == z.end()) continue;
        std::vector<Set> rest = z;
        rest.erase(rest.begin() + (it - z.begin()));
        const bool own = !rest.empty() && std::find(rest.begin(), rest.end(), s) != rest.end();
        if (half && !own && k % 2) return r.size = 0, r;
        single(r, rest, half && !own ? (u64)(signExt(k, q.size) / 2) : k);
      }
      return r;
    };
    if (ring && depth < 3)
      for (auto& [z, k] : q.high) {
        if (!(k & 1) || z.size() != 2) continue;
        for (bool half : {false, true}) {
          Form a = row(z[0], half), b = row(z[1], half);
          if (!a.size || !b.size) continue;
          u64 inv = k;
          for (int i = 0; i < 6; i++) inv *= 2 - k * inv;
          Form a1;
          a1.size = q.size;
          add(a1, a, inv);
          const auto r = mul(a1, b);
          if (r && *r == q) offer(times(a1, b));
        }
      }
    // Açgözlü: en çok terimde geçen çarpan
    if (depth < 4) {
      std::map<Set, int> n;
      for (auto& x : q.high)
        for (Set s : std::set<Set>(x.first.begin(), x.first.end())) n[s]++;
      const auto top = std::max_element(n.begin(), n.end(), [](auto& a, auto& b) { return a.second != b.second ? a.second < b.second : std::popcount(a.first) > std::popcount(b.first); });
      const Set s = top->first;
      Form l, rest;
      l.size = rest.size = q.size, rest.c = q.c, rest.lin = q.lin;
      for (auto& [z, k] : q.high) {
        const auto it = std::find(z.begin(), z.end(), s);
        if (it == z.end()) {
          rest.high[z] = k;
          continue;
        }
        std::vector<Set> y = z;
        y.erase(y.begin() + (it - z.begin()));
        single(l, y, k);
      }
      // -(a) * b yerine çıkarma
      bool neg = false;
      if (u64 k = 0; !l.lin.empty() && l.high.empty() && std::all_of(l.lin.begin(), l.lin.end(), [&](auto& x) { return plain(x.first, x.second, l.size, k) && signExt(k, l.size) < 0; }) && signExt(l.c, l.size) <= 0) {
        Form z;
        z.size = l.size;
        add(z, l, ~0ull), l = std::move(z), neg = true;
      }
      Form a;
      a.size = q.size;
      single(a, {s}, 1);
      const Text x = times(a, l), y = rest.lin.empty() && rest.high.empty() ? take(f.c(rest.c, q.size)) : write(rest, depth + 1);
      if (x && y) {
        const u64 m = maskOf(q.size);
        if (y.e->isC()) offer(sum({{x, neg ? m : 1}}, y.e->val, q.size));
        else offer(sum({{x, neg ? m : 1}, {y, 1}}, 0, q.size));
      }
    }
    return best;
  }
  Text write(const Form& q, int depth) {
    if (q.lin.empty() && q.high.empty()) return take(f.c(q.c, q.size));
    return q.high.empty() ? linear(q) : products(q, depth);
  }
  // Biçimin en kısa yazılışı; görülmüş ifadeler de adaydır
  Text show(int id) {
    if (bad_ || ++steps_ > kMaxSteps * 2) return bad_ = true, Text{};
    Entry& e = at(id);
    if (e.done) return e.best;
    if (e.busy) return e.best;
    e.busy = true;
    auto offer = [&](const Text& t) {
      if (t && t.cost + 0.05f < e.best.cost) e.best = t;
    };
    if (const Bits* b = bitsOf(id)) offer(bitsText(ordered(*b), e.q.size));
    if (const auto p = pairs(e.q)) {
      if (const auto b = split(*p)) offer(bitsText(ordered(*b), 8));
      offer(write(*p, 0));
    }
    offer(write(e.q, 0));
    const Form r = contract(e.q);
    if (!(r == e.q)) offer(write(r, 0));
    for (size_t i = 0; i < atoms_.size(); i++) {  // tanımı açılmış değişkenlerle
      if (atoms_[i].form < 0 || atoms_[i].form == id) continue;
      if (Form z = e.q; fold(z, (int)i, false)) offer(write(z, 0));
    }
    e.done = true, e.busy = false;
    return e.best;
  }
};

// Rastgele değerlerle sınama: aynı yaprak her yerde aynı değeri alır
struct Trial {
  const Func& f;
  bool open;
  u64 seed;
  int left = 6000;
  std::unordered_map<int, u64> vars;
  static u64 mix(u64 h, u64 v) {
    h = (h ^ v) * 0xFF51AFD7ED558CCDull;
    return h ^ h >> 32;
  }
  static u64 shape(E e) {
    u64 h = mix(mix((u64)e->op << 32 | e->size << 16 | e->aux, (u64)(u32)e->var), e->val);
    for (u32 i = 0; i < e->n; i++) h = mix(h, shape(e->k[i]));
    return h;
  }
  u64 any(u64 key) const {
    const u64 r = mix(mix(seed, key), 0x9E3779B97F4A7C15ull), q = mix(r, 77);
    switch (seed % 5) {
      case 0: return q % 4 == 0 ? r % 5 : q % 4 == 1 ? 0 - r % 5 : r;
      case 1: return 1ull << r % 64 | (q & 1 ? 1ull << r / 64 % 64 : 0);
      case 2: return r & q;
      default: return r;
    }
  }
  u64 eval(E e) {
    if (--left < 0) return 0;
    const int s = e->size;
    const u64 m = maskOf(s);
    if (e->isC()) return e->val & m;
    if (e->is(Op::Var)) {
      if (const auto it = vars.find(e->var); it != vars.end()) return it->second;
      E d = open ? Solver::opened(f, e->var) : nullptr;
      return vars[e->var] = d ? eval(d) : any((u64)e->var) & m;
    }
    if (!inner(e)) return any(shape(e)) & m;
    const u64 a = eval(e->k[0]), b = e->n > 1 ? eval(e->k[1]) : 0;
    const int z = e->k[0]->size;
    bool ok = true;
    switch (e->op) {
      case Op::Neg: return (0 - a) & m;
      case Op::Not: return ~a & m;
      case Op::ZExt: return a;
      case Op::SExt: return (u64)signExt(a, z) & m;
      case Op::Extract: return e->aux >= 8 ? 0 : a >> (e->aux * 8) & m;
      case Op::Bswap: return _byteswap_uint64(a) >> (64 - s * 8);
      case Op::Concat: return (a << (e->k[1]->size * 8) | b) & m;
      case Op::Insert: {
        const u64 hole = maskOf(e->k[1]->size) << (e->aux * 8);
        return ((a & ~hole) | (b << (e->aux * 8) & hole)) & m;
      }
      default: return evalBin(e->op, s, a, b, ok);
    }
  }
};
bool same(const Func& f, E a, E b, bool open) {
  for (u64 i = 1; i <= 40; i++) {
    Trial t{f, open, i * 0x51ED270Bull + i};
    const u64 x = t.eval(a), y = t.eval(b);
    if (t.left < 0) return false;
    if (x != y) return false;
  }
  return true;
}

class Pass {
 public:
  Pass(Func& fn, std::unordered_set<u64>& tried) : f(fn), tried_(tried) {}
  int run() {
    uses_.assign(f.vars.size(), 0);
    auto count = [&](E e) {
      walk(e, [&](E x) {
        if (x->is(Op::Var)) uses_[(size_t)x->var]++;
      });
    };
    for (auto& b : f.bl) {
      for (auto& p : b.phi)
        for (int a : p.args)
          if (a >= 0) uses_[(size_t)a]++;
      for (Stmt* s : b.st) {
        if (s->dead) continue;
        if (s->e) count(s->e);
        if (s->addr) count(s->addr);
      }
      if (b.cond) count(b.cond);
    }
    for (auto& b : f.bl) {
      for (Stmt* s : b.st) {
        if (s->dead) continue;
        if (s->e) visit(s->e);
        if (s->addr) visit(s->addr);
      }
      if (b.cond) visit(b.cond);
    }
    return changed_;
  }

 private:
  Func& f;
  std::unordered_set<u64>& tried_;
  int changed_ = 0;
  int budget_ = 60000;  // bir turda en çok bu kadar iş

  // Kısalabilecek bir karışım mı: toplama ile bit işlemi bir arada ve aynı değer birden çok yerde
  struct Look {
    int arith = 0, logic = 0, mul = 0, nodes = 0;
    bool vars = false;  // açılabilecek değişken var
    std::unordered_map<int, int> times;
    int twice = 0;
  };
  void look(E e, Look& l, int depth) {
    if (++l.nodes > 400) return;
    if (e->is(Op::Var)) {
      if (depth < 4)
        if (E d = Solver::opened(f, e->var)) {
          l.vars = true;
          if (++l.times[-1 - e->var] < 3) look(d, l, depth + 1);
          return;
        }
      if (++l.times[e->var] == 2) l.twice++;
      return;
    }
    if (!inner(e)) {
      if (!e->isC() && !e->is(Op::Stack) && ++l.times[(int)(Trial::shape(e) >> 34) + (1 << 28)] == 2) l.twice++;
      return;
    }
    switch (e->op) {
      case Op::Add: case Op::Sub: case Op::Neg: l.arith++; break;
      case Op::Mul: l.arith++, l.mul += !e->k[1]->isC(); break;
      case Op::And: case Op::Or: case Op::Xor: case Op::Not: l.logic++; break;
      default: break;
    }
    for (u32 i = 0; i < e->n; i++) look(e->k[i], l, depth);
  }
  static bool worth(float cost, float old) { return cost <= old - 1.45f && cost <= old * 0.75f; }
  std::vector<int> uses_;
  // Yalnız bu ifadenin okuduğu, yenisinde geçmeyen değişkenlerin tanımları da kalkar
  std::unordered_set<int> solo(E e) const {
    std::unordered_map<int, int> have;
    std::vector<int> list;
    auto count = [&](E x) {
      walk(x, [&](E y) {
        if (y->is(Op::Var) && !have[y->var]++) list.push_back(y->var);
      });
    };
    count(e);
    std::unordered_set<int> r;
    for (size_t i = 0; i < list.size() && i < 20; i++)
      if (const int v = list[i]; (size_t)v < uses_.size() && have[v] >= uses_[(size_t)v])
        if (E d = Solver::opened(f, v)) r.insert(v), count(d);
    return r;
  }
  float dying(E old, E now) const {
    std::unordered_map<int, int> have;
    std::vector<int> list;
    auto count = [&](E x) {
      walk(x, [&](E y) {
        if (y->is(Op::Var) && !have[y->var]++) list.push_back(y->var);
      });
    };
    std::unordered_set<int> kept;
    walk(now, [&](E y) {
      if (y->is(Op::Var)) kept.insert(y->var);
    });
    count(old);
    float r = 0;
    for (size_t i = 0; i < list.size() && i < 20; i++) {
      const int v = list[i];
      if ((size_t)v >= uses_.size() || kept.count(v) || have[v] < uses_[(size_t)v]) continue;
      if (E d = Solver::opened(f, v)) r += costOf(d), count(d);
    }
    return r;
  }
  // Ağacın kendisi, olmazsa dalları; hepsi aynı çözücüyle: ortak alt ifadeler bir kez açılır
  bool shorten(E& e, Solver& s, bool open) {
    float old = costOf(e);
    if (old < 2) return false;
    const Text t = s.solve(e);
    if (s.bad()) return false;
    if (t && open && t.e != e) old += dying(e, t.e);
    if (t && t.e != e && worth(t.cost, old) && same(f, e, t.e, open)) {
      E r = simplify(f, f.clone(t.e));
      if (worth(costOf(r), old)) return e = r, changed_++, true;
    }
    bool any = false;
    for (u32 i = 0; i < e->n && !s.bad(); i++)
      if (inner(e->k[i])) any |= shorten(e->k[i], s, open);
    return any;
  }
  void tree(E& e) {
    if (budget_ <= 0 || !tried_.insert(Trial::shape(e)).second) return;
    Look l;
    look(e, l, 0);
    budget_ -= l.nodes;
    bool big = l.nodes > 400;
    if (!big) {
      if (!l.twice || l.arith + l.logic < 3 || !l.logic || (!l.arith && l.logic < 4) || hasEffect(e)) return;
      bool undef = false;
      walk(e, [&](E x) { undef |= x->is(Op::Undef); });
      if (undef) return;
      for (bool open : {false, true}) {
        if (open && !l.vars) break;
        Solver s(f, open, open ? solo(e) : std::unordered_set<int>());
        const bool any = shorten(e, s, open);
        budget_ -= 4 * s.steps(), big = s.bad() && !open;
        if (any) return;
      }
    }
    if (big)
      for (u32 i = 0; i < e->n; i++)
        if (inner(e->k[i])) tree(e->k[i]);
  }
  void compare(E& e) {
    if (!e->is(Op::Eq) && !e->is(Op::Ne)) return;
    Look l;
    look(e->k[0], l, 0), look(e->k[1], l, 0);
    if (!l.mul || !l.twice || l.nodes > 200 || hasEffect(e)) return;
    if (!tried_.insert(Trial::shape(e)).second) return;
    const int r = Solver(f, true).equal(e->k[0], e->k[1]);
    if (r >= 0) e = f.c((u64)(r == (e->is(Op::Eq) ? 1 : 0)), e->size), changed_++;
  }
  void leaves(E e) {
    for (u32 i = 0; i < e->n; i++) inner(e->k[i]) ? leaves(e->k[i]) : visit(e->k[i]);
  }
  void visit(E& e) {
    if (inner(e)) return leaves(e), tree(e);
    for (u32 i = 0; i < e->n; i++) visit(e->k[i]);
    if (e->n == 2 && e->k[0]->size <= 8) compare(e);
  }
};
}  // namespace

int untangle(Func& f, std::unordered_set<u64>& tried) { return Pass(f, tried).run(); }

}  // namespace nester::ir
