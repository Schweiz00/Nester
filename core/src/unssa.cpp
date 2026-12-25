// Tek atamalı biçimden çıkış: phi'ler atamaya dönüşür, aynı kaynak değişkenin sürümleri canlılıkları çakışmıyorsa
// tek değişkende birleşir.
#include "backend.h"
#include "ssa.h"

namespace nester::ir {
namespace {

struct Leave {
  Func& f;
  Dom dom;

  Stmt* newSet(int dst, E e, u64 va) {
    Stmt* s = new (f.alloc(sizeof(Stmt))) Stmt();
    s->dst = dst, s->e = e, s->va = va;
    return s;
  }
  static bool trivial(E e) { return e->isC() || e->is(Op::Stack); }

  // ---- her kenarın taşıdığı atamalar ----
  struct Copy {
    int dst;
    E src;
  };
  // (blok, öncül sırası) -> atamalar
  std::map<std::pair<int, int>, std::vector<Copy>> edge;

  // Aynı bloğa giden iki dallı if: phi farkı seçime dönüşür
  void doubleEdges() {
    for (size_t bi = 0; bi < f.bl.size(); bi++) {
      Block& b = f.bl[bi];
      if (b.term != Term::If || b.succ[0] != b.succ[1]) continue;
      Block& t = f.bl[(size_t)b.succ[0]];
      std::vector<size_t> at;
      for (size_t q = 0; q < t.pred.size(); q++)
        if (t.pred[q] == (int)bi) at.push_back(q);
      if (at.size() == 2) {
        int c = f.newVar(VK::Temp, 1);
        b.st.push_back(newSet(c, b.cond, b.tva));
        for (Phi& p : t.phi) {
          int x = p.args[at[0]], y = p.args[at[1]];
          if (x == y) continue;
          const int s = f.vars[(size_t)p.dst].size;
          int v = f.newVar(VK::Temp, s);
          auto val = [&](int a) { return a < 0 ? f.undef(s) : simplify(f, f.zx(f.v(a), s)); };
          b.st.push_back(newSet(v, f.sel(f.v(c), val(x), val(y)), b.tva));
          p.args[at[0]] = v;
        }
        t.pred.erase(t.pred.begin() + (ptrdiff_t)at[1]);
        for (Phi& p : t.phi) p.args.erase(p.args.begin() + (ptrdiff_t)at[1]);
      }
      b.term = Term::Goto, b.succ.pop_back(), b.cond = nullptr;
    }
  }

  int ncd(int a, int b) const {
    if (dom.order[(size_t)a] < 0 || dom.order[(size_t)b] < 0) return dom.order[(size_t)a] < 0 ? b : a;  // ulaşılamayan blok
    while (a != b) {
      while (dom.order[(size_t)a] > dom.order[(size_t)b]) a = dom.idom[(size_t)a];
      while (dom.order[(size_t)b] > dom.order[(size_t)a]) b = dom.idom[(size_t)b];
    }
    return a;
  }

  // Sabit gelen phi argümanları: tek kenarsa kenara, birden çok kenarsa ortak baskın bloğun sonuna yazılır
  struct Shared {
    int var, block;
    E val;
  };
  std::vector<Shared> shared;
  void constants() {
    for (size_t v = 0; v < f.vars.size(); v++) f.vars[v].def = nullptr;
    for (int bi : dom.rpo)
      for (Stmt* s : f.bl[(size_t)bi].st)
        if (!s->dead && s->k == Stmt::Set)
          for (int v : {s->dst, s->dst2})
            if (v >= 0) f.vars[(size_t)v].def = s;
    for (int bi : dom.rpo) {
      Block& b = f.bl[(size_t)bi];
      for (Phi& p : b.phi) {
        std::map<int, std::vector<int>> groups;  // sabit tutan değişken -> kenarlar
        for (size_t i = 0; i < p.args.size(); i++) {
          const int a = p.args[i];
          if (a < 0) continue;
          const Stmt* d = f.vars[(size_t)a].def;
          if (d && d->dst == a && d->dst2 < 0 && trivial(d->e)) groups[a].push_back((int)i);
          else if (d && d->dst == a && d->e->is(Op::Undef)) p.args[i] = -1;
        }
        const int size = f.vars[(size_t)p.dst].size;
        for (auto& [a, es] : groups) {
          E val = simplify(f, f.zx(f.clone(f.vars[(size_t)a].def->e), size));
          if (es.size() == 1) {
            edge[{bi, es[0]}].push_back({p.dst, val});
            p.args[(size_t)es[0]] = -1;
            continue;
          }
          int n = b.pred[(size_t)es[0]];
          for (int e : es) n = ncd(n, b.pred[(size_t)e]);
          int t = f.newVar(VK::Temp, size, f.vars[(size_t)p.dst].reg);
          shared.push_back({t, n, val});
          for (int e : es) p.args[(size_t)e] = t;
        }
      }
    }
    for (auto& s : shared) {
      Block& b = f.bl[(size_t)s.block];
      b.st.push_back(newSet(s.var, f.clone(s.val), b.tva));
      f.vars[(size_t)s.var].def = b.st.back(), f.vars[(size_t)s.var].block = s.block;
    }
  }

