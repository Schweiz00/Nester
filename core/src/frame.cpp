// Yığın çerçevesini gerçek değişkenlerine ayırır. Derleyici, ömürleri çakışmayan değişkenlere aynı yeri verir; adresi
// alınan nesnelerin boyu da kodda yazmaz. Burada her erişimin hangi değere ait olduğu canlılıkla izlenir ve birbirine
// değmeyen ömürler ayrı (sanal) yığın yerlerine taşınır.
#include "backend.h"
#include "ssa.h"

namespace nester::ir {
namespace {

using Bits = std::vector<u64>;
inline bool has(const Bits& b, int i) { return b[(size_t)i >> 6] >> (i & 63) & 1; }
inline void put(Bits& b, int i) { b[(size_t)i >> 6] |= 1ull << (i & 63); }
inline void cut(Bits& b, int i) { b[(size_t)i >> 6] &= ~(1ull << (i & 63)); }
inline bool join(Bits& a, const Bits& b) {
  bool ch = false;
  for (size_t i = 0; i < a.size(); i++) {
    const u64 n = a[i] | b[i];
    ch |= n != a[i], a[i] = n;
  }
  return ch;
}
template <class Fn>
void each(const Bits& b, Fn fn) {
  for (size_t i = 0; i < b.size(); i++)
    for (u64 w = b[i]; w; w &= w - 1) {
      unsigned long k;
      _BitScanForward64(&k, w);
      fn((int)(i * 64 + k));
    }
}

struct Splitter {
  Func& f;
  const std::vector<int>& rpo;
  std::vector<i64> bounds;
  const Dom& dom;
  const Ranges rg;
  int block = 0;  // olayları toplanan blok

  Splitter(Func& fn, const std::vector<int>& order, std::vector<i64> bd, const Dom& d) : f(fn), rpo(order), bounds(std::move(bd)), dom(d), rg(fn, d) {}

  enum Kind : u8 { Read, Write, Touch, Keep };  // Touch: nesneye dokunan (oku + yaz, sınırı belirsiz), Keep: yalnız adresi alındı
  struct Ev {
    Kind k;
    E node;     // Stack düğümü (işaretçi değişkeni üzerinden erişimde yok)
    i64 off;
    int size;   // Touch'ta bilinen boy ya da 0
    int src;    // adres kaynağı (değişkene konan adres), yoksa -1
    bool rd = true;
    bool wide = false;  // hesaplanan adresle ya da işaretçi değişkeniyle erişim: dizi / tampon
    bool plain = false; // tek bir yükleme ya da yazma
    bool part = false;  // nesnenin bilinmeyen bir parçasına yazma: kalanı eski değerini korur
    i64 scale = 0;      // wide: indeksin adım boyu
    bool hold = false;  // çağrılan, adresi saklamış olabilir
    Bits at;    // kapsadığı parçalar
    int id = -1;
  };
  struct Point {
    std::vector<Ev> ev;
    bool opaque = false;  // çağrı ya da bilinmeyen işaretçiyle erişim: dışarı sızmış adreslere dokunabilir
  };
  std::vector<Point> pt;                       // deyimler, blok blok; koşul son noktadır
  std::vector<std::pair<int, int>> span;       // blok -> nokta aralığı
  // Adres kaynakları
  struct Src {
    E node;
    i64 off;
    bool leaked = false;  // belleğe yazıldı ya da izlenemiyor
    int point = 0;
    bool used = false, open = false;  // üzerinden erişildi; en az birinin sınırı bilinmiyor
  };
  std::vector<Src> srcs;
  std::vector<std::vector<int>> taint;  // değişken -> kaynaklar

