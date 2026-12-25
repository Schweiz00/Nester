// Akış grafiğini if / döngü / switch ağacına çevirir. Baskınlık ağacı üzerinde yürür: birden çok yerden gelinen
// bloklar, kendilerini baskılayan bloğun kodundan sonra yazılır; kalan atlamalar goto olur.
#include "backend.h"

namespace nester::ir {
namespace {

struct Structurer {
  Func& f;
  std::vector<std::unique_ptr<Node>>& pool;
  Dom dom;
  struct LoopInfo {
    int head = -1, parent = -1;
    std::vector<int> body;     // blok listesi (kendi başlığı dahil)
    std::vector<int> latches;  // geri kenar kaynakları
    std::vector<int> outs;     // döngüden sonra yazılacak bloklar (rpo sırasında)
    int step = -1;             // "continue" ile gidilen ortak artış bloğu
  };
  std::vector<LoopInfo> loops;
  std::vector<int> loopAt;  // blok -> başlığı olduğu döngü
  std::vector<int> inner;   // blok -> içinde bulunduğu en içteki döngü
  std::vector<int> fwd;     // ileri öncül sayısı
  std::vector<u8> outOf;    // döngü sonrasına ayrılan blok
  std::vector<u8> placed, wanted;
  int gotos = 0;

  Node* mk(Node::K k, u64 va = 0) {
    pool.push_back(std::make_unique<Node>());
    Node* n = pool.back().get();
    n->k = k, n->va = va;
    return n;
  }
  E lnot(E e) { return simplify(f, f.un(Op::LNot, 1, e)); }

  bool inLoop(int l, int b) const {
    for (int x = inner[(size_t)b]; x >= 0; x = loops[(size_t)x].parent)
      if (x == l) return true;
    return false;
  }

  void findLoops() {
    const size_t n = f.bl.size();
    loopAt.assign(n, -1), inner.assign(n, -1), fwd.assign(n, 0), outOf.assign(n, 0), placed.assign(n, 0), wanted.assign(n, 0);
    for (int b : dom.rpo)
      for (int s : f.bl[(size_t)b].succ) {
        if (dom.dominates(s, b)) {
          if (loopAt[(size_t)s] < 0) {
            loopAt[(size_t)s] = (int)loops.size();
            LoopInfo l;
            l.head = s;
            loops.push_back(l);
          }
          loops[(size_t)loopAt[(size_t)s]].latches.push_back(b);
        } else {
          fwd[(size_t)s]++;
        }
      }
    // Dıştan içe (rpo sırası): iç döngü sonra işlenir ve üstüne yazar
    std::sort(loops.begin(), loops.end(), [&](auto& a, auto& b) { return dom.order[(size_t)a.head] < dom.order[(size_t)b.head]; });
    for (size_t i = 0; i < loops.size(); i++) {
      LoopInfo& l = loops[i];
      loopAt[(size_t)l.head] = (int)i;
      l.parent = inner[(size_t)l.head];
      std::vector<u8> in(n, 0);
      std::vector<int> work = l.latches;
      in[(size_t)l.head] = 1;
      while (!work.empty()) {
        int b = work.back();
        work.pop_back();
        if (in[(size_t)b]) continue;
        in[(size_t)b] = 1;
        for (int p : f.bl[(size_t)b].pred)
          if (dom.order[(size_t)p] >= 0 && !in[(size_t)p]) work.push_back(p);
      }
      for (size_t b = 0; b < n; b++)
        if (in[b]) l.body.push_back((int)b), inner[b] = (int)i;
    }
  }

  bool merge(int b) const { return fwd[(size_t)b] >= 2; }
  // Kısa "return" bloğu: goto yerine kopyalanabilir
  bool copyable(int b) const {
    const Block& k = f.bl[(size_t)b];
    if (k.term != Term::Ret && k.term != Term::Stop) return false;
    int n = k.cond ? countNodes(k.cond, 30) : 0;
    if (k.cond && hasEffect(k.cond)) return false;
    for (Stmt* s : k.st) {
      if (s->k == Stmt::Store) n += 8;
      n += countNodes(s->e, 30) + (hasEffect(s->e) ? 6 : 0);
    }
    return k.st.size() <= 3 && n <= 14;
  }
  // Bloktan başlayan alt ağaç hep dönüyor / çıkıyor mu?
  bool terminal(int b, int depth = 0) const {
    const Block& k = f.bl[(size_t)b];
    if (k.term == Term::Ret || k.term == Term::Stop) return true;
    if (depth > 8 || k.succ.empty()) return false;
    for (int s : k.succ)
      if (dom.idom[(size_t)s] != b || s == b || !terminal(s, depth + 1)) return false;
    return true;
  }