  // ---- canlılık ve çakışma (yalnız phi'lere karışan değişkenler) ----
  std::vector<int> id, cand;  // değişken -> sıra, sıra -> değişken
  std::vector<std::vector<int>> adj;
  std::vector<int> up;
  std::vector<std::vector<int>> mem;
  int root(int x) {
    while (up[(size_t)x] != x) x = up[(size_t)x] = up[(size_t)up[(size_t)x]];
    return x;
  }
  void interference() {
    id.assign(f.vars.size(), -1);
    auto add = [&](int v) {
      if (v >= 0 && id[(size_t)v] < 0) id[(size_t)v] = (int)cand.size(), cand.push_back(v);
    };
    for (int bi : dom.rpo)
      for (Phi& p : f.bl[(size_t)bi].phi) {
        add(p.dst);
        for (int a : p.args) add(a);
      }
    const size_t n = cand.size(), nb = f.bl.size(), w = (n + 63) / 64;
    adj.resize(n);
    if (!n) return;
    using Row = std::vector<u64>;
    std::vector<Row> gen(nb, Row(w)), kill(nb, Row(w)), in(nb, Row(w)), out(nb, Row(w)), eo(nb, Row(w));
    auto bit = [](Row& r, int i) { r[(size_t)i >> 6] |= 1ull << (i & 63); };
    auto has = [](const Row& r, int i) { return (r[(size_t)i >> 6] >> (i & 63) & 1) != 0; };
    for (int bi : dom.rpo) {
      Block& b = f.bl[(size_t)bi];
      Row &g = gen[(size_t)bi], &k = kill[(size_t)bi];
      auto use = [&](E e) {
        walk(e, [&](E x) {
          if (x->is(Op::Var) && id[(size_t)x->var] >= 0 && !has(k, id[(size_t)x->var])) bit(g, id[(size_t)x->var]);
        });
      };
      for (Phi& p : b.phi) {
        bit(k, id[(size_t)p.dst]);
        for (size_t i = 0; i < p.args.size(); i++)
          if (p.args[i] >= 0) bit(eo[(size_t)b.pred[i]], id[(size_t)p.args[i]]);
      }
      for (Stmt* s : b.st) {
        if (s->dead) continue;
        use(s->e), use(s->addr);
        for (int v : {s->dst, s->dst2})
          if (v >= 0 && id[(size_t)v] >= 0) bit(k, id[(size_t)v]);
      }
      use(b.cond);
    }
    for (bool ch = true; ch;) {
      ch = false;
      for (size_t i = dom.rpo.size(); i--;) {
        const size_t b = (size_t)dom.rpo[i];
        for (size_t q = 0; q < w; q++) {
          u64 o = eo[b][q];
          for (int s : f.bl[b].succ) o |= in[(size_t)s][q];
          u64 v = gen[b][q] | (o & ~kill[b][q]);
          out[b][q] = o;
          if (v != in[b][q]) in[b][q] = v, ch = true;
        }
      }
    }
    std::vector<std::unordered_set<int>> a(n);
    auto clash = [&](int d, const Row& live, int except) {
      for (size_t q = 0; q < w; q++)
        for (u64 m = live[q]; m; m &= m - 1) {
          unsigned long t = 0;
          while (!(m >> t & 1)) t++;
          int x = (int)(q * 64 + t);
          if (x != d && x != except) a[(size_t)d].insert(x), a[(size_t)x].insert(d);
        }
    };
    for (int bi : dom.rpo) {
      Block& b = f.bl[(size_t)bi];
      Row live = out[(size_t)bi];
      auto use = [&](E e) {
        walk(e, [&](E x) {
          if (x->is(Op::Var) && id[(size_t)x->var] >= 0) bit(live, id[(size_t)x->var]);
        });
      };
      use(b.cond);
      for (size_t i = b.st.size(); i--;) {
        Stmt* s = b.st[i];
        if (s->dead) continue;
        for (int v : {s->dst, s->dst2}) {
          if (v < 0 || id[(size_t)v] < 0) continue;
          const int d = id[(size_t)v];
          // "a = b" kopyasında ikisi aynı değeri taşır
          const int same = s->e->is(Op::Var) && s->e->size == f.vars[(size_t)v].size ? id[(size_t)s->e->var] : -1;
          clash(d, live, same);
          live[(size_t)d >> 6] &= ~(1ull << (d & 63));
        }
        use(s->e), use(s->addr);
      }
      // phi hedefleri ve parametreler blok başında birlikte doğar
      for (Phi& p : b.phi) bit(live, id[(size_t)p.dst]);
      for (Phi& p : b.phi) clash(id[(size_t)p.dst], live, -1);
      if (bi == 0)
        for (size_t d = 0; d < n; d++)
          if (f.vars[(size_t)cand[d]].kind == VK::Param || f.vars[(size_t)cand[d]].kind == VK::Entry) clash((int)d, live, -1);
    }
    for (size_t i = 0; i < n; i++) adj[i].assign(a[i].begin(), a[i].end());
  }
  bool join(int va, int vb) {
    int a = root(id[(size_t)va]), b = root(id[(size_t)vb]);
    if (a == b) return true;
    const Var &x = f.vars[(size_t)va], &y = f.vars[(size_t)vb];
    if (x.size != y.size) return false;
    auto xmm = [](const Var& v) { return v.reg >= 16 && v.reg != 32; };
    if (x.reg >= 0 && y.reg >= 0 && xmm(x) != xmm(y)) return false;
    if (mem[(size_t)a].size() < mem[(size_t)b].size()) std::swap(a, b);
    for (int m : mem[(size_t)b])
      for (int q : adj[(size_t)m])
        if (root(q) == a) return false;
    // İki ayrı parametre tek değişken olamaz
    auto params = [&](int c) {
      int k = 0;
      for (int m : mem[(size_t)c]) k += f.vars[(size_t)cand[(size_t)m]].kind == VK::Param || f.vars[(size_t)cand[(size_t)m]].kind == VK::Entry;
      return k;
    };
    if (params(a) && params(b)) return false;
    up[(size_t)b] = a;
    mem[(size_t)a].insert(mem[(size_t)a].end(), mem[(size_t)b].begin(), mem[(size_t)b].end());
    mem[(size_t)b].clear();
    return true;
  }