  // ---------------------------------------------------------------- olayların toplanması
  static E stackTerm(E a, i64& off, std::vector<E>& rest) {  // toplam içindeki tek yığın terimi
    std::vector<std::pair<E, i64>> tm;
    i64 c = 0;
    flattenAddr(a, 1, tm, c);
    E s = nullptr;
    for (auto& t : tm)
      if (t.first->is(Op::Stack) && t.second == 1 && !s) s = t.first;
      else rest.push_back(t.first);
    if (s) off = (i64)s->val + c;
    return s;
  }
  int source(E node, int point, bool leaked) {
    for (size_t i = 0; i < srcs.size(); i++)
      if (srcs[i].node == node) {
        srcs[i].leaked |= leaked;
        if (point) srcs[i].point = point;
        return (int)i;
      }
    srcs.push_back({node, (i64)node->val, leaked, point});
    return (int)srcs.size() - 1;
  }
  void add(int p, Kind k, E node, i64 off, int size, int src = -1, bool rd = true) {
    Ev e;
    e.k = k, e.node = node, e.off = off, e.size = size, e.src = src, e.rd = rd;
    pt[(size_t)p].ev.push_back(std::move(e));
  }
  // İşaretçi değeri olarak kullanılan adresin kaynakları
  void pointers(E e, std::vector<int>& v, int p) {
    switch (e->op) {
      case Op::Stack: v.push_back(source(e, p, false)); return;
      case Op::Var: v.insert(v.end(), taint[(size_t)e->var].begin(), taint[(size_t)e->var].end()); return;
      case Op::Sub: {  // iki adresin farkı adres değildir
        std::vector<int> q;
        if (!e->k[1]->is(Op::Stack)) pointers(e->k[1], q, p);
        if (q.empty() && !e->k[1]->is(Op::Stack)) pointers(e->k[0], v, p);
        return;
      }
      case Op::Add: case Op::Select: case Op::ZExt: case Op::SExt: case Op::Extract: case Op::And:
        for (u32 i = e->is(Op::Select) ? 1 : 0; i < e->n; i++) pointers(e->k[i], v, p);
        return;
      default: return;
    }
  }
  void deref(E a, int size, int p, bool write) {  // [a] erişimi
    if (a->is(Op::Stack)) {
      add(p, write ? Write : Read, a, (i64)a->val, size);
      pt[(size_t)p].ev.back().plain = true;
      return;
    }
    i64 off = 0;
    std::vector<E> rest;
    // Erişimin gerçekte nereden nereye uzandığı: "dizi - 4 + i * 4" (i >= 1) dizinin başından başlar
    const Range r = rg.at(a, block);
    const bool low = r.sp && !r.none && r.lo > -(1ll << 28), high = low && r.hi < 1ll << 28 && r.hi - r.lo < 1 << 20;
    auto widened = [&](i64 base, i64 scale) {
      Ev& e = pt[(size_t)p].ev.back();
      e.wide = true, e.part = write, e.scale = scale;
      if (low && r.lo > base - 0x1000 && r.lo < base + 0x10000) {
        e.off = r.lo;
        if (high) {
          i64 end = r.hi + size;  // saklanan yazmaçlara ve çereze kadar uzanamaz
          if (auto it = std::upper_bound(bounds.begin(), bounds.end(), e.off); it != bounds.end()) end = std::min(end, *it);
          e.size = (int)(end - e.off);
        }
      }
    };
    if (E s = stackTerm(a, off, rest)) {
      add(p, Touch, s, (i64)s->val, 0, -1, !write);
      std::vector<std::pair<E, i64>> tm;
      i64 c = 0, k = 0;
      flattenAddr(a, 1, tm, c);
      for (auto& t : tm)
        if (!t.first->is(Op::Stack)) {
          const i64 w = std::abs(t.second) * std::max<i64>(rg.stride(t.first), 1);
          k = k ? std::min(k, w) : w;
        }
      widened((i64)s->val, std::max<i64>(k, 1));
      for (E x : rest) value(x, p);
      return;
    }
    std::vector<int> v;
    pointers(a, v, p);
    if (v.empty()) pt[(size_t)p].opaque |= !a->isC();
    for (int s : v) {
      add(p, Touch, nullptr, srcs[(size_t)s].off, 0, s, !write);
      Ev& e = pt[(size_t)p].ev.back();
      if (v.size() == 1) widened(srcs[(size_t)s].off, size);
      else e.wide = true, e.part = write, e.scale = size;
      srcs[(size_t)s].used = true, srcs[(size_t)s].open |= !pt[(size_t)p].ev.back().size;
    }
    assigned(a, p);
  }
  void argument(E a, i64 hint, int p, const ParamInfo* q = nullptr) {
    i64 off = 0;
    std::vector<E> rest;
    const bool out = q && q->dir == 'o', hold = !q || q->keeps;
    if (E s = stackTerm(a, off, rest)) {
      add(p, Touch, s, (i64)s->val, off == (i64)s->val && rest.empty() ? (int)hint : 0, -1, !out);
      pt[(size_t)p].ev.back().hold = hold;
      for (E x : rest) value(x, p);
      return;
    }
    std::vector<int> v;
    pointers(a, v, p);
    for (int s : v) add(p, Touch, nullptr, srcs[(size_t)s].off, 0, s, !out), pt[(size_t)p].ev.back().hold = hold, srcs[(size_t)s].open = true;
    assigned(a, p);
  }
  // Windows yapısının boyu. İlk alanı kendi boyunu tutan yapılarda (cb, cbSize, dwSize) yazılan boy daha büyük olabilir
  // (STARTUPINFO yerine STARTUPINFOEX); sonu açık yapıların boyu bilinmez.
  std::unordered_map<i64, i64> firstConst;  // yığın yeri -> oraya yazılan en büyük sabit
  i64 structSize(const ParamInfo& q, E a, i64 h) {
    const ApiStruct* s = findStruct(q.type);
    if (!s) return h;
    const i64 z = s->size[f.x64 ? 0 : 1];
    if (s->open) {
      i64 at = 0;
      std::vector<E> r;
      if (stackTerm(a, at, r) && r.empty()) widen(least, at, at + z);
      return 0;
    }
    if (firstConst.empty()) {
      firstConst[INT64_MIN] = 0;
      for (auto& b : f.bl)
        for (Stmt* t : b.st)
          if (!t->dead && t->k == Stmt::Store && t->addr->is(Op::Stack) && t->e->isC() && t->e->size <= 8) {
            i64& m = firstConst[(i64)t->addr->val];
            m = std::max(m, (i64)(u32)t->e->val);
          }
    }
    i64 off = 0;
    std::vector<E> rest;
    if (stackTerm(a, off, rest) && rest.empty() && !s->f.empty() && s->f[0].size[0] == 4)
      if (auto it = firstConst.find(off); it != firstConst.end() && it->second > z && it->second <= 4096 && it->second % 4 == 0) return it->second;
    return z;
  }
  void value(E e, int p) {
    switch (e->op) {
      case Op::Stack: source(e, p, true); return;  // izlenemeyen kullanım
      case Op::Load: deref(e->k[0], e->size, p, false); return;
      case Op::Xor:  // çerez ^ esp: adres dışarı verilmiş sayılmaz
        for (u32 i = 0; i < 2; i++)
          if (!e->k[i]->is(Op::Stack)) value(e->k[i], p);
        return;
      case Op::Call: {
        const u32 base = e->call->indirect;
        for (u32 i = 0; i < e->n; i++) {
          i64 h = 0;
          if (i >= base && i - base < e->call->sig.params.size()) {
            const ParamInfo& q = e->call->sig.params[i - base];
            const std::string& c = q.code;
            i64 len = 0;  // tamponun boyu: sabit ya da başka bir parametrede
            if (q.lenMul && q.lenArg < 0) len = q.lenMul;
            else if (q.lenMul && !q.lenPtr && base + (u32)q.lenArg < e->n && e->k[base + (u32)q.lenArg]->isC()) len = (i64)(u32)e->k[base + (u32)q.lenArg]->val * q.lenMul;
            if (len > 0 && len < 1 << 20) {
              argument(e->k[i], len, p, &q);
              continue;
            }
            if (c.size() > 1 && c[0] == 'p' && c != "pv" && c != "pc1" && c != "pw2" && c != "pu1" && c != "pi1") h = q.array ? 0 : ApiParam::sizeOfCode(c.substr(1), f.x64);
            if (q.extent > 0) h = q.extent;
            else if (q.extent < 0 && !e->call->sig.known) h = 0;
            if (c == "pz") h = structSize(q, e->k[i], h);
          }
          if (i < base) value(e->k[i], p);
          else argument(e->k[i], h, p, i - base < e->call->sig.params.size() ? &e->call->sig.params[i - base] : nullptr);
        }
        pt[(size_t)p].opaque = true;
        return;
      }
      case Op::Intrin: {
        const std::string_view n = e->name;
        if (e->n == 3 && e->k[2]->isC() && (n == "memcpy" || n.starts_with("__stos"))) {
          const i64 u = n == "memcpy" || n[6] == 'b' ? 1 : n[6] == 'w' ? 2 : n[6] == 'd' ? 4 : 8, len = (i64)e->k[2]->val * u;
          if (e->k[1]->is(Op::Stack) && n == "memcpy") add(p, Read, e->k[1], (i64)e->k[1]->val, (int)len);
          else if (n == "memcpy") argument(e->k[1], 0, p);
          else value(e->k[1], p);
          if (e->k[0]->is(Op::Stack)) add(p, Write, e->k[0], (i64)e->k[0]->val, (int)len);
          else argument(e->k[0], 0, p);
          return;
        }
        for (u32 i = 0; i < e->n; i++) argument(e->k[i], 0, p);
        return;
      }
      case Op::Eq: case Op::Ne: case Op::ULt: case Op::ULe: case Op::SLt: case Op::SLe: case Op::Sub:
        for (u32 i = 0; i < 2; i++) {
          if (e->k[i]->is(Op::Stack)) add(p, Keep, e->k[i], (i64)e->k[i]->val, 0, other(e->k[1 - i], p));
          else value(e->k[i], p);
        }
        return;
      default:
        for (u32 i = 0; i < e->n; i++) value(e->k[i], p);
    }
  }
  int other(E e, int p) {
    std::vector<int> v;
    pointers(e, v, p);
    return v.empty() ? -1 : v[0];
  }
  // Değişkene konan adres: kaynakları izlenir, içindeki okumalar ayrıca gezilir
  void assigned(E e, int p) {
    switch (e->op) {
      case Op::Stack: source(e, p, false); return;
      case Op::Var: return;
      case Op::Sub:
        if (e->k[1]->is(Op::Stack)) add(p, Keep, e->k[1], (i64)e->k[1]->val, 0, other(e->k[0], p));
        else value(e->k[1], p);
        assigned(e->k[0], p);
        return;
      case Op::Add: case Op::Select:
        for (u32 i = 0; i < e->n; i++) (e->is(Op::Select) && !i) ? value(e->k[i], p) : assigned(e->k[i], p);
        return;
      default: value(e, p);
    }
  }
  void collect() {
    // Kullanıcının tip verdiği nesneler en az o tip kadar uzar
    for (auto it = f.ov->locals.lower_bound({f.F.va, ""}); it != f.ov->locals.end() && it->first.first == f.F.va; ++it)
      if (const std::string& k = it->first.second; it->second.type.ok && k[0] == 's' && it->second.type.t.size) {
        const i64 off = k[1] == '-' ? -(i64)strtoull(k.c_str() + 2, nullptr, 16) : (i64)strtoull(k.c_str() + 1, nullptr, 16);
        widen(least, off, off + it->second.type.t.size);
      }
    taint.assign(f.vars.size(), {});
    // Kaynaklar değişkenlere yayılır
    auto merge = [&](int v, const std::vector<int>& s) {
      auto& t = taint[(size_t)v];
      bool ch = false;
      for (int x : s)
        if (std::find(t.begin(), t.end(), x) == t.end()) t.push_back(x), ch = true;
      return ch;
    };
    for (bool ch = true; ch;) {
      ch = false;
      for (int b : rpo) {
        for (Phi& p : f.bl[(size_t)b].phi)
          for (int a : p.args)
            if (a >= 0) ch |= merge(p.dst, taint[(size_t)a]);
        for (Stmt* s : f.bl[(size_t)b].st) {
          if (s->dead || s->k != Stmt::Set || s->dst < 0 || s->e->size != f.ps) continue;
          std::vector<int> v;
          pointers(s->e, v, 0);
          ch |= merge(s->dst, v);
        }
      }
    }
    span.assign(f.bl.size(), {0, 0});
    for (int b : rpo) {
      block = b;
      span[(size_t)b].first = (int)pt.size();
      for (Stmt* s : f.bl[(size_t)b].st) {
        const int p = (int)pt.size();
        pt.emplace_back();
        if (s->dead) continue;
        if (s->k == Stmt::Set) {
          assigned(s->e, p);
        } else if (s->k == Stmt::Store) {
          std::vector<int> v;
          if (s->e->size == f.ps) pointers(s->e, v, p);
          for (int x : v) srcs[(size_t)x].leaked = true;
          assigned(s->e, p);
          deref(s->addr, s->e->size, p, true);
        } else {
          value(s->e, p);
        }
      }
      const int p = (int)pt.size();
      pt.emplace_back();
      if (E c = f.bl[(size_t)b].cond) value(c, p);
      span[(size_t)b].second = (int)pt.size();
    }
  }