  // Döngü çıkışları: hangi bloklar döngüden sonra yazılacak?
  void chooseExits(int li, int next) {
    LoopInfo& l = loops[(size_t)li];
    std::vector<int> ex;  // çıkış hedefleri
    for (int b : l.body)
      for (int s : f.bl[(size_t)b].succ)
        if (!inLoop(li, s) && std::find(ex.begin(), ex.end(), s) == ex.end()) ex.push_back(s);
    std::vector<int> outs;
    for (int b : l.body)
      for (int k : dom.kids[(size_t)b])
        if (!inLoop(li, k) && merge(k)) outs.push_back(k);
    if (outs.empty()) {
      bool toNext = std::find(ex.begin(), ex.end(), next) != ex.end();
      int best = -1, score = -1;
      for (int e : ex) {
        if (merge(e) || dom.order[(size_t)e] < 0 || !inLoop(li, dom.idom[(size_t)e])) continue;
        const int from = dom.idom[(size_t)e];
        const bool head = from == l.head, latch = std::find(l.latches.begin(), l.latches.end(), from) != l.latches.end();
        const bool term = terminal(e);
        int s = (term ? 0 : 8) + (head ? 5 : 0) + (latch ? 4 : 0);
        if (ex.size() == 1) s += 20;
        else if (term && !head && !latch) s = 1;
        if (s > score) score = s, best = e;
      }
      if (best >= 0 && !(toNext && ex.size() > 1)) outs.push_back(best);
    }
    std::sort(outs.begin(), outs.end(), [&](int a, int b) { return dom.order[(size_t)a] < dom.order[(size_t)b]; });
    for (int o : outs) outOf[(size_t)o] = 1;
    l.outs = outs;
    // Ortak artış bloğu: tek geri kenar kaynağı, birden çok yerden geliniyor, içinde yalnız atama var
    if (l.latches.size() == 1 && l.latches[0] != l.head) {
      int t = l.latches[0];
      const Block& k = f.bl[(size_t)t];
      bool ok = k.term == Term::Goto && merge(t) && k.st.size() <= 3 && !k.st.empty();
      for (Stmt* s : k.st) ok &= s->k == Stmt::Set && !hasEffect(s->e) && s->dst2 < 0;
      if (ok && inner[(size_t)t] == li) l.step = t;
    }
  }

  struct Ctx {
    int next, brk, cont;
  };

  void code(int x, Seq& out) {
    for (Stmt* s : f.bl[(size_t)x].st) {
      if (s->dead) continue;
      Node* n = mk(Node::Code, s->va);
      n->st = s;
      out.push_back(n);
    }
  }
  Stmt* copyStmt(const Stmt* s) {
    Stmt* c = new (f.alloc(sizeof(Stmt))) Stmt(*s);
    if (c->e) c->e = f.clone(c->e);
    if (c->addr) c->addr = f.clone(c->addr);
    return c;
  }

  void branch(int t, int from, const Ctx& c, Seq& out) {
    const u64 va = f.bl[(size_t)from].tva;
    if (t == c.next) return;
    if (t == c.brk) return out.push_back(mk(Node::Break, va));
    if (t == c.cont) return out.push_back(mk(Node::Continue, va));
    if (dom.idom[(size_t)t] == from && !merge(t) && !outOf[(size_t)t] && !placed[(size_t)t] && !dom.dominates(t, from)) return tree(t, c, out);
    if (copyable(t)) {
      for (Stmt* s : f.bl[(size_t)t].st) {
        Node* n = mk(Node::Code, s->va);
        n->st = copyStmt(s);
        out.push_back(n);
      }
      const Block& k = f.bl[(size_t)t];
      Node* r = mk(k.term == Term::Ret ? Node::Return : Node::Stop, k.tva);
      if (k.cond) r->cond = f.clone(k.cond);
      out.push_back(r);
      return;
    }
    Node* g = mk(Node::Goto, va);
    g->label = t;
    wanted[(size_t)t] = 1;
    out.push_back(g);
  }