  void coalesce() {
    const size_t n = cand.size();
    up.resize(n), mem.resize(n);
    for (size_t i = 0; i < n; i++) up[i] = (int)i, mem[i] = {(int)i};
    std::set<int> sh;
    for (auto& s : shared) sh.insert(s.var);
    // Önce döngü başlıklarının geri kenarları (sayaç artışları), sonra diğerleri
    for (int pass = 0; pass < 2; pass++)
      for (int bi : dom.rpo) {
        Block& b = f.bl[(size_t)bi];
        for (Phi& p : b.phi)
          for (size_t i = 0; i < p.args.size(); i++) {
            const int a = p.args[i];
            if (a < 0) continue;
            const bool back = dom.dominates(bi, b.pred[i]);
            if (back != (pass == 0)) continue;
            join(p.dst, a);
          }
      }
    // Birleşemeyen ortak sabitler her kenarda ayrı yazılır
    for (int bi : dom.rpo) {
      Block& b = f.bl[(size_t)bi];
      for (Phi& p : b.phi)
        for (size_t i = 0; i < p.args.size(); i++) {
          const int a = p.args[i];
          if (a < 0 || root(id[(size_t)a]) == root(id[(size_t)p.dst])) continue;
          if (sh.count(a)) {
            for (auto& s : shared)
              if (s.var == a) edge[{bi, (int)i}].push_back({p.dst, f.clone(s.val)});
          } else {
            edge[{bi, (int)i}].push_back({p.dst, f.v(a)});
          }
        }
    }
  }