  // ---------------------------------------------------------------- parçalar
  std::vector<std::pair<i64, i64>> atom;
  std::vector<i64> bases;  // boyu bilinmeyen nesnelerin başlangıçları
  int atomAt(i64 off) const {
    auto it = std::upper_bound(atom.begin(), atom.end(), std::pair<i64, i64>{off, INT64_MAX});
    if (it == atom.begin()) return -1;
    --it;
    return off < it->second ? (int)(it - atom.begin()) : -1;
  }
  bool atoms() {
    std::vector<std::pair<i64, i64>> r;
    for (auto& p : pt)
      for (Ev& e : p.ev)
        if (e.k != Keep) r.push_back({e.off, e.off + std::max(e.size, 1)});
    for (Src& s : srcs) r.push_back({s.off, s.off + 1});
    if (r.empty()) return false;
    std::set<i64> cuts;
    for (auto& [a, b] : r) cuts.insert(a), cuts.insert(b);
    // Tek baytlık sahte bitişler gerçek bir erişimin ortasını bölmesin
    std::sort(r.begin(), r.end());
    i64 end = INT64_MIN;
    std::vector<std::pair<i64, i64>> cover;
    for (auto& [a, b] : r) {
      if (cover.empty() || a >= end) cover.push_back({a, b}), end = b;
      else end = std::max(end, b), cover.back().second = end;
    }
    for (auto& [a, b] : cover)
      for (auto it = cuts.lower_bound(a); it != cuts.end() && *it < b; ++it) atom.push_back({*it, *std::next(it)});
    for (auto& p : pt)
      for (Ev& e : p.ev)
        if (e.k == Touch) bases.push_back(e.off);
    for (Src& s : srcs) bases.push_back(s.off);
    std::sort(bases.begin(), bases.end());
    bases.erase(std::unique(bases.begin(), bases.end()), bases.end());
    group();
    return atom.size() <= 1500 && atom.size() * f.bl.size() <= 3000000;
  }
  // başlangıç -> bitiş kaydını büyütür (yığın adresleri negatiftir: eksik kayıt 0 sayılmamalı)
  static bool widen(std::map<i64, i64>& m, i64 at, i64 end) {
    auto [it, fresh] = m.try_emplace(at, end);
    if (fresh) return true;
    if (it->second >= end) return false;
    it->second = end;
    return true;
  }
  // Aynı dizinin içine düşen başlangıçlar: "s[i]" ile "s[i + 1]" ya da yapı dizisinin alanları ayrı nesne değildir.
  std::map<i64, std::pair<i64, i64>> chain;  // başlangıç -> (ilk bağımsız başlangıç, birlikte uzanılan son)
  void group() {
    struct B {
      i64 known, scale = 0;      // bilinen erişimlerin sonu; indeks adımı
      bool open = false, strong = false, wide = false;  // strong: adresi olduğu gibi bir çağrıya veriliyor
    };
    std::map<i64, B> at;
    for (i64 b : bases) at.emplace(b, B{b + 1});
    for (auto& p : pt)
      for (const Ev& e : p.ev) {
        if (e.k != Touch) continue;
        B& b = at.at(e.off);
        if (e.size) b.known = std::max(b.known, e.off + e.size);
        else b.open = true;
        if (e.wide) b.wide = true, b.scale = std::max(b.scale, e.scale);
        else if (e.node && (i64)e.node->val == e.off) b.strong = true;
      }
    for (auto it = at.begin(); it != at.end(); ++it) {
      i64 end = it->second.known, scale = it->second.scale, from = it->first;
      bool open = it->second.open;
      auto j = std::next(it);
      for (; j != at.end(); ++j) {
        const B& b = j->second;
        const i64 st = std::max(scale, b.scale);
        const bool in = j->first < end || (open && !b.strong && b.wide && j->first - from < (st > 8 ? std::max<i64>(64, st * 3) : st * 8));
        if (!in) break;
        end = std::max(end, b.known), scale = std::max(scale, b.scale), open |= b.open, from = j->first;
      }
      if (std::next(it) != j) chain[it->first] = {j == at.end() ? INT64_MAX : j->first, end};
    }
  }
  i64 limit(i64 off) const {
    i64 l = INT64_MAX;
    if (auto c = chain.find(off); c != chain.end()) l = c->second.first;
    else if (auto it = std::upper_bound(bases.begin(), bases.end(), off); it != bases.end()) l = *it;
    if (auto it = std::upper_bound(bounds.begin(), bounds.end(), off); it != bounds.end()) l = std::min(l, *it);
    if (auto it = need.find(off); it != need.end()) l = std::max(l, it->second);
    if (auto it = least.find(off); it != least.end()) l = std::max(l, it->second);
    return l;
  }
  std::map<i64, i64> least;  // en az bu kadar uzadığı bilinen (sonu açık) yapılar: başlangıç -> bitiş
  std::map<i64, i64> need;  // ilk değeri ancak bu nesneyi dolduran çağrıdan gelebilecek yerler: başlangıç -> bitiş
  Bits none() const { return Bits((atom.size() + 63) / 64, 0); }
  Bits range(i64 lo, i64 hi) const {
    Bits b = none();
    for (int i = atomAt(lo); i >= 0 && i < (int)atom.size() && atom[(size_t)i].first < hi; i++) put(b, i);
    return b;
  }