  void switchNode(int x, const Ctx& c, std::vector<int>& after, Seq& out) {
    const Block& b = f.bl[(size_t)x];
    auto isCase = [&](int t) { return std::find(b.succ.begin(), b.succ.end(), t) != b.succ.end(); };
    // after: x'in altındaki birleşme blokları. Case hedefi olanlar switch'in içine girebilir.
    std::vector<int> inside, rest;
    for (int m : after) (isCase(m) ? inside : rest).push_back(m);
    int follow = rest.empty() ? -1 : rest[0];
    if (follow < 0 && !inside.empty()) {
      // Hepsi case hedefi: birden çok case'in aktığı ya da default olan blok switch'ten sonrasıdır
      const int m = inside.back();
      const bool dflt = b.dflt >= 0 && b.succ[(size_t)b.dflt] == m;
      if (fwd[(size_t)m] >= 3 || dflt) follow = m, rest.push_back(m), inside.pop_back();
    }
    Node* n = mk(Node::Switch, b.tva);
    n->cond = b.cond;
    // Hedef -> değerler
    std::vector<int> order = b.succ;
    std::map<int, std::vector<i64>> vals;
    for (auto& [v, i] : b.cases) vals[b.succ[(size_t)i]].push_back(v);
    const int dt = b.dflt >= 0 ? b.succ[(size_t)b.dflt] : -1;
    auto first = [&](int t) { return vals[t].empty() ? INT64_MAX : *std::min_element(vals[t].begin(), vals[t].end()); };
    std::stable_sort(order.begin(), order.end(), [&](int p, int q) { return first(p) < first(q); });
    // Alt case'e akan case hemen onun önüne gelir
    std::vector<int> seq;
    std::set<int> used;
    auto flowsTo = [&](int a, int t) {  // a'nın alt ağacından t'ye kenar var mı?
      for (int p : f.bl[(size_t)t].pred)
        if (p != x && dom.order[(size_t)p] >= 0 && dom.dominates(a, p)) return true;
      return false;
    };
    for (int t : order) {
      if (used.count(t)) continue;
      if (std::find(inside.begin(), inside.end(), t) != inside.end()) {
        bool later = false;  // kendisine akan ve henüz yazılmamış bir case varsa onu bekler
        for (int a : order) later |= a != t && !used.count(a) && flowsTo(a, t);
        if (later) continue;
      }
      int q = t;
      while (q >= 0) {
        used.insert(q), seq.push_back(q);
        int nx = -1;
        for (int i : inside)
          if (!used.count(i) && flowsTo(q, i)) { nx = i; break; }
        q = nx;
      }
    }
    for (int t : order)
      if (!used.count(t)) used.insert(t), seq.push_back(t);
    const int brk = follow >= 0 ? follow : c.next;
    for (size_t i = 0; i < seq.size(); i++) {
      const int t = seq[i];
      if (t == brk && t != dt && dt < 0) continue;  // boş case
      if (t == brk && t == dt) continue;            // default: switch'ten sonrası
      Node::Case k;
      k.values = vals[t], k.dflt = t == dt;
      const int nx = i + 1 < seq.size() ? seq[i + 1] : -1;
      const bool fall = nx >= 0 && nx != brk && std::find(inside.begin(), inside.end(), nx) != inside.end();
      Ctx in{fall ? nx : -2, brk, c.cont};
      if (t == brk) {
        k.body.push_back(mk(Node::Break, b.tva));
      } else if (std::find(inside.begin(), inside.end(), t) != inside.end()) {
        if (placed[(size_t)t]) branch(t, x, in, k.body);
        else tree(t, in, k.body);
      } else {
        branch(t, x, in, k.body);
      }
      n->cases.push_back(std::move(k));
    }
    out.push_back(n);
    after = rest;
    for (int i : inside)
      if (!placed[(size_t)i]) after.push_back(i);
  }

  // x bloğu ve baskıladığı bloklar
  void node(int x, const Ctx& c, Seq& out) {
    Block& b = f.bl[(size_t)x];
    code(x, out);
    std::vector<int> after;
    for (int k : dom.kids[(size_t)x])
      if (merge(k) && !outOf[(size_t)k]) after.push_back(k);
    std::sort(after.begin(), after.end(), [&](int p, int q) { return dom.order[(size_t)p] < dom.order[(size_t)q]; });
    Ctx t = c;
    if (!after.empty()) t.next = after[0];
    switch (b.term) {
      case Term::Goto: branch(b.succ[0], x, t, out); break;
      case Term::If: {
        Node* n = mk(Node::If, b.tva);
        n->cond = b.cond;
        branch(b.succ[0], x, t, n->a);
        branch(b.succ[1], x, t, n->b);
        out.push_back(n);
        break;
      }
      case Term::Switch: switchNode(x, c, after, out); break;
      case Term::Ret: {
        Node* n = mk(Node::Return, b.tva);
        n->cond = b.cond;
        out.push_back(n);
        break;
      }
      case Term::Stop: out.push_back(mk(Node::Stop, b.tva)); break;
    }
    for (size_t i = 0; i < after.size(); i++) {
      if (placed[(size_t)after[i]]) continue;
      Ctx m = c;
      if (i + 1 < after.size()) m.next = after[i + 1];
      tree(after[i], m, out);
    }
  }

  void tree(int x, const Ctx& c, Seq& out) {
    placed[(size_t)x] = 1;
    Node* lb = mk(Node::Label, f.bl[(size_t)x].va);
    lb->label = x;
    out.push_back(lb);
    const int li = loopAt[(size_t)x];
    if (li < 0) return node(x, c, out);
    chooseExits(li, c.next);
    const std::vector<int> outs = loops[(size_t)li].outs;
    const int step = loops[(size_t)li].step;
    Node* n = mk(Node::Loop, f.bl[(size_t)x].va);
    if (step >= 0) outOf[(size_t)step] = 1, placed[(size_t)step] = 1;
    Ctx in{step >= 0 ? step : x, outs.empty() ? c.next : outs[0], step >= 0 ? step : x};
    node(x, in, n->a);
    if (step >= 0) {
      Node* sl = mk(Node::Label, f.bl[(size_t)step].va);
      sl->label = step;
      if (wanted[(size_t)step]) n->a.push_back(sl);
      code(step, n->b);
    }
    out.push_back(n);
    for (size_t i = 0; i < outs.size(); i++) {
      if (placed[(size_t)outs[i]]) continue;
      Ctx m = c;
      if (i + 1 < outs.size()) m.next = outs[i + 1];
      tree(outs[i], m, out);
    }
  }