  int rep(int v) {
    if (v < 0 || (size_t)v >= id.size() || id[(size_t)v] < 0) return v;
    return repOf[(size_t)root(id[(size_t)v])];
  }
  std::vector<int> repOf;
  void representatives() {
    repOf.assign(cand.size(), -1);
    for (size_t c = 0; c < cand.size(); c++) {
      if (root((int)c) != (int)c) continue;
      int best = -1;
      for (int m : mem[c]) {
        const int v = cand[(size_t)m];
        const bool pv = f.vars[(size_t)v].kind == VK::Param || f.vars[(size_t)v].kind == VK::Entry;
        if (best < 0 || pv || (v < best && f.vars[(size_t)best].kind != VK::Param && f.vars[(size_t)best].kind != VK::Entry)) best = v;
      }
      repOf[c] = best;
      for (int m : mem[c])  // birleşen sürümler: kaynağı yığın olan değişken "yerel değişken" sayılır
        if (f.vars[(size_t)cand[(size_t)m]].kind == VK::Slot && f.vars[(size_t)best].kind == VK::Temp) f.vars[(size_t)best].kind = VK::Slot, f.vars[(size_t)best].slot = f.vars[(size_t)cand[(size_t)m]].slot;
    }
  }
  void rename(E e) {
    walk(e, [&](E x) {
      if (x->is(Op::Var)) x->var = rep(x->var);
    });
  }

  // Koşut atamaları sıraya dizer
  void sequence(std::vector<Copy> c, std::vector<Stmt*>& out, u64 va) {
    std::erase_if(c, [](const Copy& x) { return x.src->is(Op::Var) && x.src->var == x.dst; });
    auto uses = [](E e, int v) {
      bool h = false;
      walk(e, [&](E x) { h |= x->is(Op::Var) && x->var == v; });
      return h;
    };
    while (!c.empty()) {
      size_t i = 0;
      for (; i < c.size(); i++) {
        bool busy = false;
        for (size_t j = 0; j < c.size(); j++) busy |= j != i && uses(c[j].src, c[i].dst);
        if (!busy) break;
      }
      if (i == c.size()) {  // çember: eski değer geçiciye alınır
        i = 0;
        const int d = c[0].dst, t = f.newVar(VK::Temp, f.vars[(size_t)d].size, f.vars[(size_t)d].reg);
        out.push_back(newSet(t, f.v(d), va));
        for (size_t j = 1; j < c.size(); j++)
          walk(c[j].src, [&](E x) {
            if (x->is(Op::Var) && x->var == d) x->var = t;
          });
      }
      out.push_back(newSet(c[i].dst, c[i].src, va));
      c.erase(c.begin() + (ptrdiff_t)i);
    }
  }