  // Geriye canlılık
  template <class Step>
  std::vector<Bits> backward(Step step) {  // blok girişleri
    std::vector<Bits> in(f.bl.size(), none());
    for (bool ch = true; ch;) {
      ch = false;
      for (size_t i = rpo.size(); i--;) {
        const int b = rpo[i];
        Bits l = none();
        for (int s : f.bl[(size_t)b].succ) join(l, in[(size_t)s]);
        for (int p = span[(size_t)b].second; p-- > span[(size_t)b].first;) step(p, l);
        ch |= join(in[(size_t)b], l);
      }
    }
    return in;
  }

  std::vector<int> up;
  int node() {
    up.push_back((int)up.size());
    return (int)up.size() - 1;
  }
  int find(int a) {
    while (up[(size_t)a] != a) a = up[(size_t)a] = up[(size_t)up[(size_t)a]];
    return a;
  }
  void unite(int a, int b) {
    a = find(a), b = find(b);
    if (a != b) up[(size_t)std::max(a, b)] = std::min(a, b);
  }

  // Yazdığını hemen geri okuyan kod iyileştirilmemiştir; orada farklı değişkenler aynı yeri paylaşmaz
  bool unoptimized() const {
    int reads = 0, back = 0;
    for (int b : rpo) {
      std::map<i64, int> w;
      for (int p = span[(size_t)b].first; p < span[(size_t)b].second; p++) {
        for (const Ev& e : pt[(size_t)p].ev)
          if (e.k == Read && e.size >= 4) {
            reads++;
            if (auto it = w.find(e.off); it != w.end() && p - it->second < 12) back++;
          }
        if (pt[(size_t)p].opaque) w.clear();
        for (const Ev& e : pt[(size_t)p].ev)
          if (e.k == Write) w[e.off] = p;
      }
    }
    return reads >= 4 && back * 3 > reads;
  }