  // ---------------------------------------------------------------- ağaç sadeleştirme
  static bool ends(const Seq& s) {  // akış buradan aşağı düşmez
    for (size_t i = s.size(); i--;) {
      const Node* n = s[i];
      switch (n->k) {
        case Node::Break: case Node::Continue: case Node::Goto: case Node::Return: case Node::Stop: return true;
        case Node::If: return !n->a.empty() && !n->b.empty() && ends(n->a) && ends(n->b);
        case Node::Loop: return n->form == 'i' && !hasBreak(n->a);
        default: return false;
      }
    }
    return false;
  }
  static bool hasBreak(const Seq& s) {  // bu döngüyü kıran break
    for (const Node* n : s) {
      if (n->k == Node::Break) return true;
      if (n->k == Node::If && (hasBreak(n->a) || hasBreak(n->b))) return true;
    }
    return false;
  }
  static bool hasContinue(const Seq& s) {
    for (const Node* n : s) {
      if (n->k == Node::Continue) return true;
      if (n->k == Node::If && (hasContinue(n->a) || hasContinue(n->b))) return true;
      if (n->k == Node::Switch)
        for (auto& c : n->cases)
          if (hasContinue(c.body)) return true;
    }
    return false;
  }
  static size_t weight(const Seq& s) {
    size_t w = 0;
    for (const Node* n : s) {
      if (n->k != Node::Label) w++;
      w += weight(n->a) + weight(n->b);
      for (auto& c : n->cases) w += weight(c.body);
    }
    return w;
  }
  void labels(const Seq& s) {
    for (const Node* n : s) {
      if (n->k == Node::Goto) wanted[(size_t)n->label] = 1, gotos++;
      labels(n->a), labels(n->b);
      for (auto& c : n->cases) labels(c.body);
    }
  }
  // "x = e; return x;" -> "return e;"
  bool foldReturn(Seq& s) {
    bool ch = false;
    for (size_t i = 0; i + 1 < s.size(); i++) {
      Node *a = s[i], *r = s[i + 1];
      if (a->k != Node::Code || r->k != Node::Return || !r->cond || a->st->k != Stmt::Set || a->st->dst2 >= 0 || a->st->e->is(Op::Result)) continue;
      const int v = a->st->dst;
      int n = 0;
      walk(r->cond, [&](E e) { n += e->is(Op::Var) && e->var == v; });
      if (n != 1 || a->st->e->size != f.vars[(size_t)v].size) continue;
      // Çağrı içeren atama yalnız dönüş ifadesi başka bir şey okumuyorsa taşınır
      if (!pure(a->st->e) && !(r->cond->is(Op::Var) || (r->cond->n == 1 && r->cond->k[0]->is(Op::Var)))) continue;
      E val = a->st->e;
      std::function<E(E)> sub = [&](E e) -> E {
        if (e->is(Op::Var) && e->var == v) return val;
        for (u32 q = 0; q < e->n; q++) e->k[q] = sub(e->k[q]);
        return fold(f, e);
      };
      r->cond = sub(r->cond);
      r->va = a->va ? a->va : r->va;
      s.erase(s.begin() + (ptrdiff_t)i);
      ch = true;
      i = i ? i - 2 : (size_t)-1;
    }
    return ch;
  }