  void insertCopies() {
    // Kenar atamalarını temsilcilere indirge
    std::map<std::pair<int, int>, std::vector<Copy>> by;  // (öncül, blok) -> atamalar
    for (auto& [k, v] : edge) {
      const int p = f.bl[(size_t)k.first].pred[(size_t)k.second];
      std::map<int, E> last;
      for (Copy& c : v) {
        const int d = rep(c.dst);
        rename(c.src);
        const int s = f.vars[(size_t)d].size;
        if (c.src->size != s) c.src = simplify(f, c.src->size > s ? f.ext(c.src, 0, s) : f.zx(c.src, s));
        if (c.src->is(Op::Var) && c.src->var == d) continue;
        last[d] = c.src;
      }
      for (auto& [d, e] : last) by[{p, k.first}].push_back({d, e});
    }
    // Öncülün bütün çıkışlarında aynı atama varsa öncülün sonuna alınır
    for (int bi : dom.rpo) {
      Block& b = f.bl[(size_t)bi];
      if (b.succ.size() < 2) continue;
      auto it = by.find({bi, b.succ[0]});
      if (it == by.end()) continue;
      std::vector<Copy> first = it->second;
      for (Copy& c : first) {
        if (!trivial(c.src)) continue;
        bool all = true, read = false;
        for (int s : b.succ) {
          auto q = by.find({bi, s});
          bool hit = false;
          if (q != by.end())
            for (Copy& x : q->second) hit |= x.dst == c.dst && sameExpr(x.src, c.src);
          all &= hit;
          // Aynı kenardaki başka atamalar eski değeri okuyorsa taşınamaz
          if (q != by.end())
            for (Copy& x : q->second) walk(x.src, [&](E y) { read |= y->is(Op::Var) && y->var == c.dst; });
        }
        walk(b.cond, [&](E y) { read |= y->is(Op::Var) && y->var == c.dst; });
        if (!all || read) continue;
        for (int s : b.succ) std::erase_if(by[{bi, s}], [&](const Copy& x) { return x.dst == c.dst; });
        b.st.push_back(newSet(c.dst, f.clone(c.src), b.tva));
      }
    }
    for (auto& [k, v] : by) {
      if (v.empty()) continue;
      auto [p, b] = k;
      std::vector<Stmt*> seq;
      sequence(v, seq, f.bl[(size_t)p].tva);
      if (f.bl[(size_t)p].succ.size() == 1) {
        auto& st = f.bl[(size_t)p].st;
        st.insert(st.end(), seq.begin(), seq.end());
      } else if (f.bl[(size_t)b].pred.size() == 1) {
        auto& st = f.bl[(size_t)b].st;
        st.insert(st.begin(), seq.begin(), seq.end());
      } else {
        Block n;
        n.va = n.tva = f.bl[(size_t)p].tva;
        n.st = seq, n.term = Term::Goto, n.succ = {b};
        const int ni = (int)f.bl.size();
        f.bl.push_back(std::move(n));
        for (int& s : f.bl[(size_t)p].succ)
          if (s == b) s = ni;
      }
    }
  }

  void run() {
    doubleEdges();
    dom = dominators(f);
    constants();
    interference();
    coalesce();
    representatives();
    for (int bi : dom.rpo) {
      Block& b = f.bl[(size_t)bi];
      for (Stmt* s : b.st) {
        rename(s->e), rename(s->addr);
        s->dst = rep(s->dst), s->dst2 = rep(s->dst2);
      }
      rename(b.cond);
    }
    // Parametrenin değeri başka bir temsilciye geçtiyse girişte kopyalanır
    std::vector<Stmt*> head;
    insertCopies();
    for (size_t i = 0; i < f.paramVars.size(); i++) f.paramVars[i] = rep(f.paramVars[i]);
    for (auto& b : f.bl) b.phi.clear();
    rebuildPreds(f);
    cleanup();
  }

  // Kendine atama, okunmayan atama
  void cleanup() {
    for (bool ch = true; ch;) {
      ch = false;
      for (auto& v : f.vars) v.uses = 0;
      auto use = [&](E e) {
        walk(e, [&](E x) {
          if (x->is(Op::Var)) f.vars[(size_t)x->var].uses++;
        });
      };
      for (auto& b : f.bl) {
        for (Stmt* s : b.st) use(s->e), use(s->addr);
        use(b.cond);
      }
      for (auto& b : f.bl)
        for (Stmt* s : b.st) {
          if (s->k != Stmt::Set) continue;
          if (s->dst2 >= 0 && !f.vars[(size_t)s->dst2].uses) s->dst2 = -1, ch = true;
          if (s->e->is(Op::Var) && s->e->var == s->dst) s->dead = true, ch = true;
          else if (s->dst >= 0 && !f.vars[(size_t)s->dst].uses) {
            if (hasEffect(s->e)) {
              if (s->dst2 < 0) s->k = Stmt::Eval, s->dst = -1, ch = true;
            } else {
              s->dead = true, ch = true;
            }
          }
        }
      for (auto& b : f.bl) std::erase_if(b.st, [](Stmt* s) { return s->dead; });
    }
  }
};
}  // namespace

void leaveSSA(Func& f) { Leave{f, {}}.run(); }

}  // namespace nester::ir