  bool run(std::vector<std::pair<i64, i64>>& regions) {
    collect();
    if (srcs.empty() && std::none_of(pt.begin(), pt.end(), [](auto& p) { return std::any_of(p.ev.begin(), p.ev.end(), [](auto& e) { return e.k == Touch; }); })) return false;
    if (!atoms()) return false;
    // Belleğe sızmış adresler: sızdıktan sonra ulaşılan her çağrı ve bilinmeyen erişim dokunabilir
    std::vector<int> leaks;
    for (size_t i = 0; i < srcs.size(); i++)
      if (srcs[i].leaked) leaks.push_back((int)i);
    if (!leaks.empty()) {
      const size_t w = (leaks.size() + 63) / 64;
      std::vector<Bits> in(f.bl.size(), Bits(w, 0));
      std::map<int, std::vector<int>> gen;
      for (size_t i = 0; i < leaks.size(); i++) gen[srcs[(size_t)leaks[i]].point].push_back((int)i);
      std::vector<Bits> at(pt.size());
      for (bool ch = true; ch;) {
        ch = false;
        for (int b : rpo) {
          Bits l = in[(size_t)b];
          for (int p = span[(size_t)b].first; p < span[(size_t)b].second; p++) {
            if (pt[(size_t)p].opaque) at[(size_t)p] = l;
            if (auto it = gen.find(p); it != gen.end())
              for (int i : it->second) put(l, i);
          }
          for (int s : f.bl[(size_t)b].succ) ch |= join(in[(size_t)s], l);
        }
      }
      size_t made = 0;
      for (size_t p = 0; p < pt.size(); p++)
        if (!at[p].empty())
          each(at[p], [&](int i) {
            if (made++ < 60000) add((int)p, Touch, nullptr, srcs[(size_t)leaks[(size_t)i]].off, 0, leaks[(size_t)i]);
          });
      if (made > 60000) return false;
    }
    auto step = [&](int p, Bits& l) {
      auto& v = pt[(size_t)p].ev;
      for (Ev& e : v)
        if (e.k == Write || (e.k == Touch && !e.rd && !e.part))
          for (size_t i = 0; i < l.size(); i++) l[i] &= ~e.at[i];
      for (Ev& e : v)
        if (e.k == Read || (e.k == Touch && e.rd)) join(l, e.at);
    };
    std::vector<Bits> in, un;
    std::vector<std::vector<u8>> told;  // yazma doğrudan okunuyor mu?
    std::map<int, std::vector<i64>> tried;
    std::map<i64, i64> kept;
    std::set<i64> saved;  // çağıranın yazmaçlarının saklandığı yerler
    for (auto& b : f.bl)
      for (Stmt* s : b.st)
        if (!s->dead && s->k == Stmt::Store && s->addr->is(Op::Stack) && s->e->is(Op::Var) && f.vars[(size_t)s->e->var].kind == VK::Entry) saved.insert((i64)s->addr->val);
    const bool lazy = unoptimized();
    const size_t n = atom.size();
    for (int turn = 0;; turn++) {
      // Doğrudan erişimlere göre canlılık: hangi yazma doğrudan okunuyor?
      for (auto& p : pt)
        for (Ev& e : p.ev) {
          i64 end = e.off + std::max(e.size, 1);
          if (e.k == Keep) continue;
          if (e.k == Touch) {
            if (auto it = need.find(e.off); it != need.end()) end = std::max(end, it->second);
            if (auto it = least.find(e.off); it != least.end() && !e.size) end = std::max(end, it->second);
            if (auto it = chain.find(e.off); it != chain.end() && !e.size) end = std::max(end, it->second.second);
          }
          e.at = range(e.off, end);
        }
      in = backward(step);
      // Her yazma okunuyor mu; sınırı belirsiz dokunuşlarda sonrasında ne canlı?
      told.assign(pt.size(), {});
      std::vector<Bits> after(pt.size());
      for (int b : rpo) {
        Bits l = none();
        for (int s : f.bl[(size_t)b].succ) join(l, in[(size_t)s]);
        for (int p = span[(size_t)b].second; p-- > span[(size_t)b].first;) {
          auto& v = pt[(size_t)p].ev;
          bool open = false;
          for (Ev& e : v) {
            bool t = false;
            if (e.k == Write)
              for (size_t i = 0; i < l.size(); i++) t |= (e.at[i] & l[i]) != 0;
            told[(size_t)p].push_back(t);
            open |= e.k == Touch && !e.size;
          }
          if (open) after[(size_t)p] = l;
          step(p, l);
        }
      }
      // Karşılıksız (doğrudan okunmayan) yazmalar: ancak adresi alınan nesnenin alanı olabilirler
      un.assign(f.bl.size(), none());
      Bits covered = none();
      for (auto& p : pt)
        for (Ev& e : p.ev)
          if (e.k != Write && !e.at.empty()) join(covered, e.at);
      std::map<int, i64> loose;  // hiçbir nesneye girmeyen yazma -> altındaki boyu belirsiz en yakın nesne
      std::vector<std::vector<Bits>> ext(pt.size());
      for (int round = 0; round < 30; round++) {
        bool ch = false;
        for (int b : rpo) {
          Bits u = un[(size_t)b];
          for (int p = span[(size_t)b].first; p < span[(size_t)b].second; p++) {
            auto& v = pt[(size_t)p].ev;
            if (ext[(size_t)p].size() != v.size()) ext[(size_t)p].assign(v.size(), {});
            for (size_t i = 0; i < v.size(); i++) {
              Ev& e = v[i];
              if (e.k != Touch || e.size) continue;
              Bits r = range(e.off, limit(e.off));
              for (size_t q = 0; q < r.size(); q++) r[q] &= u[q] | after[(size_t)p][q];
              join(r, e.at);
              join(covered, r);
              if (!lazy)
                for (int a = atomAt(e.off); a >= 0 && a < (int)n && atom[(size_t)a].first - e.off < 0x1000; a++)
                  if (has(u, a) && atom[(size_t)a].first >= limit(e.off)) {
                    auto [it, fr] = loose.try_emplace(a, e.off);
                    it->second = std::max(it->second, e.off);
                  }
              ext[(size_t)p][i] = std::move(r);
            }
            for (size_t i = 0; i < v.size(); i++)
              if (v[i].k == Write)
                each(v[i].at, [&](int a) {
                  if (told[(size_t)p][i]) cut(u, a);
                  else put(u, a);
                });
          }
          for (int s : f.bl[(size_t)b].succ) ch |= join(un[(size_t)s], u);
        }
        if (!ch) break;
      }
      for (size_t p = 0; p < pt.size(); p++)
        for (size_t i = 0; i < pt[p].ev.size() && i < ext[p].size(); i++)
          if (!ext[p][i].empty()) pt[p].ev[i].at = std::move(ext[p][i]);
      // Hiç yazılmadan okunan yer, adresi bir çağrıya verilmiş bir nesnenin alanıdır: nesne oraya kadar büyütülür
      if (turn >= 8) break;
      const std::vector<Bits> raw = backward([&](int p, Bits& l) {
        auto& v = pt[(size_t)p].ev;
        for (Ev& e : v)
          if (e.k == Write || e.k == Touch)
            for (size_t i = 0; i < l.size(); i++) l[i] &= ~e.at[i];
        for (Ev& e : v)
          if (e.k == Read) join(l, e.at);
      });
      bool grew = false;
      each(raw[0], [&](int a) {
        const i64 at = atom[(size_t)a].first;
        if (at >= 0) return;
        auto& t = tried[a];
        i64 best = INT64_MIN;
        for (i64 b : bases)
          if (b <= at && b > best && at - b < 0x2000 && std::find(t.begin(), t.end(), b) == t.end()) best = b;
        t.push_back(best == INT64_MIN ? INT64_MAX : best);  // INT64_MAX: aday kalmadı
        grew |= best != INT64_MIN;
      });
      // Hiç okunmayan, hiçbir nesneye de girmeyen yazma kaybolmasın: çağrıya adresi verilen nesnenin alanıdır
      for (auto& [a, b] : loose)
        if (!has(covered, a) && atom[(size_t)a].first < 0 && !saved.count(atom[(size_t)a].first)) grew |= widen(kept, b, atom[(size_t)a].second);
      if (!grew) break;
      need.clear();
      for (auto& [b, end] : kept) widen(need, b, end);
      for (auto& [a, t] : tried)
        if (t.back() != INT64_MAX) widen(need, t.back(), atom[(size_t)a].second);
    }
    in = backward(step);
    // Ömürler
    std::vector<int> first(f.bl.size(), 0);
    std::vector<int> srcNode;
    for (size_t i = 0; i < srcs.size(); i++) srcNode.push_back(node());
    for (int b : rpo) {
      first[(size_t)b] = (int)up.size();
      each(in[(size_t)b], [&](int) { node(); });
    }
    std::vector<int> evNode;
    std::vector<Bits> seen;  // olay düğümü -> o sırada canlı olan parçalar (komşular)
    struct Ref {
      int id;
      const Ev* e;
      int point;
    };
    std::vector<Ref> refs;
    std::vector<int> cur(n, -1);
    std::vector<int> entry;
    for (int b : rpo) {
      std::fill(cur.begin(), cur.end(), -1);
      int q = first[(size_t)b];
      each(in[(size_t)b], [&](int a) {
        if (b == 0) entry.push_back(q);
        cur[(size_t)a] = q++;
      });
      // Noktalardaki canlılık geriye doğru hesaplanır
      std::vector<Bits> lv((size_t)(span[(size_t)b].second - span[(size_t)b].first) + 1);
      Bits l = none();
      for (int s : f.bl[(size_t)b].succ) join(l, in[(size_t)s]);
      for (int p = span[(size_t)b].second; p-- > span[(size_t)b].first;) {
        lv[(size_t)(p - span[(size_t)b].first) + 1] = l;
        step(p, l);
      }
      lv[0] = l;
      Bits u = un[(size_t)b];
      for (int p = span[(size_t)b].first; p < span[(size_t)b].second; p++) {
        auto& v = pt[(size_t)p].ev;
        for (Ev& e : v)
          if (e.k == Keep && e.src < 0)
            if (const int a = atomAt(e.off); a >= 0) e.id = cur[(size_t)a];
        for (int pass = 0; pass < 2; pass++)
          for (Ev& e : v) {
            if ((e.k == Write) != (pass == 1) || e.k == Keep) continue;
            e.id = node();
            Ref r{e.id, &e, p};
            refs.push_back(r);
            Bits live = lv[(size_t)(p - span[(size_t)b].first)];
            join(live, lv[(size_t)(p - span[(size_t)b].first) + 1]);
            seen.push_back(std::move(live));
            // Yalnız yazılan argüman (_Out_): orada duran ve işi bitmiş değer başka bir değişkene aittir
            const bool fresh = e.k == Touch && !e.rd && !e.part && !lazy;
            each(e.at, [&](int a) {
              if (e.k == Write || (fresh && !has(u, a))) {
                cur[(size_t)a] = e.id;
              } else {
                if (cur[(size_t)a] < 0) cur[(size_t)a] = e.id;
                unite(e.id, cur[(size_t)a]);
              }
            });
            if (e.src >= 0) unite(e.id, srcNode[(size_t)e.src]);
          }
        for (size_t i = 0; i < v.size(); i++)
          if (v[i].k == Write)
            each(v[i].at, [&](int a) { told[(size_t)p][i] ? cut(u, a) : put(u, a); });
      }
      for (int s : f.bl[(size_t)b].succ) {
        int k = first[(size_t)s];
        each(in[(size_t)s], [&](int a) {
          if (cur[(size_t)a] >= 0) unite(cur[(size_t)a], k);
          k++;
        });
      }
    }
    // Adresi bir çağrıya verilmiş nesneye sonradan yazılıp hiç okunmayan yer: çağrılan adresi saklamış olabilir
    // (iş parçacığına verilen yapı gibi). Yazma o nesnenin alanı olarak kalır.
    {
      std::set<int> used;
      std::vector<int> opens;  // refs indeksleri
      for (size_t i = 0; i < refs.size(); i++) {
        if (refs[i].e->k != Write) used.insert(find(refs[i].id));
        if (refs[i].e->k == Touch && refs[i].e->hold && opens.size() < 4096) opens.push_back((int)i);
      }
      for (int s : srcNode) used.insert(find(s));
      std::vector<int> lone;
      for (size_t i = 0; i < refs.size(); i++)
        if (refs[i].e->k == Write && !used.count(find(refs[i].id))) lone.push_back((int)i);
      if (!opens.empty() && !lone.empty()) {
        const size_t w = (opens.size() + 63) / 64;
        std::vector<Bits> reach(f.bl.size(), Bits(w, 0));
        std::multimap<int, int> gen;  // nokta -> opens indeksi
        for (size_t i = 0; i < opens.size(); i++) gen.insert({refs[(size_t)opens[i]].point, (int)i});
        std::map<int, Bits> at;
        for (int i : lone) at[refs[(size_t)i].point];
        auto end = [&](const Ev& t) { return t.size ? t.off + t.size : std::max(limit(t.off), t.off + 1); };
        // Aynı yeri kullanan sonraki nesne öncekinin yerini alır
        std::vector<Bits> kill(opens.size(), Bits(w, 0));
        for (size_t i = 0; i < opens.size() && opens.size() < 1500; i++)
          for (size_t j = 0; j < opens.size(); j++) {
            const Ev &x = *refs[(size_t)opens[i]].e, &y = *refs[(size_t)opens[j]].e;
            if (x.off < end(y) && y.off < end(x)) put(kill[i], (int)j);
          }
        for (bool ch = true; ch;) {
          ch = false;
          for (int b : rpo) {
            Bits l = reach[(size_t)b];
            for (int p = span[(size_t)b].first; p < span[(size_t)b].second; p++) {
              if (auto it = at.find(p); it != at.end()) it->second = l;
              for (auto [g, ge] = gen.equal_range(p); g != ge; ++g) {
                for (size_t q = 0; q < l.size(); q++) l[q] &= ~kill[(size_t)g->second][q];
                put(l, g->second);
              }
            }
            for (int s : f.bl[(size_t)b].succ) ch |= join(reach[(size_t)s], l);
          }
        }
        for (int i : lone) {
          int best = -1;
          each(at[refs[(size_t)i].point], [&](int k) {
            const Ev& t = *refs[(size_t)opens[(size_t)k]].e;
            const Ev& e = *refs[(size_t)i].e;
            if (t.off <= e.off && e.off < end(t) && (best < 0 || t.off > refs[(size_t)best].e->off)) best = opens[(size_t)k];
          });
          if (best >= 0) unite(refs[(size_t)i].id, refs[(size_t)best].id);
        }
      }
    }
    // Değişkenler
    struct Web {
      i64 lo = INT64_MAX, hi = INT64_MIN;
      bool mem = false, open = false, entry = false, wide = false;
      int one = 0;  // başındaki tek doğrudan erişimin boyu
      i64 lim = INT64_MAX;
      int frame = -1;
    };
    std::map<int, Web> webs;
    for (size_t i = 0; i < refs.size(); i++) {
      Web& w = webs[find(refs[i].id)];
      const Ev& e = *refs[i].e;
      each(e.at, [&](int a) { w.lo = std::min(w.lo, atom[(size_t)a].first), w.hi = std::max(w.hi, atom[(size_t)a].second); });
      if (e.k == Touch) w.mem = true, w.open |= !e.size, w.wide |= e.wide;
      else if (!e.plain) w.mem = true;  // memcpy / memset: hücrelere bölünemez
    }
    for (size_t i = 0; i < refs.size(); i++) {
      Web& w = webs[find(refs[i].id)];
      const Ev& e = *refs[i].e;
      if (e.plain && e.off == w.lo && e.off + e.size == w.hi && e.size >= 4 && e.size <= 8) w.one = e.size;
    }
    for (size_t i = 0; i < srcs.size(); i++) {
      Web& w = webs[find(srcNode[i])];
      const int a = atomAt(srcs[i].off);
      w.lo = std::min(w.lo, atom[(size_t)a].first), w.hi = std::max(w.hi, atom[(size_t)a].second);
      w.mem = true, w.open |= srcs[i].leaked || srcs[i].open || !srcs[i].used;
    }
    for (int e : entry)
      if (auto it = webs.find(find(e)); it != webs.end()) it->second.entry = true;
    // Boyu belirsiz nesne, aynı anda canlı olan bir sonraki nesneye kadar uzanır
    for (size_t i = 0; i < refs.size(); i++) {
      Web& w = webs[find(refs[i].id)];
      if (!w.open) continue;
      each(seen[i], [&](int a) {
        if (atom[(size_t)a].first >= w.hi) w.lim = std::min(w.lim, atom[(size_t)a].first);
      });
    }
    std::vector<Web*> order;
    for (auto& [r, w] : webs)
      if (w.lo < w.hi) order.push_back(&w);
    std::stable_sort(order.begin(), order.end(), [](Web* a, Web* b) { return a->entry > b->entry; });
    std::vector<std::vector<Web*>> frames;
    for (Web* w : order) {
      for (size_t k = 0; w->frame < 0; k++) {
        if (k == frames.size()) frames.emplace_back();
        bool ok = !(w->entry && k);
        if (!w->entry)
          for (Web* o : frames[k]) ok &= w->hi <= o->lo || o->hi <= w->lo;
        if (ok || w->entry) w->frame = (int)k, frames[k].push_back(w);
      }
    }
    constexpr i64 kStep = 1ll << 24;
    if (frames.size() > 60) return false;
    for (size_t k = 0; k < frames.size(); k++) {
      std::sort(frames[k].begin(), frames[k].end(), [](Web* a, Web* b) { return a->lo < b->lo; });
      for (size_t i = 0; i < frames[k].size(); i++) {
        Web& w = *frames[k][i];
        if (!w.mem) continue;
        i64 hi = w.hi;
        if (w.open && !(w.one && !w.wide)) {
          hi = w.lim;
          if (auto it = std::lower_bound(bounds.begin(), bounds.end(), w.hi); it != bounds.end()) hi = std::min(hi, *it);
          for (size_t j = 0; j < frames[k].size(); j++)
            if (frames[k][j]->lo >= w.hi) hi = std::min(hi, frames[k][j]->lo);
          if (hi == INT64_MAX) hi = w.hi;
          hi = std::max(hi, w.hi);
        }
        const i64 sh = (i64)k * kStep;
        if (!regions.empty() && regions.back().second > w.lo + sh) regions.back().second = std::max(regions.back().second, hi + sh);
        else regions.push_back({w.lo + sh, hi + sh});
      }
    }
#ifdef NESTER_IZLE
    if (const char* g = getenv("NESTER_FN"); g && getenv("NESTER_CERCEVE") && strtoull(g, nullptr, 16) == f.F.va) {
      for (auto& [b, c] : chain) fprintf(stderr, "zincir %llX -> %llX, %llX\n", (long long)b, (long long)c.first, (long long)c.second);
      for (size_t i = 0; i < refs.size(); i++) {
        const Ev& e = *refs[i].e;
        fprintf(stderr, "olay %d nokta %d tur %d yer %lld boy %d kaynak %d oku %d genis %d adim %lld -> ag %d\n", (int)i, refs[i].point, e.k, (long long)e.off, e.size, e.src, e.rd, e.wide, (long long)e.scale, find(refs[i].id));
      }
      for (auto& [r, w] : webs) fprintf(stderr, "ag %d: %lld..%lld bellek %d acik %d sinir %lld cerceve %d\n", r, (long long)w.lo, (long long)w.hi, w.mem, w.open, (long long)w.lim, w.frame);
    }
#endif
    // Adresler yeni yerlerine taşınır
    auto shift = [&](int id) {
      auto it = webs.find(find(id));
      return it == webs.end() || it->second.frame < 0 ? 0 : (i64)it->second.frame * kStep;
    };
    std::unordered_map<E, i64> to;
    std::vector<std::pair<E, std::pair<i64, i64>>> ends;  // dizinin bitiş adresi: (nesne başı, uzaklık)
    for (auto& p : pt)
      for (Ev& e : p.ev) {
        if (!e.node) continue;
        if (e.k == Keep) {
          const int id = e.src >= 0 ? srcNode[(size_t)e.src] : e.id;
          if (id < 0) continue;
          to[e.node] = shift(id);
          const Web& w = webs[find(id)];
          if (w.lo < w.hi && e.off >= w.hi) ends.push_back({e.node, {w.lo + shift(id), e.off - w.lo}});
        } else {
          to[e.node] = shift(e.id);
          if (e.off != (i64)e.node->val) e.node->hi = (u64)(e.off - (i64)e.node->val);  // adres nesnenin dışında: ait olduğu yer
        }
      }
    for (size_t i = 0; i < srcs.size(); i++) to[srcs[i].node] = shift(srcNode[i]);
    for (auto& [e, s] : to) e->val = (u64)((i64)e->val + s);
    for (auto& [e, r] : ends) {
      E b = f.stack(r.first);
      *e = *f.intrin("__end", f.ps, {b, f.c((u64)r.second, f.ps)});
    }
    std::sort(regions.begin(), regions.end());
    return true;
  }
};
}  // namespace

bool splitFrame(Func& f, const std::vector<int>& rpo, std::vector<i64> bounds, std::vector<std::pair<i64, i64>>& regions) {
  std::sort(bounds.begin(), bounds.end());
  const Dom d = dominators(f);
  Splitter s(f, rpo, std::move(bounds), d);
  regions.clear();
  if (s.run(regions)) return true;
  regions.clear();
  return false;
}

}  // namespace nester::ir