  bool tidy(Seq& s, bool loopBody, bool caseBody) {
    bool ch = false;
    for (size_t i = 0; i < s.size(); i++) {
      Node* n = s[i];
      ch |= tidy(n->a, n->k == Node::Loop, false);
      ch |= tidy(n->b, false, false);
      for (auto& c : n->cases) ch |= tidy(c.body, false, true);
      if (n->k == Node::Label && !wanted[(size_t)n->label]) {
        s.erase(s.begin() + (ptrdiff_t)i), i--, ch = true;
        continue;
      }
      if (n->k == Node::Goto && i + 1 < s.size() && s[i + 1]->k == Node::Label && s[i + 1]->label == n->label) {
        s.erase(s.begin() + (ptrdiff_t)i), i--, ch = true;
        continue;
      }
      // Sondan sonra gelen, etiketi olmayan kod
      if ((n->k == Node::Break || n->k == Node::Continue || n->k == Node::Goto || n->k == Node::Return || n->k == Node::Stop) && i + 1 < s.size() && s[i + 1]->k != Node::Label) {
        size_t j = i + 1;
        while (j < s.size() && s[j]->k != Node::Label && !anyLabel(s[j])) j++;
        if (j > i + 1) s.erase(s.begin() + (ptrdiff_t)i + 1, s.begin() + (ptrdiff_t)j), ch = true;
      }
      if (n->k == Node::If) {
        if (n->a.empty() && n->b.empty()) {
          if (pure(n->cond)) s.erase(s.begin() + (ptrdiff_t)i), i--;
          else {
            Stmt* st = new (f.alloc(sizeof(Stmt))) Stmt();
            st->k = Stmt::Eval, st->e = n->cond, st->va = n->va;
            n->k = Node::Code, n->st = st, n->cond = nullptr;
          }
          ch = true;
          continue;
        }
        if (n->a.empty()) std::swap(n->a, n->b), n->cond = lnot(n->cond), ch = true;
        if (!n->b.empty()) {
          const bool ea = ends(n->a), eb = ends(n->b);
          bool flip = false, flat = false;
          if (ea && eb) {
            // Kısa olan içeride kalır
            flat = true, flip = weight(n->b) < weight(n->a) && !(n->a.size() == 1 && n->a[0]->k == Node::Break);
          } else if (ea) {
            flat = true;
          } else if (eb) {
            flat = flip = true;
          }
          if (flat) {
            if (flip) std::swap(n->a, n->b), n->cond = lnot(n->cond);
            Seq tail = std::move(n->b);
            n->b.clear();
            s.insert(s.begin() + (ptrdiff_t)i + 1, tail.begin(), tail.end());
            ch = true;
          }
        }
        // if (a) { if (b) X }  ->  if (a && b) X
        if (n->b.empty() && n->a.size() == 1 && n->a[0]->k == Node::If && n->a[0]->b.empty() && countNodes(n->cond, 40) + countNodes(n->a[0]->cond, 40) < 40) {
          Node* m = n->a[0];
          n->cond = simplify(f, f.bin(Op::LAnd, 1, n->cond, m->cond));
          n->a = std::move(m->a);
          ch = true;
        }
      }
      // Aynı koşulla ardışık iki "if (..) goto/return" birleşimi yapılmaz: okunurluğu bozuyor
    }
    ch |= foldReturn(s);
    // Döngü gövdesinin sonundaki gereksiz continue, case sonundaki gereksiz akış
    if (loopBody && !s.empty() && s.back()->k == Node::Continue) s.pop_back(), ch = true;
    // Gövdenin sonunda: if (c) { A; continue; } B  ->  if (c) A else B
    if (loopBody) ch |= dropTailContinue(s);
    (void)caseBody;
    return ch;
  }
  static bool anyLabel(const Node* n) {
    auto in = [](const Seq& s) {
      for (const Node* x : s)
        if (x->k == Node::Label || anyLabel(x)) return true;
      return false;
    };
    if (in(n->a) || in(n->b)) return true;
    for (auto& c : n->cases)
      if (in(c.body)) return true;
    return false;
  }
  // Sondaki if'in içindeki continue'lar düşerek de aynı yere varır
  static bool dropTailContinue(Seq& s) {
    if (s.empty() || s.back()->k != Node::If) return false;
    Node* n = s.back();
    bool ch = false;
    for (Seq* q : {&n->a, &n->b}) {
      if (q->empty()) continue;
      if (q->back()->k == Node::Continue && q->size() > 1) q->pop_back(), ch = true;
      ch |= dropTailContinue(*q);
    }
    return ch;
  }

  // ---------------------------------------------------------------- döngü biçimleri
  static bool usesVar(E e, int v) {
    bool h = false;
    walk(e, [&](E x) { h |= x->is(Op::Var) && x->var == v; });
    return h;
  }
  static bool setsVar(const Seq& s, int v) {
    for (const Node* n : s) {
      if (n->st && (n->st->dst == v || n->st->dst2 == v)) return true;
      if (n->init && n->init->dst == v) return true;
      if (setsVar(n->a, v) || setsVar(n->b, v)) return true;
      for (auto& c : n->cases)
        if (setsVar(c.body, v)) return true;
    }
    return false;
  }
  static bool readsVar(const Seq& s, int v) {
    for (const Node* n : s) {
      if (n->st && (usesVar(n->st->e, v) || (n->st->addr && usesVar(n->st->addr, v)))) return true;
      if (n->init && usesVar(n->init->e, v)) return true;
      if (n->cond && usesVar(n->cond, v)) return true;
      if (readsVar(n->a, v) || readsVar(n->b, v)) return true;
      for (auto& c : n->cases)
        if (readsVar(c.body, v)) return true;
    }
    return false;
  }
  static bool writesMemory(const Seq& s) {
    for (const Node* n : s) {
      if (n->st && (n->st->k == Stmt::Store || hasEffect(n->st->e))) return true;
      if (n->cond && hasEffect(n->cond)) return true;
      if (writesMemory(n->a) || writesMemory(n->b)) return true;
      for (auto& c : n->cases)
        if (writesMemory(c.body)) return true;
    }
    return false;
  }
  static bool isStep(const Stmt* s) {  // i = i + k, p = p->next
    return s->k == Stmt::Set && s->dst >= 0 && s->dst2 < 0 && usesVar(s->e, s->dst) && !hasEffect(s->e);
  }

  void shape(Seq& s) {
    for (size_t i = 0; i < s.size(); i++) {
      Node* n = s[i];
      shape(n->a), shape(n->b);
      for (auto& c : n->cases) shape(c.body);
      if (n->k != Node::Loop || n->form != 'i') continue;
      Seq& b = n->a;
      // while (1) { if (c) break; ... }
      if (!b.empty() && b[0]->k == Node::If && b[0]->a.size() == 1 && b[0]->a[0]->k == Node::Break && b[0]->b.empty()) {
        n->cond = lnot(b[0]->cond), n->form = 'w';
        n->va = b[0]->va;
        b.erase(b.begin());
        continue;
      }
      // while (1) { ...; if (c) break; }
      if (b.size() >= 1 && n->b.empty()) {
        Node* t = b.back();
        if (t->k == Node::If && t->a.size() == 1 && t->a[0]->k == Node::Break && t->b.empty()) {
          Seq rest(b.begin(), b.end() - 1);
          if (!hasContinue(rest)) {
            n->cond = lnot(t->cond), n->form = 'd';
            b = rest;
            continue;
          }
        }
        // while (1) { ...; if (c) continue; return/goto... } : do-while'a çevrilmez
      }
    }
  }

  E substitute(E e, const std::map<int, E>& m, bool& ok) {
    if (e->is(Op::Var)) {
      auto it = m.find(e->var);
      return it == m.end() ? e : f.clone(it->second);
    }
    if (hasEffect(e)) ok = false;
    for (u32 i = 0; i < e->n; i++) e->k[i] = substitute(e->k[i], m, ok);
    return e;
  }

  // if (c0) { başlangıçlar; do { gövde } while (c1); }  ->  başlangıçlar; while (c1) { gövde }
  bool invert(Seq& s) {
    bool ch = false;
    for (size_t i = 0; i < s.size(); i++) {
      Node* n = s[i];
      ch |= invert(n->a), ch |= invert(n->b);
      for (auto& c : n->cases) ch |= invert(c.body);
      // Biçim 1: if (c0) { ...; do {} while (c1); [kalan] }
      if (n->k == Node::If && n->b.empty()) {
        size_t li = 0;
        while (li < n->a.size() && n->a[li]->k == Node::Code && !hasEffect(n->a[li]->st->e) && n->a[li]->st->k == Stmt::Set && n->a[li]->st->dst2 < 0) li++;
        if (li < n->a.size() && n->a[li]->k == Node::Loop && n->a[li]->form == 'd' && li + 1 == n->a.size()) {
          Node* lp = n->a[li];
          if (entryHolds(s, i, n->a, li, n->cond, lp->cond, true)) {
            // Başlangıç atamaları koşuldan önceye alınabilir mi? (koşul onları okumamalı, sonrasında okunmamalı)
            bool ok = true;
            for (size_t q = 0; q < li; q++) {
              const int v = n->a[q]->st->dst;
              ok &= !usesVar(n->cond, v) || valueIs(s, i, v, n->a[q]->st->e);
              if (!setsVar(lp->a, v) && !readsVar(lp->a, v) && !usesVar(lp->cond, v)) ok = false;
              if (readAfter(s, i + 1, v)) ok = false;
              if (hasLoad(n->a[q]->st->e)) ok = false;
            }
            if (ok) {
              lp->form = 'w';
              Seq in = std::move(n->a);
              s.erase(s.begin() + (ptrdiff_t)i);
              s.insert(s.begin() + (ptrdiff_t)i, in.begin(), in.end());
              ch = true;
              continue;
            }
          }
        }
      }
      // Biçim 3: ilk değerlerle koşulun doğru olduğu belli: p = dizi; do { ...; p++; } while (p != dizi + 6);
      if (n->k == Node::Loop && n->form == 'd' && !hasEffect(n->cond) && !hasLoad(n->cond)) {
        std::map<int, E> m;
        std::set<int> blocked;
        for (size_t q = i; q--;) {
          const Node* p = s[q];
          if (p->k != Node::Code || p->st->k != Stmt::Set || p->st->dst < 0) break;
          const int v = p->st->dst;
          if (!blocked.count(v) && (p->st->e->isC() || p->st->e->is(Op::Stack))) m[v] = p->st->e;
          blocked.insert(v);
          if (p->st->dst2 >= 0) blocked.insert(p->st->dst2);
        }
        bool ok = !m.empty();
        E c = ok ? substitute(f.clone(n->cond), m, ok) : nullptr;
        bool yes = false;
        if (ok && (c->is(Op::Ne) || c->is(Op::ULt))) {
          E a = c->k[0], b = c->k[1];
          if (c->is(Op::Ne) && a->is(Op::Intrin)) std::swap(a, b);
          yes = a->is(Op::Stack) && b->is(Op::Intrin) && !strcmp(b->name, "__end") && b->k[0]->is(Op::Stack) && b->k[0]->val == a->val && b->k[1]->val;
        }
        if (yes || (ok && simplify(f, c)->isC(1))) n->form = 'w', ch = true;
      }
      // Biçim 2: if (!c0) return/goto/break...; ...; do {} while (c1);
      if (n->k == Node::Loop && n->form == 'd') {
        size_t g = i;
        bool ok = false;
        while (g > 0) {
          Node* p = s[g - 1];
          if (p->k == Node::Code && p->st->k == Stmt::Set && !hasEffect(p->st->e)) { g--; continue; }
          if (p->k == Node::If && p->b.empty() && ends(p->a)) {
            // Çıkış koşulunun değili döngü koşulunun ilk değeriyse döngü önden denetimlidir; koruma satırı kalır,
            // yalnız koruma "döngü hiç dönmezse" ile aynı sonucu veriyorsa atılır
            E c = lnot(f.clone(p->cond));
            Seq pre(s.begin() + (ptrdiff_t)g, s.begin() + (ptrdiff_t)i);
            if (entryHolds(s, g - 1, pre, pre.size(), c, n->cond)) ok = true, g--;
          }
          break;
        }
        if (ok) n->form = 'w', ch = true, dropGuard(s, g, i);
      }
    }
    return ch;
  }
  // Koruma "if (c) return X;" ile döngüden sonra gelen "return X;" aynıysa koruma gereksizdir
  void dropGuard(Seq& s, size_t g, size_t loop) {
    Node* p = s[g];
    if (loop + 1 >= s.size()) return;
    Node* r = s[loop + 1];
    if (p->a.size() != 1 || p->a[0]->k != Node::Return || r->k != Node::Return) return;
    E x = p->a[0]->cond, y = r->cond;
    if (!x != !y) return;
    if (x) {
      // Dönüş değeri döngüden önceki değerle aynı olmalı
      std::map<int, E> m;
      for (size_t q = g + 1; q < loop; q++)
        if (s[q]->k == Node::Code && s[q]->st->k == Stmt::Set) m[s[q]->st->dst] = s[q]->st->e;
      bool ok = true;
      E z = simplify(f, substitute(f.clone(y), m, ok));
      if (!ok || !sameExpr(z, simplify(f, f.clone(x)))) return;
    }
    s.erase(s.begin() + (ptrdiff_t)g);
  }
  bool readAfter(const Seq& s, size_t from, int v) const {
    // Aynı dizide sonrasında okunuyor mu? Dıştaki diziler için kaba: değişken başka yerde de geçiyorsa sakıncalı say
    Seq rest(s.begin() + (ptrdiff_t)from, s.end());
    for (size_t i = 0; i < rest.size(); i++) {
      const Node* n = rest[i];
      Seq one{rest[i]};
      if (n->k == Node::Code && n->st->k == Stmt::Set && n->st->dst == v && !usesVar(n->st->e, v)) return false;
      if (readsVar(one, v)) return true;
    }
    if (!rest.empty() && ends(rest)) return false;
    return outerReads(v, s);
  }
  // s dışındaki herhangi bir yerde okunuyor mu?
  const Seq* rootSeq = nullptr;
  bool outerReads(int v, const Seq& skip) const {
    std::function<bool(const Seq&)> go = [&](const Seq& q) -> bool {
      if (&q == &skip) return false;
      for (const Node* n : q) {
        if (n->st && (usesVar(n->st->e, v) || (n->st->addr && usesVar(n->st->addr, v)))) return true;
        if (n->cond && usesVar(n->cond, v)) return true;
        if (go(n->a) || go(n->b)) return true;
        for (auto& c : n->cases)
          if (go(c.body)) return true;
      }
      return false;
    };
    return rootSeq && go(*rootSeq);
  }
  // s[at]'ten önce v'nin değeri e mi?
  bool valueIs(const Seq& s, size_t at, int v, E e) const {
    for (size_t i = at; i--;) {
      const Node* n = s[i];
      if (n->k != Node::Code) return false;
      if (n->st->dst == v) return sameExpr(n->st->e, e);
    }
    return false;
  }
  // c0 (döngü öncesi koşul), c1'in ilk turdaki değerine eşit mi?
  // Çağrılar dahil aynı ifade mi?
  static bool sameTree(E a, E b) {
    if (a->op != b->op || a->size != b->size || a->aux != b->aux || a->n != b->n) return false;
    if (a->is(Op::Undef)) return false;
    if (a->is(Op::Call)) {
      const CallInfo &x = *a->call, &y = *b->call;
      if (x.import != y.import || x.func != y.func || x.indirect != y.indirect || (x.import < 0 && !x.func && !x.indirect)) return false;
    } else if (a->is(Op::Intrin)) {
      if (strcmp(a->name, b->name)) return false;
    } else if (a->var != b->var || a->val != b->val || (a->isC() && a->size > 8 && a->hi != b->hi)) {
      return false;
    }
    for (u32 i = 0; i < a->n; i++)
      if (!sameTree(a->k[i], b->k[i])) return false;
    return true;
  }
  // whole: koruma ile döngü tek "while" olacak, koşul bir kez hesaplanacak (çağrı içerebilir)
  bool entryHolds(const Seq& s, size_t at, const Seq& pre, size_t np, E c0, E c1, bool whole = false) {
    if (hasEffect(c1)) {
      if (!whole || !sameTree(c0, c1)) return false;
      for (size_t i = 0; i < np; i++)
        if (pre[i]->st->k != Stmt::Set || usesVar(c1, pre[i]->st->dst)) return false;
      return true;
    }
    std::map<int, E> m;
    // Koşuldan önceki düz atamalar
    std::set<int> blocked;
    for (size_t i = at; i--;) {
      const Node* n = s[i];
      if (n->k != Node::Code) break;
      if (n->st->k != Stmt::Set || n->st->dst < 0) {
        if (hasLoad(c1)) break;
        continue;
      }
      const int v = n->st->dst;
      if (!m.count(v) && !blocked.count(v) && pure(n->st->e) && countNodes(n->st->e, 12) < 12) {
        bool ok = true;
        walk(n->st->e, [&](E x) { ok &= !(x->is(Op::Var) && (blocked.count(x->var) || x->var == v)); });
        if (ok) m[v] = n->st->e;
      }
      blocked.insert(v);
    }
    std::map<int, E> m0 = m;
    for (size_t i = 0; i < np; i++) {
      const Stmt* st = pre[i]->st;
      if (st->k != Stmt::Set) return false;
      bool ok = true;
      m[st->dst] = simplify(f, substitute(f.clone(st->e), m, ok));
      if (!ok) return false;
    }
    bool ok = true;
    E a = simplify(f, substitute(f.clone(c0), m0, ok)), b = simplify(f, substitute(f.clone(c1), m, ok));
    if (!ok) return false;
    if (sameExpr(a, b)) return true;
    // Yerine koymadan da dene (değişkenler aynıysa)
    return sameExpr(simplify(f, f.clone(c0)), simplify(f, f.clone(c1))) && np == 0;
  }

  // while (c) { ...; i++ } + öncesindeki "i = 0"  ->  for (i = 0; c; i++)
  void fors(Seq& s) {
    for (size_t i = 0; i < s.size(); i++) {
      Node* n = s[i];
      fors(n->a), fors(n->b);
      for (auto& c : n->cases) fors(c.body);
      if (n->k != Node::Loop) continue;
      if (n->form == 'w' && n->b.empty() && !n->a.empty() && n->a.back()->k == Node::Code && isStep(n->a.back()->st) && usesVar(n->cond, n->a.back()->st->dst) && !hasContinue(n->a)) {
        n->b.push_back(n->a.back());
        n->a.pop_back();
      }
      if (!n->b.empty() && n->form != 'd') {
        if (n->form == 'i' && !n->cond) n->form = 'f';
        if (n->form == 'w') n->form = 'f';
      }
      if (n->form != 'f') continue;
      // Sayaç atamasını başa al
      std::set<int> steps;
      for (Node* t : n->b) steps.insert(t->st->dst);
      for (size_t k = i; k-- > 0 && i - k <= 6;) {
        Node* p = s[k];
        if (p->k != Node::Code) break;
        Stmt* st = p->st;
        if (st->k == Stmt::Set && st->dst2 < 0 && !st->e->is(Op::Result) && steps.count(st->dst) && !hasEffect(st->e) && (!n->cond || usesVar(n->cond, st->dst))) {
          // Aradaki deyimler ne sayacı ne de başlangıç değerini etkilemeli
          bool ok = true;
          for (size_t q = k + 1; q < i; q++) {
            const Stmt* o = s[q]->st;
            if (usesVar(o->e, st->dst) || (o->addr && usesVar(o->addr, st->dst)) || o->dst == st->dst || (o->dst >= 0 && usesVar(st->e, o->dst))) ok = false;
            if (hasLoad(st->e) && (o->k == Stmt::Store || hasEffect(o->e))) ok = false;
          }
          if (ok) n->init = st, n->va = st->va ? st->va : n->va, s.erase(s.begin() + (ptrdiff_t)k), i--;
          break;
        }
      }
    }
  }

  Seq run() {
    dom = dominators(f);
    findLoops();
    Seq s;
    tree(0, {-1, -1, -1}, s);
    // Yazılmayan kalmışsa (indirgenemez akış) sona eklenir
    for (int pass = 0; pass < 3; pass++)
      for (int b : dom.rpo)
        if (!placed[(size_t)b] && wanted[(size_t)b]) tree(b, {-1, -1, -1}, s);
    rootSeq = &s;
    for (int i = 0; i < 12; i++) {
      std::fill(wanted.begin(), wanted.end(), (u8)0), gotos = 0;
      labels(s);
      if (!tidy(s, false, false)) break;
    }
    shape(s);
    for (int i = 0; i < 4 && invert(s); i++) {}
    for (int i = 0; i < 4; i++) {
      std::fill(wanted.begin(), wanted.end(), (u8)0), gotos = 0;
      labels(s);
      if (!tidy(s, false, false)) break;
    }
    fors(s);
    // Fonksiyon sonundaki değersiz return
    while (!s.empty() && s.back()->k == Node::Return && !s.back()->cond) s.pop_back();
    return s;
  }
};
}  // namespace

Seq structure(Func& f, std::vector<std::unique_ptr<Node>>& pool, int& gotos) {
  Structurer s{f, pool};
  Seq r = s.run();
  gotos = s.gotos;
  return r;
}

}  // namespace nester::ir
