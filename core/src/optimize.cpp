// SSA üzerinde temizlik: yığın işaretçisinin çözülmesi, yığın hücrelerinin değişkene dönüşmesi, değer yayılımı,
// gereksiz kodun atılması, değişkenlerin gerçekten kullanılan genişliğe daraltılması ve akış sadeleştirmesi.
#include "backend.h"
#include "ssa.h"

namespace nester::ir {

int countNodes(E e, int limit) {
  if (!e) return 0;
  int n = 1;
  for (u32 i = 0; i < e->n && n < limit; i++) n += countNodes(e->k[i], limit - n);
  return n;
}

// Biçim metninden argüman sayısı ve türleri; geçersizse false
bool formatArgs(const std::string& s, bool wide, std::vector<const char*>& out) {
  for (size_t i = 0; i < s.size(); i++) {
    if (s[i] != '%') continue;
    if (++i >= s.size()) return false;
    if (s[i] == '%') continue;
    while (i < s.size() && strchr("-+ #0", s[i])) i++;
    if (i < s.size() && s[i] == '*') out.push_back("i4"), i++;
    while (i < s.size() && isdigit((unsigned char)s[i])) i++;
    if (i < s.size() && s[i] == '.') {
      i++;
      if (i < s.size() && s[i] == '*') out.push_back("i4"), i++;
      while (i < s.size() && isdigit((unsigned char)s[i])) i++;
    }
    int l = 0;  // 1: l/w, 2: ll/I64, -1: h, 3: I / z / t (işaretçi boyu)
    while (i < s.size() && strchr("hlLqjztIw", s[i])) {
      if (s[i] == 'l') l = l == 1 ? 2 : 1;
      else if (s[i] == 'w') l = 1;
      else if (s[i] == 'h') l = -1;
      else if (s[i] == 'j' || s[i] == 'q') l = 2;
      else if (s[i] == 'z' || s[i] == 't') l = 3;
      else if (s[i] == 'I') {
        if (s.compare(i, 3, "I64") == 0) l = 2, i += 2;
        else if (s.compare(i, 3, "I32") == 0) l = 0, i += 2;
        else l = 3;
      }
      i++;
    }
    if (i >= s.size()) return false;
    switch (s[i]) {
      case 'd': case 'i': out.push_back(l == 2 ? "i8" : l == 3 ? "in" : "i4"); break;
      case 'u': case 'x': case 'X': case 'o': out.push_back(l == 2 ? "u8" : l == 3 ? "un" : "u4"); break;
      case 'c': case 'C': out.push_back("i4"); break;
      case 's': out.push_back((l == 1 || (wide && l != -1)) ? "pw2" : "pc1"); break;
      case 'S': out.push_back(wide ? "pc1" : "pw2"); break;
      case 'p': case 'n': out.push_back("pv"); break;
      case 'f': case 'F': case 'e': case 'E': case 'g': case 'G': case 'a': case 'A': out.push_back("f8"); break;
      default: return false;
    }
  }
  return true;
}

namespace {
constexpr int kRsp = 4;

struct Opt {
  Func& f;
  std::vector<int> rpo;
  std::vector<u8> phiUse;
  std::vector<std::vector<int>> webArgs;  // phi hedefi -> argümanları
  Dom dom;
  bool changed = false;
  int level = 0;

  Stmt* cur = nullptr;  // işlenen deyim (koşulda nullptr)
  int curBl = 0, curIx = 0;
  bool curNested = false;

  // ---------------------------------------------------------------- dizin
  template <class Fn>
  void eachExpr(Fn fn) {  // fn(E&)
    for (auto& b : f.bl) {
      for (Stmt* s : b.st)
        if (!s->dead) {
          if (s->e) fn(s->e);
          if (s->addr) fn(s->addr);
        }
      if (b.cond) fn(b.cond);
    }
  }
  void compact() {
    for (size_t b = 0; b < f.bl.size(); b++) {
      auto& v = f.bl[b].st;
      std::erase_if(v, [](Stmt* s) { return s->dead; });
      auto& p = f.bl[b].phi;
      std::erase_if(p, [](const Phi& x) { return x.dead; });
    }
  }
  void index() {
    compact();
    for (auto& v : f.vars) v.uses = 0, v.def = nullptr, v.phi = -1;
    phiUse.assign(f.vars.size(), 0);
    webArgs.assign(f.vars.size(), {});
    for (size_t b = 0; b < f.bl.size(); b++) {
      Block& k = f.bl[b];
      for (size_t i = 0; i < k.phi.size(); i++) {
        Phi& p = k.phi[i];
        f.vars[(size_t)p.dst].phi = (int)i, f.vars[(size_t)p.dst].block = (int)b;
        for (int a : p.args)
          if (a >= 0) f.vars[(size_t)a].uses++, phiUse[(size_t)a] = 1, webArgs[(size_t)p.dst].push_back(a);
      }
      for (size_t i = 0; i < k.st.size(); i++) {
        Stmt* s = k.st[i];
        s->bl = (int)b, s->ix = (int)i;
        for (int v : {s->dst, s->dst2})
          if (v >= 0) f.vars[(size_t)v].def = s, f.vars[(size_t)v].block = (int)b;
      }
    }
    eachExpr([&](E& e) {
      walk(e, [&](E x) {
        if (x->is(Op::Var)) f.vars[(size_t)x->var].uses++;
      });
    });
    dom = dominators(f);
    rpo = dom.rpo;
  }
  Stmt* newSet(int dst, E e, u64 va) {
    Stmt* s = new (f.alloc(sizeof(Stmt))) Stmt();
    s->dst = dst, s->e = e, s->va = va;
    return s;
  }

  // ---------------------------------------------------------------- bellek çakışması
  struct Addr {
    int kind = 0;  // 0 işaretçi, 1 yığın, 2 genel bellek
    E base = nullptr;
    i64 off = 0;
  };
  static Addr split(E a) {
    Addr r;
    if (a->isC()) return {2, nullptr, (i64)a->val};
    if (a->is(Op::Stack)) return {1, nullptr, (i64)a->val};
    r.base = a;
    if (a->is(Op::Add) && a->k[1]->isC()) r.base = a->k[0], r.off = signExt(a->k[1]->val, a->size);
    return r;
  }
  static int rootKind(E a) {
    if (a->is(Op::Stack)) return 1;
    if (a->isC()) return 2;
    if (a->is(Op::Add)) {
      int k = rootKind(a->k[0]);
      return k ? k : a->k[1]->isC() ? 0 : rootKind(a->k[1]);
    }
    return 0;
  }
  bool alias(E a, int an, E b, int bn) const {
    Addr x = split(a), y = split(b);
    if (x.kind && x.kind == y.kind) return x.off < y.off + bn && y.off < x.off + an;
    if (x.base && y.base && sameExpr(x.base, y.base)) return x.off < y.off + bn && y.off < x.off + an;
    int p = rootKind(a), q = rootKind(b);
    return !(p && q && p != q);
  }
  bool readOnly(E addr) const {
    if (!addr->isC()) return false;
    const Section* s = f.I.sectionAt(addr->val);
    return s && !s->write();
  }
  // s deyimi, x içindeki okumaları bozabilir mi?
  bool clobbers(const Stmt* s, E x) const {
    if (s->dead) return false;
    const bool eff = hasEffect(s->e) || (s->addr && hasEffect(s->addr));
    if (!eff && s->k != Stmt::Store) return false;
    bool hit = false;
    walk(x, [&](E l) {
      if (hit) return;
      if (l->is(Op::Load)) {
        if (readOnly(l->k[0])) return;
        if (eff || alias(l->k[0], l->size, s->addr, s->e->size)) hit = true;
      } else if (l->is(Op::Intrin) && intrinKind(l->name) == 1) {
        if (strncmp(l->name, "__read", 6) || eff) hit = true;
      }
    });
    return hit;
  }

  // ---------------------------------------------------------------- yayılım
  static bool trivial(E e) { return e->isC() || e->is(Op::Stack) || e->is(Op::Var) || e->is(Op::Undef); }
  static bool cheap(E e) {
    if (e->is(Op::Add) && (e->k[0]->is(Op::Var) || e->k[0]->is(Op::Stack)) && e->k[1]->isC()) return true;
    if ((e->is(Op::Extract) || e->is(Op::ZExt) || e->is(Op::SExt)) && (e->k[0]->is(Op::Var) || (e->k[0]->is(Op::Extract) && e->k[0]->k[0]->is(Op::Var)))) return true;
    return false;
  }
  // x'in D'den şimdiki yere taşınması, aynı değişkenin yeni değerinin altına düşürür mü?
  bool webConflict(E x, const Stmt* d) const {
    bool hit = false;
    walk(x, [&](E a) {
      if (hit || !a->is(Op::Var)) return;
      for (int w : webArgs[(size_t)a->var]) {
        const Var& v = f.vars[(size_t)w];
        if (w == a->var || !v.def || v.def->dead || v.def == cur) continue;
        if (v.block == curBl) {
          if (v.def->ix < curIx && (d->bl != curBl || v.def->ix > d->ix)) hit = true;
        } else if (dom.dominates(d->bl, v.block) && dom.dominates(v.block, curBl) && (v.block != d->bl || v.def->ix > d->ix)) {
          hit = true;
        }
      }
    });
    return hit;
  }

  E prop(E e) {
    if (e->is(Op::Var)) return propVar(e);
    if (e->is(Op::Result)) return e;
    u32 n = e->n;
    if (e->is(Op::Call) && level == 0 && e->call->fixed >= 0) n = std::min<u32>(n, (u32)(e->call->fixed + e->call->indirect));
    if (e->is(Op::Cond) && e->k[0]->is(Op::Var)) {
      const Var& v = f.vars[(size_t)e->k[0]->var];
      if (v.def && v.def->e->is(Op::Flags)) {
        e->k[0] = f.clone(v.def->e);
        changed = true;
      } else if (v.phi >= 0) {
        int nv = flagPhi(e->k[0]->var, e->aux);
        if (nv >= 0) return changed = true, f.v(nv);
      }
    }
    if (e->is(Op::Intrin) && e->n == 1 && e->k[0]->is(Op::Undef) && !strcmp(e->name, "__readeflags")) return changed = true, f.intrin("__readeflags", e->size, {});
    if (e->is(Op::Intrin) && e->n == 1 && e->k[0]->is(Op::Var) && (!strcmp(e->name, "__fsw") || !strcmp(e->name, "__readeflags"))) {
      const Var& v = f.vars[(size_t)e->k[0]->var];
      if (v.def && v.def->e->is(Op::Flags)) e->k[0] = f.clone(v.def->e);
      else if (e->name[2] == 'r' && !v.def && v.phi < 0) return changed = true, f.intrin("__readeflags", e->size, {});  // girişteki bayraklar
    }
    if (level && (e->is(Op::Mul) || e->is(Op::Shl)) && e->k[0]->is(Op::Var) && e->k[1]->isC()) {
      // "i3 = i * 3; p[i3 * 8]": çarpanlar birleşir ki dizinin eleman boyu görünsün
      Var& v = f.vars[(size_t)e->k[0]->var];
      const Stmt* d = v.def;
      if (d && !d->dead && d->k == Stmt::Set && d->dst == e->k[0]->var && d->dst2 < 0 && d != cur && !phiUse[(size_t)d->dst] && d->e->size == e->k[0]->size && d->e->is(Op::Mul) && d->e->k[1]->isC() && d->e->k[1]->val - 3 < 0x10000) {
        E y = d->e->k[0];
        if (y->is(Op::SExt) || y->is(Op::ZExt)) y = y->k[0];
        if (y->is(Op::Var) && !webConflict(d->e, d)) v.uses--, f.vars[(size_t)y->var].uses++, e->k[0] = f.clone(d->e), changed = true;
      }
    }
    for (u32 i = 0; i < n; i++) e->k[i] = prop(e->k[i]);
    return fold(f, e);
  }
  E propVar(E e) {
    Var& v = f.vars[(size_t)e->var];
    Stmt* d = v.def;
    if (!d || d->dead || d->k != Stmt::Set || d->dst != e->var || d == cur) return e;
    E x = d->e;
    if (x->size != e->size || x->is(Op::Flags)) return e;
    if (trivial(x)) {
      changed = true;
      v.uses--;
      if (x->is(Op::Var)) f.vars[(size_t)x->var].uses++;
      return f.clone(x);
    }
    if (d->dst2 >= 0 || x->is(Op::Result)) return e;
    if (cheap(x) && !phiUse[(size_t)e->var] && !webConflict(x, d)) {
      changed = true;
      v.uses--;
      walk(x, [&](E y) {
        if (y->is(Op::Var)) f.vars[(size_t)y->var].uses++;
      });
      return f.clone(x);
    }
    if (level == 0 || v.uses != 1 || phiUse[(size_t)e->var] || pinned.count(e->var)) return e;
    if (hasEffect(x)) {
      // Çağrı yalnız hemen ardındaki deyime ve sırası belirsiz başka okuma yoksa gömülür
      if (d->bl != curBl || curNested || countNodes(x, 24) >= 24 || curLoads || !x->is(Op::Call)) return e;
      for (int i = d->ix + 1; i < curIx; i++) {
        Stmt* s = f.bl[(size_t)curBl].st[(size_t)i];
        if (!s->dead && (s->k != Stmt::Set || !pure(s->e))) return e;
      }
      if (webConflict(x, d)) return e;
      curNested = true;
    } else {
      if (countNodes(x, 48) + curNodes > 90 || countNodes(x, 48) >= 48) return e;
      if (hasLoad(x)) {
        if (d->bl != curBl || curNested) return e;
        for (int i = d->ix + 1; i < curIx; i++)
          if (clobbers(f.bl[(size_t)curBl].st[(size_t)i], x)) return e;
        if (webConflict(x, d)) return e;
        curLoads = true;
      } else if (webConflict(x, d)) {
        return e;
      }
      curNodes += countNodes(x, 48);
    }
    changed = true;
    d->dead = true;
    v.uses = 0;
    return x;
  }
  int curNodes = 0;
  bool curLoads = false;

  // Bayrakları birleştiren phi: koşul, gelen her yolda ayrı hesaplanıp birleştirilir
  std::map<std::pair<int, int>, int> flagMemo;
  int flagPhi(int var, int cc, int depth = 0) {
    if (depth > 6) return -1;
    if (auto it = flagMemo.find({var, cc}); it != flagMemo.end()) return it->second;
    const Var fv = f.vars[(size_t)var];
    if (fv.phi < 0) return -1;
    const Phi src = f.bl[(size_t)fv.block].phi[(size_t)fv.phi];
    int dst = f.newVar(VK::Temp, 1);
    grow();
    flagMemo[{var, cc}] = dst;
    Phi p;
    p.dst = dst;
    for (size_t i = 0; i < src.args.size(); i++) {
      int a = src.args[i], r = -1;
      if (a >= 0) {
        const Var av = f.vars[(size_t)a];
        const int pb = f.bl[(size_t)fv.block].pred[i];
        E c = nullptr;
        if (av.def && av.def->e->is(Op::Flags)) {
          c = f.un(Op::Cond, 1, f.clone(av.def->e));
          c->aux = (u16)cc;
          c = fold(f, c);
        } else if (int q = flagPhi(a, cc, depth + 1); q >= 0) {
          r = q;
        }
        if (c) {
          r = f.newVar(VK::Temp, 1);
          grow();
          Stmt* s = newSet(r, c, f.bl[(size_t)pb].tva);
          s->bl = pb, s->ix = (int)f.bl[(size_t)pb].st.size();
          f.vars[(size_t)r].def = s, f.vars[(size_t)r].block = pb;
          pending.push_back({pb, s});
        }
        if (r >= 0) phiUse[(size_t)r] = 1;
      }
      p.args.push_back(r);
    }
    pendingPhi.push_back({fv.block, p});
    return dst;
  }
  std::vector<std::pair<int, Stmt*>> pending;
  std::vector<std::pair<int, Phi>> pendingPhi;
  void grow() { phiUse.resize(f.vars.size()), webArgs.resize(f.vars.size()); }

  // Bir tarama. level 0: yalnız kopyalar, sabitler ve yığın işaretçisi
  bool sweep(int lv) {
    level = lv;
    changed = false;
    flagMemo.clear();
    for (int bi : rpo) {
      Block& b = f.bl[(size_t)bi];
      std::vector<Stmt*> front;
      for (Phi& p : b.phi) {
        for (int& a : p.args)
          for (int g = 0; a >= 0 && g < 16; g++) {
            Stmt* d = f.vars[(size_t)a].def;
            if (!d || d->dead || d->dst != a || !d->e->is(Op::Var) || d->e->size != f.vars[(size_t)a].size || f.vars[(size_t)d->e->var].size != f.vars[(size_t)a].size) break;
            // Yeni okuyan sayılır: yoksa tanımı başka bir yere gömülüp silinebilir
            f.vars[(size_t)a].uses--;
            a = d->e->var;
            f.vars[(size_t)a].uses++, phiUse[(size_t)a] = 1, webArgs[(size_t)p.dst].push_back(a);
            changed = true;
          }
        E same = nullptr;
        int only = -1;
        bool ok = true, undef = false;
        const bool sp = f.vars[(size_t)p.dst].reg == kRsp && f.vars[(size_t)p.dst].kind == VK::Reg;
        for (int a : p.args) {
          if (a == p.dst) continue;
          if (a < 0) { undef = true; continue; }
          Stmt* d = f.vars[(size_t)a].def;
          E x = d && !d->dead && d->dst == a && (d->e->isC() || d->e->is(Op::Stack)) ? d->e : nullptr;
          if (sp) {
            if (x && x->is(Op::Stack)) {
              if (same && same->val != x->val && f.warnings.size() < 20) f.warnings.push_back(std::format("{:X}: yığın dengesi yollar arasında farklı", b.va));
              if (!same) same = x;
            }
            continue;
          }
          if (only == -1 && !same) {
            if (x) same = x;
            only = a;
          } else if (only != a && !(same && x && sameExpr(same, x))) {
            ok = false;
          }
        }
        if (sp && !same) continue;
        if (!ok || (!sp && only < 0 && !same)) {
          if (only < 0 && !same && ok) {  // bütün yollar tanımsız
            front.push_back(newSet(p.dst, f.undef(f.vars[(size_t)p.dst].size), b.va));
            p.dead = true, changed = true;
          }
          continue;
        }
        E val = nullptr;
        if (same) val = f.clone(same);
        else if (f.vars[(size_t)only].size == f.vars[(size_t)p.dst].size && (!undef || (f.vars[(size_t)only].block != bi && dom.dominates(f.vars[(size_t)only].block, bi)))) val = f.v(only);
        if (!val || val->size != f.vars[(size_t)p.dst].size) continue;
        front.push_back(newSet(p.dst, val, b.va));
        p.dead = true, changed = true;
      }
      if (!front.empty()) {
        for (Stmt* s : front) f.vars[(size_t)s->dst].def = s, f.vars[(size_t)s->dst].phi = -1, s->bl = bi, s->ix = -1;
        b.st.insert(b.st.begin(), front.begin(), front.end());
        for (size_t i = 0; i < b.st.size(); i++) b.st[i]->ix = (int)i;
        std::vector<Phi> keep;
        for (Phi& p : b.phi)
          if (!p.dead) f.vars[(size_t)p.dst].phi = (int)keep.size(), keep.push_back(std::move(p));
        b.phi = std::move(keep);
      }
      curBl = bi;
      for (size_t i = 0; i < b.st.size(); i++) {
        Stmt* s = b.st[i];
        if (s->dead) continue;
        cur = s, curIx = (int)i;
        begin(s->e, s->addr);
        if (s->addr) s->addr = prop(s->addr);
        s->e = prop(s->e);
      }
      cur = nullptr, curIx = (int)b.st.size();
      if (b.cond) begin(b.cond, nullptr), b.cond = prop(b.cond);
    }
    for (auto& [b, s] : pending) f.bl[(size_t)b].st.push_back(s);
    for (auto& [b, p] : pendingPhi) f.bl[(size_t)b].phi.push_back(p);
    pending.clear(), pendingPhi.clear();
    return changed;
  }
  void begin(E e, E a) {
    curNodes = countNodes(e, 100) + countNodes(a, 100);
    curLoads = (e && hasLoad(e)) || (a && hasLoad(a));
    curNested = (a && hasEffect(a));
    if (e && hasEffect(e)) {
      bool root = e->is(Op::Call) || (e->is(Op::Intrin) && intrinKind(e->name) == 2);
      if (!root) curNested = true;
      else
        for (u32 i = 0; i < e->n; i++)
          if (hasEffect(e->k[i])) curNested = true;
    }
  }

  // Döngü sayacının artışını blok sonuna indirir; aradaki kullanımlar eski değerle yazılır
  void sink() {
    for (int bi : rpo) {
      auto& st = f.bl[(size_t)bi].st;
      for (size_t i = st.size(); i--;) {
        Stmt* s = st[i];
        if (s->dead || s->k != Stmt::Set || s->dst < 0 || s->dst2 >= 0 || !phiUse[(size_t)s->dst] || !pure(s->e)) continue;
        // Kendi phi'sinden türeyen basit artış
        E x = s->e;
        if (!(x->is(Op::Add) && x->k[0]->is(Op::Var) && x->k[1]->isC())) continue;
        const int old = x->k[0]->var;
        const auto& w = webArgs[(size_t)old];
        if (std::find(w.begin(), w.end(), s->dst) == w.end()) continue;
        size_t j = i + 1;
        for (; j < st.size(); j++) {
          if (st[j]->dead) continue;
          bool phiDef = false;
          for (E* e : {&st[j]->e, &st[j]->addr})
            if (*e) *e = simplify(f, replaceVar(*e, s->dst, x));
          (void)phiDef;
        }
        if (j > i + 1) {
          st.erase(st.begin() + (ptrdiff_t)i);
          st.push_back(s);
        }
      }
      for (size_t i = 0; i < st.size(); i++) st[i]->ix = (int)i;
    }
  }
  E replaceVar(E e, int v, E x) {
    if (e->is(Op::Var) && e->var == v) {
      f.vars[(size_t)v].uses--;
      f.vars[(size_t)x->k[0]->var].uses++;
      return f.clone(x);
    }
    for (u32 i = 0; i < e->n; i++) e->k[i] = replaceVar(e->k[i], v, x);
    return e;
  }

  // ---------------------------------------------------------------- hangi baytlar gerekli?
  std::vector<u64> need;
  std::vector<int> work;
  static u64 full(int s) { return s >= 64 ? ~0ull : (1ull << s) - 1; }
  void req(int v, u64 m) {
    m &= full(f.vars[(size_t)v].size);
    if ((need[(size_t)v] | m) != need[(size_t)v]) need[(size_t)v] |= m, work.push_back(v);
  }
  void dem(E e, u64 m) {
    switch (e->op) {
      case Op::Const: case Op::Stack: case Op::Undef: return;
      case Op::Var: req(e->var, m); return;
      case Op::Extract: if (m) dem(e->k[0], (m & full(e->size)) << e->aux); return;
      case Op::ZExt: if (m & full(e->k[0]->size)) dem(e->k[0], m & full(e->k[0]->size)); return;
      case Op::SExt: {
        const int s = e->k[0]->size;
        u64 c = m & full(s);
        if (m & ~full(s)) c |= 1ull << (s - 1);
        if (c) dem(e->k[0], c);
        return;
      }
      case Op::Add: case Op::Sub: case Op::Mul: case Op::Neg: {
        if (!m) return;
        int h = 63;
        while (!(m >> h & 1)) h--;
        for (u32 i = 0; i < e->n; i++) dem(e->k[i], full(h + 1));
        return;
      }
      case Op::Shl:
        if (!m) return;
        dem(e->k[1], full(e->k[1]->size));
        if (e->k[1]->isC()) {
          int h = 63;
          while (!(m >> h & 1)) h--;
          int by = (int)e->k[1]->val / 8;
          if (h >= by) dem(e->k[0], full(h - by + 1));
        } else {
          int h = 63;
          while (!(m >> h & 1)) h--;
          dem(e->k[0], full(h + 1));
        }
        return;
      case Op::And:
        if (e->k[1]->isC() && e->size <= 8) {
          u64 c = 0;
          for (int i = 0; i < e->size; i++)
            if (e->k[1]->val >> (i * 8) & 0xFF) c |= 1ull << i;
          if (m & c) dem(e->k[0], m & c);
          return;
        }
        [[fallthrough]];
      case Op::Or: case Op::Xor: case Op::Not:
        if (m)
          for (u32 i = 0; i < e->n; i++) dem(e->k[i], m);
        return;
      case Op::Insert: {
        const u64 r = full(e->k[1]->size) << e->aux;
        if (m & ~r) dem(e->k[0], m & ~r);
        if (m & r) dem(e->k[1], (m & r) >> e->aux);
        return;
      }
      case Op::Concat: {
        const int s = e->k[1]->size;
        if (m & full(s)) dem(e->k[1], m & full(s));
        if (m >> s) dem(e->k[0], m >> s);
        return;
      }
      case Op::Select:
        if (!m) return;
        dem(e->k[0], 1);
        dem(e->k[1], m), dem(e->k[2], m);
        return;
      case Op::Intrin:
        if (shuffleSource(e, 0).first >= 0) {  // yalnız istenen parçaların kaynakları
          u64 want[2] = {0, 0};
          for (int o = 0; o < 16; o++)
            if (m >> o & 1) {
              const auto [k, at] = shuffleSource(e, o & ~3);
              want[k] |= 1ull << (at + (o & 3));
            }
          for (int k = 0; k < 2; k++)
            if (want[k]) dem(e->k[k], want[k]);
          return;
        }
        [[fallthrough]];
      default:
        for (u32 i = 0; i < e->n; i++) dem(e->k[i], full(e->k[i]->size));
    }
  }
  E resize(E e) {
    if (e->is(Op::Var)) {
      int s = f.vars[(size_t)e->var].size;
      if (s == e->size) return e;
      int old = e->size;
      e->size = (u8)s;
      return f.un(Op::ZExt, old, e);
    }
    for (u32 i = 0; i < e->n; i++) e->k[i] = resize(e->k[i]);
    return fold(f, e);
  }
  // Hiçbir baytı istenmeyen değişkenin tanımı kalktı: kalan başvuruların değeri önemsizdir
  std::vector<u8> gone;
  bool hasGone(E e) const {
    if (e->is(Op::Var)) return gone[(size_t)e->var] != 0;
    for (u32 i = 0; i < e->n; i++)
      if (hasGone(e->k[i])) return true;
    return false;
  }
  E dropGone(E e) {
    if (e->is(Op::Var)) return gone[(size_t)e->var] ? f.c(0, e->size) : e;
    for (u32 i = 0; i < e->n; i++) e->k[i] = dropGone(e->k[i]);
    return fold(f, e);
  }
  bool demand() {
    index();
    need.assign(f.vars.size(), 0);
    work.clear();
    for (auto& b : f.bl) {
      for (Stmt* s : b.st) {
        if (s->k == Stmt::Store) dem(s->e, full(s->e->size)), dem(s->addr, full(s->addr->size));
        else if (s->k == Stmt::Eval || hasEffect(s->e)) dem(s->e, full(s->e->size ? s->e->size : 1));
      }
      if (b.cond) dem(b.cond, full(b.cond->size));
    }
    while (!work.empty()) {
      int v = work.back();
      work.pop_back();
      Var& x = f.vars[(size_t)v];
      if (x.phi >= 0) {
        for (int a : f.bl[(size_t)x.block].phi[(size_t)x.phi].args)
          if (a >= 0) req(a, need[(size_t)v]);
      } else if (x.def && x.def->dst == v && !hasEffect(x.def->e)) {
        dem(x.def->e, need[(size_t)v]);
      }
    }
    bool ch = false;
    std::vector<u8> shrunk(f.vars.size(), 0);
    bool any = false;
    gone.assign(f.vars.size(), 0);
    for (auto& b : f.bl) {
      for (Phi& p : b.phi)
        if (!need[(size_t)p.dst]) p.dead = true, ch = true, gone[(size_t)p.dst] = 1;
      for (Stmt* s : b.st) {
        if (s->k == Stmt::Eval && !s->dead && f.dv.traces && s->e->is(Op::Intrin) && !strncmp(s->e->name, "__cpuid", 7)) s->dead = true, ch = true;
        if (s->k != Stmt::Set) continue;
        if (s->dst2 >= 0 && !need[(size_t)s->dst2]) gone[(size_t)s->dst2] = 1, s->dst2 = -1, ch = true;
        if (s->dst >= 0 && !need[(size_t)s->dst]) {
          ch = true, gone[(size_t)s->dst] = 1;
          if (s->dst2 >= 0) {
            s->dst = s->dst2, s->dst2 = -1;
            if (s->e->is(Op::Call)) s->e->call->sig.retFloat = true, s->e->size = 8;
          } else if (hasEffect(s->e) && !(f.dv.traces && s->e->is(Op::Intrin) && !strncmp(s->e->name, "__cpuid", 7))) {  // sanal koddan çözülen fonksiyonda sonucu kullanılmayan cpuid koruyucunun artığıdır
            s->dst = -1, s->k = Stmt::Eval;
            while ((s->e->is(Op::ZExt) || s->e->is(Op::SExt) || s->e->is(Op::Extract)) && s->e->n == 1) s->e = s->e->k[0];
          } else {
            s->dead = true;
          }
        }
      }
    }
    if (ch)
      for (auto& b : f.bl) {
        for (Stmt* s : b.st) {
          if (s->dead) continue;
          if (hasGone(s->e)) s->e = dropGone(s->e);
          if (s->addr && hasGone(s->addr)) s->addr = dropGone(s->addr);
        }
        if (b.cond && hasGone(b.cond)) b.cond = dropGone(b.cond);
      }
    for (size_t v = 0; v < f.vars.size(); v++) {
      Var& x = f.vars[v];
      if (!need[v] || (x.phi < 0 && !x.def && x.kind != VK::Param)) continue;
      int h = 63;
      while (!(need[v] >> h & 1)) h--;
      int s = 1;
      while (s < h + 1) s *= 2;
      if (s >= x.size) continue;
      if (x.def && x.def->dst == (int)v && (x.def->e->is(Op::Call) || (x.def->e->is(Op::Result) && x.def->e->call->sig.known)) && x.def->e->size == x.size) continue;
      if (x.kind == VK::Param) {
        ParamInfo& p = f.sig.params[(size_t)x.slot];
        if (f.sig.known || (!p.code.empty() && p.kind != ParamInfo::Xmm)) continue;
        if (p.kind == ParamInfo::Xmm) {  // yazmacın tamamı kopyalansa da yalnız alt parçası kullanılıyor: double / float
          if (s != 4 && s != 8) continue;
          p.isFloat = true, p.code.clear(), p.type.clear();
        }
        p.size = (u8)s;
      }
      x.size = (u8)s, shrunk[v] = 1, any = true;
    }
    if (any) {
      ch = true;
      for (auto& b : f.bl) {
        for (Stmt* s : b.st) {
          if (s->dead) continue;
          s->e = resize(s->e);
          if (s->addr) s->addr = resize(s->addr);
          if (s->k == Stmt::Set && s->dst >= 0 && s->e->size != f.vars[(size_t)s->dst].size) {
            const int want = f.vars[(size_t)s->dst].size;
            if (s->e->is(Op::Result)) s->e->size = (u8)want;
            else if (s->e->is(Op::Call) && s->dst2 < 0 && s->e->size < want) s->e = f.zx(s->e, want);
            else if (!s->e->is(Op::Call) || s->e->size > want) s->e = simplify(f, f.ext(s->e, 0, want));
          }
        }
        if (b.cond) b.cond = resize(b.cond);
      }
    }
    index();
    return ch;
  }

  // ---------------------------------------------------------------- yığın hücreleri
  struct Acc {
    i64 off;
    int size;
    bool write, saved = false;
  };
  struct Region {
    i64 lo, hi;
  };
  std::vector<Region> regions;
  static i64 S(E e) { return (i64)e->val; }

  // Değişken argümanlı fonksiyonun gövdesi: adlandırılmamış argümanlara va_start üzerinden erişilir
  void varargBody() {
    if (!f.sig.varargs) return;
    i64 va = f.ps;
    for (auto& p : f.sig.params) va += f.x64 ? 8 : std::max<int>(4, (p.size + 3) & ~3);
    std::function<E(E)> fix = [&](E e) -> E {
      if (e->is(Op::Stack) && S(e) >= va) {
        E b = f.intrin("__va_start", f.ps, {});
        return S(e) == va ? b : f.bin(Op::Add, f.ps, b, f.c((u64)(S(e) - va), f.ps));
      }
      for (u32 i = 0; i < e->n; i++) e->k[i] = fix(e->k[i]);
      return e;
    };
    for (auto& b : f.bl) {
      for (Stmt* s : b.st) {
        if (s->k == Stmt::Store && s->addr->is(Op::Stack) && S(s->addr) >= va && s->e->is(Op::Var) && f.vars[(size_t)s->e->var].kind == VK::Entry) {
          s->dead = true;
          continue;
        }
        s->e = fix(s->e);
        if (s->addr) s->addr = fix(s->addr);
      }
      if (b.cond) b.cond = fix(b.cond);
    }
  }

  bool isCookie(E x) const { return x->is(Op::Load) && x->k[0]->isC() && f.I.securityCookie && x->k[0]->val == f.I.securityCookie; }
  E defOf(E x) const {
    for (int g = 0; g < 8 && x->is(Op::Var); g++) {
      const Stmt* d = f.vars[(size_t)x->var].def;
      if (!d || d->k != Stmt::Set || d->dst != x->var) break;
      x = d->e;
    }
    return x;
  }

  // GCC'nin yığın koruması: "yerel = __stack_chk_guard; ... if (yerel != __stack_chk_guard) __stack_chk_fail()"
  void dropGuard() {
    if (!f.P.stackGuard) return;
    index();
    auto guard = [&](E x) {
      x = defOf(x);
      return x->is(Op::Load) && x->size == f.ps && x->k[0]->isC(f.P.stackGuard);
    };
    std::function<E(E)> fix = [&](E e) -> E {
      if (e->n == 2 && (guard(e->k[0]) || guard(e->k[1]))) {
        if (e->is(Op::Sub) || e->is(Op::Xor) || e->is(Op::Ne)) return f.c(0, e->size);
        if (e->is(Op::Eq)) return f.c(1, e->size);
        if (e->is(Op::Flags)) e->k[0] = f.c(0, e->k[0]->size), e->k[1] = f.c(0, e->k[1]->size);
        return e;
      }
      for (u32 i = 0; i < e->n; i++) e->k[i] = fix(e->k[i]);
      return e;
    };
    for (int bi : rpo) {
      Block& b = f.bl[(size_t)bi];
      for (Stmt* s : b.st) {
        if (s->k == Stmt::Store && s->addr->is(Op::Stack) && guard(s->e)) { s->dead = true; continue; }
        s->e = fix(s->e);
        if (s->addr) s->addr = fix(s->addr);
      }
      if (b.cond) b.cond = fix(b.cond);
    }
    index();
  }

  // x86 SEH / C++ istisna kaydı: fs:[0] zincirine eklenen kayıt ve durum numaraları derleyicinin işidir
  void dropSeh() {
    if (f.x64) return;
    index();
    auto isWr = [](const Stmt* s) { return s->e->is(Op::Intrin) && !strcmp(s->e->name, "__writefsdword") && s->e->k[0]->isC(0); };
    i64 rec = 0;
    bool found = false;
    for (int bi : rpo)
      for (Stmt* s : f.bl[(size_t)bi].st)
        if (!found && isWr(s) && s->e->k[1]->is(Op::Stack)) rec = S(s->e->k[1]), found = true;
    if (!found && f.F.ehFrame)  // gövdenin sonunda sahibinin kaydı kaldırılır: "mov ecx, [ebp-10h] / mov fs:[0], ecx"
      for (int bi : rpo)
        for (Stmt* s : f.bl[(size_t)bi].st)
          if (isWr(s) && defOf(s->e->k[1])->is(Op::Load) && defOf(s->e->k[1])->k[0]->is(Op::Stack)) s->dead = true, found = true;
    if (found && !rec) return index();
    if (!found) return;
    // Kayıt: önceki kayıt, işleyici (sabit adres), durum
    Stmt *prev = nullptr, *hand = nullptr;
    for (int bi : rpo)
      for (Stmt* s : f.bl[(size_t)bi].st) {
        if (s->k != Stmt::Store || !s->addr->is(Op::Stack)) continue;
        E v = defOf(s->e);
        if (!prev && S(s->addr) == rec && v->is(Op::Intrin) && !strcmp(v->name, "__readfsdword")) prev = s;
        if (!hand && S(s->addr) == rec + 4 && v->isC() && f.I.isCode(v->val)) hand = s;
      }
    if (!prev || !hand) return;
    f.sehHandler = defOf(hand->e)->val;
    for (int bi : rpo)
      for (Stmt* s : f.bl[(size_t)bi].st) {
        if (isWr(s)) s->dead = true;
        if (s->k == Stmt::Store && s->addr->is(Op::Stack)) {
          const i64 o = S(s->addr);
          if (s == prev || s == hand) s->dead = true;
          if (o >= rec + 8 && o < rec + 12 && s->e->isC()) s->dead = true;                        // durum numarası
          if (o == rec - 4 && s->e->is(Op::Stack)) s->dead = true;                                // saklanan esp
          E v = defOf(s->e);
          if (o >= rec + 8 && o < rec + 24 && v->is(Op::Xor) && (isCookie(defOf(v->k[0])) || isCookie(defOf(v->k[1])))) s->dead = true;  // kapsam tablosu ^ çerez
        }
      }
    index();
  }

  // x64: aday yığın argümanı ancak her yolda, araya başka çağrı girmeden bu çağrı için yazılmışsa argümandır
  bool writtenFor(int bi, int ix, i64 off, int size) const {
    std::vector<u8> seen(f.bl.size(), 0);
    std::vector<std::pair<int, int>> todo{{bi, ix}};
    while (!todo.empty()) {
      auto [b, i] = todo.back();
      todo.pop_back();
      bool hit = false;
      for (; i-- > 0 && !hit;) {
        const Stmt* s = f.bl[(size_t)b].st[(size_t)i];
        if (s->dead) continue;
        if (s->k == Stmt::Store && s->addr->is(Op::Stack) && S(s->addr) < off + size && off < S(s->addr) + s->e->size) hit = true;
        else if (s->e->is(Op::Call)) return false;
      }
      if (hit) continue;
      if (f.bl[(size_t)b].pred.empty()) return false;
      for (int p : f.bl[(size_t)b].pred)
        if (!seen[(size_t)p]) seen[(size_t)p] = 1, todo.push_back({p, (int)f.bl[(size_t)p].st.size()});
    }
    return true;
  }
  // Çağrıdan sonra, yeniden yazılmadan okunan yer çağrılana ait olamaz: yerel değişkendir
  bool readLater(int bi, size_t ix, i64 off, int size, const std::vector<u8>& cand) const {
    std::vector<u8> seen(f.bl.size(), 0);
    std::vector<std::pair<int, size_t>> todo{{bi, ix + 1}};
    while (!todo.empty()) {
      auto [b, i] = todo.back();
      todo.pop_back();
      const Block& bl = f.bl[(size_t)b];
      bool stop = false, hit = false;
      auto look = [&](E x) {
        if (x) walk(x, [&](E q) { hit |= q->is(Op::Load) && q->k[0]->is(Op::Stack) && S(q->k[0]) < off + size && off < S(q->k[0]) + q->size; });
      };
      for (; i < bl.st.size() && !stop; i++) {
        const Stmt* s = bl.st[i];
        if (s->dead || (s->k == Stmt::Set && s->dst >= 0 && cand[(size_t)s->dst])) continue;  // başka bir çağrının aday argümanı
        look(s->e), look(s->k == Stmt::Store && !s->addr->is(Op::Stack) ? s->addr : nullptr);
        if (hit) return true;
        stop = s->k == Stmt::Store && s->addr->is(Op::Stack) && S(s->addr) < off + size && off < S(s->addr) + s->e->size;  // yeni değer (4 baytlık da olabilir)
      }
      if (stop) continue;
      look(bl.cond);
      if (hit) return true;
      for (int t : bl.succ)
        if (!seen[(size_t)t]) seen[(size_t)t] = 1, todo.push_back({t, 0});
    }
    return false;
  }
  void stackArgs() {
    std::vector<int> usedBy(f.vars.size(), 0);
    // Yalnız tahmini argüman olarak kullanılan yüklemeler
    std::vector<u8> cand(f.vars.size(), 0);
    if (f.x64)
      for (int bi : rpo)
        for (Stmt* s : f.bl[(size_t)bi].st) {
          if (s->dead || !s->e->is(Op::Call) || s->e->call->fixed < 0) continue;
          for (u32 i = s->e->call->indirect + (u32)s->e->call->fixed; i < s->e->n; i++)
            if (s->e->k[i]->is(Op::Var) && defOf(s->e->k[i])->is(Op::Load)) cand[(size_t)s->e->k[i]->var] = 1;
        }
    eachExpr([&](E& e) { walk(e, [&](E x) { if (x->is(Op::Var)) usedBy[(size_t)x->var]++; }); });
    bool any = false;
    for (int bi : rpo) {
      Block& b = f.bl[(size_t)bi];
      for (size_t ix = 0; ix < b.st.size(); ix++) {
        E e = b.st[ix]->e;
        if (b.st[ix]->dead || !e->is(Op::Call)) continue;
        CallInfo& ci = *e->call;
        for (u32 i = ci.indirect; i < e->n && i - ci.indirect < ci.sig.params.size(); i++) {
          if (ci.sig.params[i - ci.indirect].kind != ParamInfo::Stack) continue;
          E a = defOf(e->k[i]);
          if (!a->is(Op::Load) || !a->k[0]->is(Op::Stack)) continue;
          if (f.x64 && ci.fixed >= 0 && i >= ci.indirect + (u32)ci.fixed && (!writtenFor(bi, (int)ix, S(a->k[0]), a->size) || readLater(bi, ix, S(a->k[0]), a->size, cand))) {
            e->n = i;
            ci.sig.params.resize(i - ci.indirect);
            any = true;
            break;
          }
          any |= forwardArg(b, ix, e, i, a, usedBy);
        }
      }
    }
    if (any) compact(), index();
  }
  // Çağrı için yığına yazılan değer doğrudan argüman olur; yazma da kalkar (yer artık çağrılana aittir)
  bool forwardArg(Block& b, size_t ix, E call, u32 i, E a, std::vector<int>& usedBy) {
    const i64 off = S(a->k[0]);
    const Stmt* own = call->k[i]->is(Op::Var) ? f.vars[(size_t)call->k[i]->var].def : nullptr;
    if (own && own->dst >= 0 && usedBy[(size_t)own->dst] > 1) return false;
    const bool pair = f.ps == 4 && a->size == 8;  // x86'da 64 bitlik değer iki ayrı yazmayla geçirilir
    Stmt* half[2] = {};
    for (size_t j = ix; j-- > 0;) {
      Stmt* s = b.st[j];
      if (s->dead || s == own) continue;
      if (s->k == Stmt::Store && s->addr->is(Op::Stack) && S(s->addr) < off + a->size && off < S(s->addr) + s->e->size) {
        if (s->e->size > a->size || !(s->e->is(Op::Var) || pure(s->e)) || countNodes(s->e, 12) > 8) return false;
        if (pair && s->e->size == 4 && (S(s->addr) == off || S(s->addr) == off + 4)) {
          Stmt*& h = half[S(s->addr) == off ? 0 : 1];
          if (!h) h = s;
          if (!half[0] || !half[1]) continue;
          call->k[i] = simplify(f, f.bin(Op::Concat, 8, half[1]->e, half[0]->e));
          half[0]->dead = half[1]->dead = true;
          if (own) const_cast<Stmt*>(own)->dead = true;
          return true;
        }
        if (half[0] || half[1] || S(s->addr) != off || (s->e->size != a->size && (f.ps == 4 || s->e->size < 4))) return false;
        call->k[i] = s->e->size == a->size ? s->e : f.zx(s->e, a->size);
        s->dead = true;
        if (own) const_cast<Stmt*>(own)->dead = true;
        return true;
      }
      if (s->e->is(Op::Call)) return false;
      bool reads = false;
      auto touch = [&](E p, i64 len) { reads |= p->is(Op::Stack) && S(p) < off + a->size && off < S(p) + len; };
      auto look = [&](E x) {
        walk(x, [&](E q) {
          if (q->is(Op::Load)) touch(q->k[0], q->size);
          if (!q->is(Op::Intrin) || !hasEffect(q)) return;
          // "mov edi, esp / rep movsd": yapı, itilmiş yerin üzerine kopyalanıyor
          const bool copy = !strcmp(q->name, "memcpy");
          if (q->n == 3 && q->k[2]->isC() && (copy || !strncmp(q->name, "__stos", 6))) {
            const i64 len = (i64)q->k[2]->val * (copy || q->name[6] == 'b' ? 1 : q->name[6] == 'w' ? 2 : q->name[6] == 'd' ? 4 : 8);
            touch(q->k[0], len);
            if (copy) touch(q->k[1], len);
          } else {
            for (u32 g = 0; g < q->n; g++) touch(q->k[g], 1ll << 30);
          }
        });
      };
      look(s->e);
      if (s->addr) look(s->addr);
      if (reads) return false;
    }
    return false;
  }

  // Sonucu kullanılmayan, etkisiz atamalar
  void dropUnused() {
    std::vector<int> work2;
    auto drop = [&](Stmt* s) {
      if (s->dead || s->k != Stmt::Set || s->dst < 0 || f.vars[(size_t)s->dst].uses || (s->dst2 >= 0 && f.vars[(size_t)s->dst2].uses) || hasEffect(s->e)) return;
      s->dead = true;
      walk(s->e, [&](E x) {
        if (x->is(Op::Var) && --f.vars[(size_t)x->var].uses == 0) work2.push_back(x->var);
      });
    };
    for (auto& b : f.bl)
      for (Stmt* s : b.st) drop(s);
    while (!work2.empty()) {
      const int v = work2.back();
      work2.pop_back();
      if (Stmt* d = f.vars[(size_t)v].def) drop(d);
    }
    index();
  }

  // Önce adresi alınan bütün nesnelerin altında kalan sıradan hücreler değişken olur (sayaçlar, saklanan işaretçiler);
  // böylece dizilerin ayrılması sırasında indekslerin aralıkları bilinir. Sonra nesneler ayrılır, kalanlar yükseltilir.
  // [girişteki sp]: dönüş adresi. Üzerine yazılmıyorsa okuyan komut _ReturnAddress() istiyordur
  void returnAddress() {
    if (f.F.ehFrame) return;
    bool hit = false, bad = false;
    auto look = [&](E e) {
      walk(e, [&](E x) {
        if (x->is(Op::Load) && x->k[0]->is(Op::Stack) && S(x->k[0]) == 0 && x->size == f.ps) hit = true;
      });
    };
    for (Block& b : f.bl) {
      for (Stmt* s : b.st) {
        if (s->dead) continue;
        look(s->e);
        if (s->addr) look(s->addr);
        if (s->k == Stmt::Store && s->addr->is(Op::Stack) && S(s->addr) < f.ps && S(s->addr) + s->e->size > 0) bad = true;
      }
      if (b.cond) look(b.cond);
    }
    if (!hit || bad) return;
    std::function<E(E)> put = [&](E e) -> E {
      if (e->is(Op::Load) && e->k[0]->is(Op::Stack) && S(e->k[0]) == 0 && e->size == f.ps) return f.intrin("_ReturnAddress", f.ps, {});
      for (u32 i = 0; i < e->n; i++) e->k[i] = put(e->k[i]);
      return e;
    };
    for (Block& b : f.bl) {
      for (Stmt* s : b.st) {
        if (s->dead) continue;
        s->e = put(s->e);
        if (s->addr) s->addr = put(s->addr);
      }
      if (b.cond) b.cond = put(b.cond);
    }
    index();
  }
  // Değer bu fonksiyonda hiç kurulmamış: girişte yazmaçta ne varsa o
  bool neverSet(E a) const {
    while ((a->is(Op::Extract) || a->is(Op::ZExt)) && a->aux == 0) a = a->k[0];
    if (a->is(Op::Undef)) return true;
    if (!a->is(Op::Var)) return false;
    const Var& v = f.vars[(size_t)a->var];
    if (v.kind == VK::Entry) return true;
    if (v.phi >= 0) {
      const auto& in = f.bl[(size_t)v.block].phi[(size_t)v.phi].args;
      return std::all_of(in.begin(), in.end(), [](int x) { return x < 0; });
    }
    if (!v.def || v.def->dst != a->var) return false;
    E d = v.def->e;
    while ((d->is(Op::Extract) || d->is(Op::ZExt)) && d->aux == 0) d = d->k[0];
    return d->is(Op::Undef) || (d->is(Op::Var) && f.vars[(size_t)d->var].kind == VK::Entry);
  }
  // "push ebx": çağıranın yazmacı saklanıyor (dönüşte geri alınır)
  bool savesReg(const Stmt* s) const {
    x86::Insn in;
    return s->va && f.P.decode(s->va, in) && in.mn == x86::I_push && in.op[0].isGpr() && neverSet(s->e);
  }

  void promoteStack() {
    returnAddress();
    varargBody();
    dropSeh();
    dropGuard();
    stackArgs();
    headDone.assign(f.sig.params.size(), 0);
    if (!f.exact && promote(true))
      for (int i = 0; i < 6 && sweep(0); i++) index();
    if (!f.exact) speculate();
    promote(false);
    // "push ecx" ile yalnız yer açılmış ya da çağıranın yazmacı saklanmış (dönüşte geri alınır): yazılan değerin anlamı yok
    for (Block& b : f.bl)
      for (Stmt* s : b.st)
        if (!s->dead && s->k == Stmt::Store && s->addr->is(Op::Stack) && (defOf(s->e)->is(Op::Undef) || savesReg(s))) s->dead = true;
    index();
    f.anchored = true;
  }
  // Dizilerin arasında kalan sayaçlar (x86'da sık): önce değişken yapılır, sonra dizi erişimlerinin aralıkları bulunup
  // bu hücrelere hiç uğramadıkları denetlenir. Kanıtlanamayan hücre için her şey geri alınır.
  struct Cand {
    i64 off;
    int size;
  };
  std::vector<Cand> spec;
  struct Snap {
    std::vector<Block> bl;
    std::vector<Var> vars;
    std::vector<u8> head;
    std::vector<i64> bounds;
  };
  Snap save() {
    Snap s{f.bl, f.vars, headDone, frameBounds};
    for (Block& b : s.bl) {
      for (Stmt*& t : b.st) {
        Stmt* n = new (f.alloc(sizeof(Stmt))) Stmt(*t);
        n->e = f.clone(t->e);
        if (t->addr) n->addr = f.clone(t->addr);
        t = n;
      }
      if (b.cond) b.cond = f.clone(b.cond);
    }
    return s;
  }
  static bool hasStack(E e) {
    bool hit = false;
    walk(e, [&](E x) { hit |= x->is(Op::Stack); });
    return hit;
  }
  void speculate() {
    index();
    struct Use {
      int size = 0, reads = 0, writes = 0;
    };
    std::map<i64, Use> cell;
    std::vector<std::pair<i64, i64>> plain;
    i64 wideLow = INT64_MAX, otherLow = INT64_MAX;
    std::vector<i64> bases;
    auto access = [&](i64 off, int size, bool write) {
      Use& u = cell[off];
      if (u.size && u.size != size) u.size = -1;
      if (!u.size) u.size = size;
      (write ? u.writes : u.reads)++;
      plain.push_back({off, off + size});
    };
    std::function<void(E, bool)> look = [&](E e, bool addr) {
      if (e->is(Op::Stack)) {
        bases.push_back(S(e));
        (addr ? wideLow : otherLow) = std::min(addr ? wideLow : otherLow, S(e));
        return;
      }
      if (e->is(Op::Load)) {
        if (e->k[0]->is(Op::Stack)) return access(S(e->k[0]), e->size, false);
        return look(e->k[0], true);
      }
      for (u32 i = 0; i < e->n; i++) look(e->k[i], addr && (e->is(Op::Add) || e->is(Op::Sub)));
    };
    for (int bi : rpo) {
      Block& b = f.bl[(size_t)bi];
      for (Stmt* s : b.st) {
        if (s->k == Stmt::Store) {
          if (s->addr->is(Op::Stack)) access(S(s->addr), s->e->is(Op::Var) && f.vars[(size_t)s->e->var].kind == VK::Entry ? -1 : s->e->size, true);
          else look(s->addr, true);
        }
        look(s->e, false);
      }
      if (b.cond) look(b.cond, false);
    }
    if (wideLow == INT64_MAX) return;
    std::vector<Cand> cs;
    std::sort(bases.begin(), bases.end());
    for (auto& [off, u] : cell) {
      if (off >= 0 || off < wideLow || off >= otherLow || !u.reads || !u.writes || (u.size != 4 && u.size != 8)) continue;
      int hits = 0;
      for (auto& [a, z] : plain) hits += a < off + u.size && off < z;
      const auto at = std::lower_bound(bases.begin(), bases.end(), off);
      if (hits == u.reads + u.writes && (at == bases.end() || *at >= off + u.size)) cs.push_back({off, u.size});
    }
    for (int g = 0; g < 4 && !cs.empty() && cs.size() < 64; g++) {
      Snap old = save();
      spec = cs;
      promote(true);
      spec.clear();
      for (int i = 0; i < 6 && sweep(0); i++) index();
      index();
      const Ranges rg(f, dom);
      std::vector<u8> bad(cs.size(), 0);
      auto check = [&](E ad, int size, int b) {
        if (ad->is(Op::Stack) || !hasStack(ad)) return;
        const Range r = rg.at(ad, b);
        for (size_t i = 0; i < cs.size(); i++) {
          const bool above = r.sp && !r.none && r.lo >= cs[i].off + cs[i].size, below = r.sp && !r.none && r.hi < 1ll << 28 && r.hi + size <= cs[i].off;
          if (!above && !below) bad[i] = 1;
        }
      };
      for (int bi : rpo) {
        const Block& b = f.bl[(size_t)bi];
        auto loads = [&](E e) {
          walk(e, [&](E x) {
            if (x->is(Op::Load)) check(x->k[0], x->size, bi);
          });
        };
        for (const Stmt* s : b.st) {
          loads(s->e);
          if (s->addr) loads(s->addr), check(s->addr, s->e->size, bi);
        }
        if (b.cond) loads(b.cond);
      }
      if (std::count(bad.begin(), bad.end(), 1) == 0) return;
      f.bl = std::move(old.bl), f.vars = std::move(old.vars), headDone = std::move(old.head), frameBounds = std::move(old.bounds);
      index();
      grow();
      std::vector<Cand> left;
      for (size_t i = 0; i < cs.size(); i++)
        if (!bad[i]) left.push_back(cs[i]);
      cs = std::move(left);
    }
  }
  std::vector<u8> headDone;       // değeri yerine konmuş yığın parametreleri
  std::vector<i64> frameBounds;   // nesnelerin aşamayacağı yerler: saklanan yazmaçlar, çerez
  bool promote(bool early) {
    index();
    regions.clear();
    std::vector<Acc> acc;
    std::map<i64, i64> esc;  // başlangıç -> bilinen boyut (0: bilinmiyor)
    auto escape = [&](i64 off, i64 size) {
      auto [it, fresh] = esc.try_emplace(off, size);
      if (!fresh) it->second = !size || !it->second ? 0 : std::max(it->second, size);
    };
    std::function<void(E, i64)> visit = [&](E e, i64 hint) {
      if (e->is(Op::Stack)) return escape(S(e), hint);
      if (e->is(Op::Load) && e->k[0]->is(Op::Stack)) return (void)acc.push_back({S(e->k[0]), e->size, false});
      if (e->is(Op::Xor) && e->size == f.ps) {  // çerez ^ esp: adres dışarı verilmiş sayılmaz
        for (u32 i = 0; i < 2; i++)
          if (!e->k[i]->is(Op::Stack)) visit(e->k[i], 0);
        return;
      }
      if (e->is(Op::Call)) {
        const u32 base = e->call->indirect;
        for (u32 i = 0; i < e->n; i++) {
          i64 h = 0;
          if (i >= base && i - base < e->call->sig.params.size()) {
            const std::string& c = e->call->sig.params[i - base].code;
            if (c.size() > 1 && c[0] == 'p' && c != "pv" && c != "pc1" && c != "pw2" && c != "pu1" && c != "pi1") h = ApiParam::sizeOfCode(c.substr(1), f.x64);
          }
          visit(e->k[i], h);
        }
        return;
      }
      if (e->is(Op::Intrin) && e->n == 3 && e->k[2]->isC() && (!strcmp(e->name, "memcpy") || !strncmp(e->name, "__stos", 6))) {
        i64 u = e->name[0] == 'm' ? 1 : e->name[6] == 'b' ? 1 : e->name[6] == 'w' ? 2 : e->name[6] == 'd' ? 4 : 8;
        visit(e->k[0], (i64)e->k[2]->val * u);
        visit(e->k[1], e->name[0] == 'm' ? (i64)e->k[2]->val : 0);
        return;
      }
      for (u32 i = 0; i < e->n; i++) visit(e->k[i], 0);
    };
    // Saklanan yazmaçlar ve çerez: nesneler buradan öteye uzanmaz
    std::vector<i64>& bounds = frameBounds;
    if (bounds.empty()) bounds.push_back(0);
    for (int bi : rpo)
      for (Stmt* s : f.bl[(size_t)bi].st) {
        if (s->k != Stmt::Store || !s->addr->is(Op::Stack)) continue;
        std::function<bool(E, int)> ck = [&](E x, int d) {
          x = defOf(x);
          return isCookie(x) || (d < 3 && x->is(Op::Xor) && (ck(x->k[0], d + 1) || ck(x->k[1], d + 1)));
        };
        if (ck(s->e, 0)) s->dead = true, bounds.push_back(S(s->addr));  // çerez atılır
        else if (s->e->is(Op::Var) && f.vars[(size_t)s->e->var].kind == VK::Entry) bounds.push_back(S(s->addr));
      }
    index();
    dropUnused();
    std::vector<std::pair<i64, i64>> own;
    const bool split = !early && !f.exact && splitFrame(f, rpo, bounds, own);
    for (int bi : rpo) {
      Block& b = f.bl[(size_t)bi];
      for (Stmt* s : b.st) {
        if (s->k == Stmt::Store && s->addr->is(Op::Stack)) {
          bool saved = s->e->is(Op::Var) && f.vars[(size_t)s->e->var].kind == VK::Entry;
          acc.push_back({S(s->addr), s->e->size, true, saved});
          visit(s->e, 0);
          continue;
        }
        if (s->addr) visit(s->addr, 0);
        visit(s->e, 0);
      }
      if (b.cond) visit(b.cond, 0);
    }
    std::sort(bounds.begin(), bounds.end());
    bounds.erase(std::unique(bounds.begin(), bounds.end()), bounds.end());
    if (early && !spec.empty()) {  // yalnız aday hücreler yükseltilir
      i64 at = -(1ll << 40);
      for (const Cand& c : spec) {
        if (c.off > at) regions.push_back({at, c.off});
        at = c.off + c.size;
      }
      regions.push_back({at, 1ll << 40});
      esc.clear();
    } else if (early) {
      if (!esc.empty() && esc.begin()->first < 0) regions.push_back({esc.begin()->first, 0});
      if (auto it = esc.lower_bound(0); it != esc.end()) regions.push_back({it->first, 1 << 30});
      if (regions.empty()) return false;
      esc.clear();
    }
    if (split) esc.clear();
    for (auto& [lo, hi] : own) regions.push_back({lo, hi});
    // Bölgeler
    auto written = [&](i64 lo, i64 hi) {
      for (auto& a : acc)
        if (a.write && a.off < hi && lo < a.off + a.size) return true;
      return false;
    };
    for (auto it = esc.begin(); it != esc.end(); ++it) {
      i64 lo = it->first, hi = lo + 0x100000;
      auto nx = std::next(it);
      if (nx != esc.end()) hi = nx->first;
      auto bd = std::upper_bound(bounds.begin(), bounds.end(), lo);
      if (bd != bounds.end() && *bd < hi) hi = *bd;
      if (it->second) {  // boyutu bilinen nesne; ardında doğrudan yazılmadan okunan hücre varsa o da nesneye aittir
        i64 end = lo + it->second;
        for (bool ch = true; ch;) {
          ch = false;
          for (auto& a : acc)
            if (!a.write && a.off >= end && a.off < hi && a.off <= end + 8 && !written(a.off, a.off + a.size)) end = a.off + a.size, ch = true;
        }
        hi = std::min(hi, std::max(end, lo + 1));
        if (nx != esc.end() && lo + it->second > nx->first) hi = nx->first;
      }
      if (!regions.empty() && regions.back().hi > lo) regions.back().hi = std::max(regions.back().hi, hi);
      else regions.push_back({lo, hi});
    }
    // Nesneler ayrılamadıysa (ya da birebir çeviri isteniyorsa) yerel alan tek parça kalır: adres hesapları her durumda doğru olur
    if (!early && !split && regions.size() > 1) {
      f.wholeFrame = true;
      Region one{0, INT64_MIN};
      for (auto& r : regions)
        if (r.lo < 0) {
          const auto bd = std::upper_bound(bounds.begin(), bounds.end(), r.lo);
          one.lo = std::min(one.lo, r.lo), one.hi = std::max(one.hi, bd != bounds.end() ? std::max(*bd, r.hi) : r.hi);
        }
      std::erase_if(regions, [](const Region& r) { return r.lo < 0; });
      if (one.lo < one.hi) regions.insert(regions.begin(), one);
    }
    // Adresi alınan parametre, parametre alanının sonunu aşamaz
    if (!early && !f.sig.varargs) {
      i64 end = f.F.go ? 8 : f.x64 ? 0x28 : 4;
      if (f.F.go)  // yazmaçtaki parametrelerin saklama yerleri yığındakilerin (ve sonuçların) ardındadır
        for (auto& p : f.sig.params) end = std::max<i64>(end, (p.kind == ParamInfo::Stack ? p.where + p.size : end) + 8);
      for (auto& p : f.sig.params)
        if (p.kind == ParamInfo::Stack) end = std::max<i64>(end, p.where + std::max<i64>(f.ps, p.size));
      for (auto& r : regions)
        if (r.lo >= 0 && r.lo < end) r.hi = std::min(r.hi, end);
    }
    // Bölgeye kısmen giren erişimler bölgeyi büyütür
    for (bool ch = true; ch;) {
      ch = false;
      for (auto& a : acc)
        for (auto& r : regions)
          if (a.off < r.hi && r.lo < a.off + a.size && (a.off < r.lo || a.off + a.size > r.hi)) r.lo = std::min(r.lo, a.off), r.hi = std::max(r.hi, a.off + a.size), ch = true;
      std::sort(regions.begin(), regions.end(), [](auto& x, auto& y) { return x.lo < y.lo; });
      for (size_t i = 0; i + 1 < regions.size();)
        if (regions[i].hi > regions[i + 1].lo) regions[i].hi = std::max(regions[i].hi, regions[i + 1].hi), regions.erase(regions.begin() + (ptrdiff_t)i + 1), ch = true;
        else i++;
    }
    auto inRegion = [&](i64 off) {
      for (auto& r : regions)
        if (off >= r.lo && off < r.hi) return true;
      return false;
    };
    if (!early)
      for (auto& r : regions) f.frame.push_back({r.lo, r.hi});
    std::erase_if(acc, [&](const Acc& a) { return inRegion(a.off); });
    if (early && acc.empty()) return false;
    // Hücreler
    std::sort(acc.begin(), acc.end(), [](auto& x, auto& y) { return x.off < y.off; });
    struct Cell {
      i64 off;
      int size, var;
    };
    std::vector<Cell> cells;
    const int lo = (int)f.vars.size();
    for (size_t i = 0; i < acc.size();) {
      i64 a = acc[i].off, e = a + acc[i].size;
      size_t j = i + 1;
      while (j < acc.size() && acc[j].off < e) e = std::max(e, acc[j].off + acc[j].size), j++;
      std::set<i64> cut{a, e};
      int big = 0;
      for (size_t k = i; k < j; k++)
        if (acc[k].write) big = std::max(big, acc[k].size);
      for (size_t k = i; k < j; k++) {
        if (acc[k].write && (acc[k].size >= 4 || big < 4)) cut.insert(acc[k].off), cut.insert(acc[k].off + acc[k].size);
        if (!big) cut.insert(acc[k].off), cut.insert(acc[k].off + acc[k].size);
      }
      // Küçük yazmalar daha büyük bir hücrenin içindeyse sınır oluşturmaz; dışındaysa kendi hücresi olur
      for (size_t k = i; k < j; k++)
        if (acc[k].write && acc[k].size < 4 && big >= 4) {
          bool in = false;
          for (size_t q = i; q < j; q++) in |= acc[q].size >= 4 && acc[q].off <= acc[k].off && acc[k].off + acc[k].size <= acc[q].off + acc[q].size;
          if (!in) cut.insert(acc[k].off), cut.insert(acc[k].off + acc[k].size);
        }
      for (auto it = cut.begin(); std::next(it) != cut.end(); ++it) {
        i64 p = *it, q = *std::next(it);
        while (p < q) {
          int s = 32;
          while (s > q - p || (s <= 8 && (p & (s - 1)) && s > 1 && s != q - p)) s /= 2;
          cells.push_back({p, s, f.newVar(VK::Slot, s)});
          f.vars.back().slot = (i32)p;
          p += s;
        }
      }
      i = j;
    }
    const int hiV = (int)f.vars.size();
    grow();
    auto cellAt = [&](i64 off) {
      auto it = std::upper_bound(cells.begin(), cells.end(), off, [](i64 v, const Cell& c) { return v < c.off; });
      return (size_t)(it - cells.begin()) - 1;
    };
    std::function<E(i64, int)> read = [&](i64 off, int size) -> E {
      size_t i = cellAt(off);
      const Cell& c = cells[i];
      if (off + size <= c.off + c.size) return f.ext(f.v(c.var), (int)(off - c.off), size);
      if (size >= 2 && !(size & 1)) return f.bin(Op::Concat, size, read(off + size / 2, size / 2), read(off, size / 2));
      return f.undef(size);
    };
    std::function<E(E)> rewrite = [&](E e) -> E {
      if (e->is(Op::Load) && e->k[0]->is(Op::Stack) && !inRegion(S(e->k[0]))) return read(S(e->k[0]), e->size);
      for (u32 i = 0; i < e->n; i++) e->k[i] = rewrite(e->k[i]);
      return e;
    };
    for (int bi : rpo) {
      Block& b = f.bl[(size_t)bi];
      std::vector<Stmt*> out;
      for (Stmt* s : b.st) {
        if (s->dead) continue;
        s->e = rewrite(s->e);
        if (s->addr) s->addr = rewrite(s->addr);
        if (s->k == Stmt::Store && s->addr->is(Op::Stack) && !inRegion(S(s->addr))) {
          i64 off = S(s->addr);
          const int size = s->e->size;
          E val = s->e;
          std::vector<size_t> cs;
          for (size_t i = cellAt(off); i < cells.size() && cells[i].off < off + size; i++) cs.push_back(i);
          if (cs.size() > 1 && !trivial(val)) {
            int t = f.newVar(VK::Temp, size);
            grow();
            out.push_back(newSet(t, val, s->va));
            val = f.v(t);
          }
          for (size_t i : cs) {
            const Cell& c = cells[i];
            E v;
            if (c.off >= off && c.off + c.size <= off + size) v = f.ext(cs.size() > 1 ? f.clone(val) : val, (int)(c.off - off), c.size);
            else if (c.off <= off && off + size <= c.off + c.size) v = f.ins(f.v(c.var), val, (int)(off - c.off));
            else {  // çapraz örtüşme: bayt bayt
              v = f.v(c.var);
              for (int k = 0; k < c.size; k++)
                if (c.off + k >= off && c.off + k < off + size) v = f.ins(v, f.ext(f.clone(val), (int)(c.off + k - off), 1), k);
            }
            out.push_back(newSet(c.var, simplify(f, v), s->va));
          }
          continue;
        }
        out.push_back(s);
      }
      b.st = std::move(out);
      if (b.cond) b.cond = rewrite(b.cond);
    }
    // Yığından gelen parametreler
    std::vector<Stmt*> head;
    for (size_t i = 0; i < f.sig.params.size(); i++) {
      const ParamInfo& p = f.sig.params[i];
      if (p.kind != ParamInfo::Stack || headDone[i]) continue;
      const int pv = f.paramVars[i], ps = std::max<int>(p.size, f.ps);
      bool mem = false, part = false;  // part: yuvanın boş kalan baytlarında başka bir yerel değişken duruyor ([ebp+17h])
      for (auto& r : regions) {
        mem |= p.where < r.hi && r.lo < p.where + ps;
        part |= r.lo >= p.where + std::max<int>(p.size, 1) && r.lo < p.where + ps;
      }
      if (part) {
        mem = false;
        for (auto& r : regions) mem |= p.where < r.hi && r.lo < p.where + std::max<int>(p.size, 1);
      }
      if (mem && early) continue;
      headDone[i] = 1;
      if (mem) {
        Stmt* s = newSet(-1, f.v(pv), f.F.va);
        s->k = Stmt::Store, s->addr = f.stack(p.where);
        head.push_back(s);
        continue;
      }
      for (auto& c : cells) {
        if (c.off >= p.where + ps || c.off + c.size <= p.where) continue;
        if (c.off >= p.where) {
          head.push_back(newSet(c.var, simplify(f, f.ext(f.zx(f.v(pv), std::max<int>(ps, (int)(c.off - p.where) + c.size)), (int)(c.off - p.where), c.size)), f.F.va));
        } else {  // hücre önceki parametreden başlıyor: bu parametre onun ortasına düşer
          const int at = (int)(p.where - c.off), k = std::min(ps, c.size - at);
          E v = f.v(pv);
          head.push_back(newSet(c.var, simplify(f, f.ins(f.v(c.var), k < v->size ? f.ext(v, 0, k) : f.zx(v, k), at)), f.F.va));
        }
      }
    }
    f.bl[0].st.insert(f.bl[0].st.begin(), head.begin(), head.end());
    // İstisna gövdeleri sahibinin yığınını okur: orada kurulmamış değer, dışarıdan gelen bir değişkendir
    std::map<int, int> outer;
    if (hiV > lo) buildSSA(f, lo, hiV, [&](int r) {
      if (!f.F.ehFrame) return -1;
      auto [it, fresh] = outer.try_emplace(r, -1);
      if (fresh) {
        const i32 at = f.vars[(size_t)r].slot;
        it->second = f.newVar(VK::Entry, f.vars[(size_t)r].size);
        f.vars[(size_t)it->second].slot = at, f.vars[(size_t)it->second].block = 0;
      }
      return it->second;
    });
    grow();
    index();
    return true;
  }

  // ---------------------------------------------------------------- çağrı argümanları
  void pruneCalls() {
    index();
    eachExpr([&](E& e) {
      walk(e, [&](E x) {
        if (x->is(Op::Insert) && x->size <= 8 && neverSet(x->k[0])) {  // "mov al, [x] / push eax": üst baytlar hiç yazılmamış
          E v = f.zx(x->k[1], x->size);
          if (x->aux) v = f.bin(Op::Shl, x->size, v, f.c((u64)x->aux * 8, 1));
          *x = *v;
        }
        // cpuid: ecx yalnız alt yapraklı sorgularda okunur
        if (!x->is(Op::Intrin) || x->n != 2 || strncmp(x->name, "__cpuid_", 8)) return;
        const u32 leaf = x->k[0]->isC() ? (u32)x->k[0]->val : 4;
        if (!(leaf == 4 || leaf == 7 || (leaf >= 0xB && leaf <= 0x24) || leaf >= 0x8000001D) || neverSet(x->k[1])) x->n = 1;
      });
    });
    // Aday argümanlar dışındaki kullanımlar
    std::vector<int> solid(f.vars.size(), 0);
    std::function<void(E)> count = [&](E e) {
      if (e->is(Op::Var)) solid[(size_t)e->var]++;
      u32 n = e->n;
      if (e->is(Op::Call) && e->call->fixed >= 0) n = std::min<u32>(n, (u32)(e->call->fixed + e->call->indirect));
      for (u32 i = 0; i < n; i++)
        if (!e->is(Op::Call) || !unread(*e->call, i)) count(e->k[i]);
    };
    eachExpr([&](E& e) { count(e); });
    for (auto& b : f.bl)
      for (auto& p : b.phi)
        for (int a : p.args)
          if (a >= 0) solid[(size_t)a]++;
    std::unordered_set<int> claimed;
    for (int bi : rpo) {
      Block& b = f.bl[(size_t)bi];
      for (Stmt* s : b.st) {
        if (!s->e->is(Op::Call)) continue;
        E e = s->e;
        CallInfo& ci = *e->call;
        const u32 base = ci.indirect, first = base + (u32)ci.fixed;
        auto rank = [&](E a) -> int {  // 0: yok, 1: belki, 2: kesin
          while ((a->is(Op::Extract) || a->is(Op::ZExt)) && a->aux == 0) a = a->k[0];
          if (a->is(Op::Undef)) return 0;
          if (a->is(Op::Concat)) return 2;
          if (!a->is(Op::Var)) return 2;
          const Var& v = f.vars[(size_t)a->var];
          if (v.kind == VK::Entry) return 0;
          if (claimed.count(a->var)) return 0;
          if (v.phi >= 0) {
            for (int x : f.bl[(size_t)v.block].phi[(size_t)v.phi].args)
              if (x < 0) return 0;
            return 1;
          }
          if (!v.def) return 1;
          E d = v.def->e;
          if (d->is(Op::Undef)) return 0;
          if (d->is(Op::Var) && f.vars[(size_t)d->var].kind == VK::Entry) return 0;
          if (d->is(Op::ZExt)) d = d->k[0];
          if (d->is(Op::Var) && f.vars[(size_t)d->var].kind == VK::Param && f.vars[(size_t)d->var].reg == v.reg && v.kind == VK::Reg) return 1;
          return solid[(size_t)a->var] ? 1 : 2;
        };
        // Çağrılanın okumadığı parametre: çağıran bilerek kurmadıysa orada duran değerin anlamı yok
        for (u32 i = base; i < e->n; i++) {
          if (!unread(ci, i) || e->k[i]->isC()) continue;
          const bool stack = ci.sig.params[i - base].kind == ParamInfo::Stack;
          const bool set = stack && f.x64 && e->k[i]->is(Op::Load) ? storedFor(b, s, e->k[i]->k[0]) : !neverSet(e->k[i]);
          if (!set) e->k[i] = f.c(0, e->k[i]->size);
        }
        if (ci.fixed < 0) continue;
        if (f.x64 && ci.sig.guessed && ci.sig.conv == 'x' && ci.sig.params.size() >= 12 && ci.sig.params.back().kind == ParamInfo::Xmm && e->n - base == ci.sig.params.size()) {
          for (u32 k = (u32)ci.fixed; k < 4; k++) {  // sırası xmm ile mi geçiriliyor?
            E x = e->k[e->n - 4 + k];
            if (rank(e->k[base + k]) == 2 || rank(x) != 2) continue;
            const E d = defOf(x);
            const int size = d->is(Op::ZExt) && d->k[0]->size == 4 ? 4 : 8;
            ParamInfo& p = ci.sig.params[k];
            p.kind = ParamInfo::Xmm, p.where = (i32)k, p.size = (u8)size, p.isFloat = true;
            e->k[base + k] = simplify(f, f.ext(x, 0, size));
          }
          e->n -= 4, ci.sig.params.resize(ci.sig.params.size() - 4);
        }
        u32 keep = first;
        bool byFormat = false;
        if (ci.sig.varargs && ci.fixed > 0) {
          E fm = e->k[first - 1];
          for (int g = 0; g < 8 && fm->is(Op::Var); g++) {
            Stmt* d = f.vars[(size_t)fm->var].def;
            if (!d || d->dst != fm->var || (!trivial(d->e))) break;
            fm = d->e;
          }
          const StringItem* str = fm->isC() ? f.P.stringAt(fm->val) : nullptr;
          std::string txt;
          if (str) txt = str->text;
          else if (fm->isC() && f.I.contains(fm->val)) txt = f.I.readCString(fm->val, 512);
          std::vector<const char*> kinds;
          if (fm->isC() && (str || f.I.contains(fm->val)) && formatArgs(txt, str && str->wide, kinds)) {
            byFormat = true;
            // scanf türü: her biçim için bir adres verilir. "%f" iki değil tek dword alıyorsa ya da hepsi adresse öyledir
            size_t wide = 0;
            for (const char* k : kinds) wide += !f.x64 && ApiParam::sizeOfCode(k, f.x64) > 4 ? 2 : 1;
            auto address = [&](E a) {
              for (int g = 0; g < 6 && a->is(Op::Var) && f.vars[(size_t)a->var].def && f.vars[(size_t)a->var].def->dst == a->var; g++) a = f.vars[(size_t)a->var].def->e;
              return a->is(Op::Stack) || (a->is(Op::Add) && a->k[0]->is(Op::Stack) && a->k[1]->isC()) || (a->isC() && f.I.contains(a->val) && !readOnly(a) && !f.I.isCode(a->val));
            };
            bool scan = !kinds.empty() && !f.x64 && wide != kinds.size() && e->n - first == kinds.size();
            if (!scan && !kinds.empty() && e->n - first >= kinds.size()) {
              scan = true;
              for (size_t k = 0; k < kinds.size(); k++) scan &= strcmp(kinds[k], "pc1") && strcmp(kinds[k], "pw2") && address(e->k[first + k]);
            }
            std::vector<E> args(e->k, e->k + first);
            std::vector<ParamInfo> ps(ci.sig.params.begin(), ci.sig.params.begin() + ci.fixed);
            u32 at = first;
            for (const char* k : kinds) {
              const bool text = k[0] == 'p';
              const int sz = scan ? f.ps : ApiParam::sizeOfCode(k, f.x64);
              if (at >= e->n) break;
              ParamInfo p = ci.sig.params[at - base];
              E a = e->k[at++];
              if (!f.x64 && sz == 8 && at < e->n) a = f.bin(Op::Concat, 8, e->k[at++], a);
              p.code = scan && !text ? std::string("p") + (!strcmp(k, "f8") ? "f4" : k) : std::string(k);
              p.size = (u8)sz, p.isFloat = !scan && k[0] == 'f';
              args.push_back(simplify(f, f.ext(a, 0, std::min<int>(sz, a->size))));
              ps.push_back(p);
            }
            e->k = (E*)f.alloc(args.size() * sizeof(E));
            e->n = keep = (u32)args.size();
            for (u32 i = 0; i < e->n; i++) e->k[i] = args[i];
            ci.sig.params = ps;
          }
        }
        if (!byFormat) {
          int top = -1;
          std::vector<int> r;
          for (u32 i = first; i < e->n; i++) {
            const ParamInfo& p = ci.sig.params[i - base];
            int k = rank(e->k[i]);
            if (f.x64 && p.kind == ParamInfo::Stack && e->k[i]->is(Op::Load)) k = storedFor(b, s, e->k[i]->k[0]) ? 2 : 0;
            if (!f.x64 && p.kind == ParamInfo::Stack) k = 2;  // itilen her değer argümandır
            if (!f.x64 && p.kind == ParamInfo::Gpr && k == 1) k = usesInTarget(e, e->k[i]) ? 2 : 0;
            r.push_back(k);
            if (f.x64 && k == 0 && (i - base >= 4 || (ci.sig.conv != 'g' && neverSet(e->k[i])))) break;  // argümanlar sıralı: biri kurulmamışsa ardındakiler başka çağrının
            if (k == 2) top = (int)r.size() - 1;
          }
          if (ci.sig.conv == 'g') {
            keep = first + (u32)(top + 1);
          } else if (f.x64) {
            if (top < 0 && !r.empty() && r[0] == 1 && ci.fixed == 0) top = 0;
            keep = first + (u32)(top + 1);
          } else {  // x86: yazmaç adayı tutulmuyorsa çıkar
            std::vector<E> args(e->k, e->k + first);
            std::vector<ParamInfo> ps(ci.sig.params.begin(), ci.sig.params.begin() + ci.fixed);
            for (size_t i = 0; i < r.size(); i++)
              if (r[i]) args.push_back(e->k[first + i]), ps.push_back(ci.sig.params[first + i - base]);
            bool cx = !ps.empty() && ps.size() > (size_t)ci.fixed && ps[(size_t)ci.fixed].kind == ParamInfo::Gpr;
            if (ci.sig.guessed) ci.sig.conv = cx ? 't' : ci.sig.pops ? 's' : 'c';
            for (size_t i = 0; i < args.size(); i++) e->k[i] = args[i];
            keep = (u32)args.size();
            ci.sig.params = ps;
          }
        }
        // Yığına yazılan argümanlar bu çağrıya aittir
        for (u32 i = first; i < e->n; i++)
          if (i - base < ci.sig.params.size() && ci.sig.params[i - base].kind == ParamInfo::Stack)
            walk(e->k[i], [&](E x) {
              if (x->is(Op::Var)) claimed.insert(x->var);
            });
        e->n = keep;
        if (ci.sig.params.size() > keep - base) ci.sig.params.resize(keep - base);
        ci.fixed = -1;
      }
    }
    index();
  }
  static bool unread(const CallInfo& c, u32 arg) {
    const u32 k = arg - (u32)c.indirect;
    return arg >= (u32)c.indirect && k < c.sig.params.size() && c.sig.params[k].filler && c.sig.conv != 'g';
  }
  // Bölgede kalan argüman yeri bu çağrıdan hemen önce mi yazıldı?
  static bool storedFor(const Block& b, const Stmt* call, E addr) {
    bool past = false;
    for (size_t i = b.st.size(); i--;) {
      const Stmt* s = b.st[i];
      if (s == call) { past = true; continue; }
      if (!past || s->dead) continue;
      if (s->k == Stmt::Store && sameExpr(s->addr, addr)) return true;
      if (s->e->is(Op::Call)) return false;
    }
    return false;
  }
  // Çağrı hedefi bu nesneden mi okunuyor (sanal çağrı)?
  bool usesInTarget(E call, E obj) const {
    if (!call->call->indirect) return false;
    while (obj->is(Op::Extract) || obj->is(Op::ZExt)) obj = obj->k[0];
    if (!obj->is(Op::Var)) return false;
    bool hit = false;
    std::function<void(E, int)> go = [&](E e, int d) {
      if (hit || d > 6) return;
      if (e->is(Op::Var)) {
        if (e->var == obj->var) { hit = true; return; }
        const Var& v = f.vars[(size_t)e->var];
        if (v.def && v.def->dst == e->var) go(v.def->e, d + 1);
        return;
      }
      for (u32 i = 0; i < e->n; i++) go(e->k[i], d);
    };
    go(call->k[0], 0);
    return hit;
  }

  // ---------------------------------------------------------------- akış sadeleştirme
  void dropPred(int b, int p) {  // b'nin öncüllerinden bir p kenarını siler
    auto& pr = f.bl[(size_t)b].pred;
    for (size_t i = 0; i < pr.size(); i++)
      if (pr[i] == p) {
        pr.erase(pr.begin() + (ptrdiff_t)i);
        for (Phi& x : f.bl[(size_t)b].phi) x.args.erase(x.args.begin() + (ptrdiff_t)i);
        return;
      }
  }
  void kill(int b) {  // ulaşılamayan blok
    Block& k = f.bl[(size_t)b];
    std::vector<int> s = std::move(k.succ);
    k.succ.clear(), k.st.clear(), k.phi.clear(), k.cond = nullptr, k.term = Term::Stop, k.cases.clear();
    for (int x : s) dropPred(x, b);
  }
  int argFrom(const Phi& p, int b, int from) const {
    const auto& pr = f.bl[(size_t)b].pred;
    for (size_t i = 0; i < pr.size(); i++)
      if (pr[i] == from) return p.args[i];
    return -2;
  }
  bool sameArg(int a, int b) const {
    if (a == b) return true;
    if (a < 0 || b < 0) return a < 0 && b < 0;
    const Stmt *x = f.vars[(size_t)a].def, *y = f.vars[(size_t)b].def;
    return x && y && x->dst == a && y->dst == b && f.vars[(size_t)a].size == f.vars[(size_t)b].size && (x->e->isC() || x->e->is(Op::Stack)) && sameExpr(x->e, y->e);
  }
  bool live(int b) const { return b == 0 || !f.bl[(size_t)b].pred.empty(); }
  // Girişten ulaşılamayan bloklar (yalnız birbirine dönen döngüler dahil) kaldırılır
  bool purge() {
    std::vector<u8> seen(f.bl.size(), 0);
    std::vector<int> todo{0};
    seen[0] = 1;
    while (!todo.empty()) {
      const int b = todo.back();
      todo.pop_back();
      for (int s : f.bl[(size_t)b].succ)
        if (!seen[(size_t)s]) seen[(size_t)s] = 1, todo.push_back(s);
    }
    bool ch = false;
    for (size_t i = 0; i < f.bl.size(); i++)
      if (!seen[i] && !f.bl[i].succ.empty()) kill((int)i), ch = true;
    return ch;
  }

  bool cfg() {
    index();
    bool any = false;
    for (bool ch = true; ch;) {
      ch = purge();
      for (size_t i = 0; i < f.bl.size(); i++) {
        const int bi = (int)i;
        Block& b = f.bl[i];
        if (!live(bi)) {
          if (!b.succ.empty()) kill(bi), ch = true;
          continue;
        }
        if (b.term == Term::If && b.cond->isC()) {
          int drop = b.cond->val ? 1 : 0, d = b.succ[(size_t)drop], k = b.succ[(size_t)(1 - drop)];
          if (d == k) {
            // Aynı bloğa iki kenar: hangisinin düştüğü phi'de önemli
            auto& pr = f.bl[(size_t)d].pred;
            std::vector<size_t> at;
            for (size_t q = 0; q < pr.size(); q++)
              if (pr[q] == bi) at.push_back(q);
            size_t rm = at.size() > (size_t)drop ? at[(size_t)drop] : at[0];
            pr.erase(pr.begin() + (ptrdiff_t)rm);
            for (Phi& x : f.bl[(size_t)d].phi) x.args.erase(x.args.begin() + (ptrdiff_t)rm);
          } else {
            dropPred(d, bi);
          }
          b.succ = {k}, b.term = Term::Goto, b.cond = nullptr;
          ch = true;
          continue;
        }
        if (b.term == Term::If && b.succ[0] == b.succ[1]) {
          bool same = true;
          int s = b.succ[0];
          for (Phi& x : f.bl[(size_t)s].phi) {
            std::vector<int> v;
            for (size_t q = 0; q < x.args.size(); q++)
              if (f.bl[(size_t)s].pred[q] == bi) v.push_back(x.args[q]);
            same &= v.size() < 2 || sameArg(v[0], v[1]);
          }
          if (same && !hasEffect(b.cond)) {  // iki kolu aynı dalın koşulu yalnız okuyorsa (PEB'e bakan koruyucu artığı) düşer
            dropPred(s, bi);
            b.succ = {s}, b.term = Term::Goto, b.cond = nullptr;
            ch = true;
            continue;
          }
        }
        // Tek öncüllü tek ardıl: birleştir
        if (b.term == Term::Goto && b.succ.size() == 1) {
          int s = b.succ[0];
          Block& t = f.bl[(size_t)s];
          if (s != bi && s != 0 && t.pred.size() == 1) {
            for (Phi& x : t.phi) b.st.push_back(newSet(x.dst, x.args[0] < 0 ? f.undef(f.vars[(size_t)x.dst].size) : simplify(f, f.zx(f.v(x.args[0]), f.vars[(size_t)x.dst].size)), t.va));
            b.st.insert(b.st.end(), t.st.begin(), t.st.end());
            b.term = t.term, b.cond = t.cond, b.succ = t.succ, b.cases = t.cases, b.dflt = t.dflt, b.sw = t.sw, b.tva = t.tva;
            for (int q : t.succ)
              for (int& r : f.bl[(size_t)q].pred)
                if (r == s) r = bi;
            t.succ.clear(), t.pred.clear(), t.st.clear(), t.phi.clear(), t.cond = nullptr, t.term = Term::Stop, t.cases.clear();
            ch = true;
            continue;
          }
          // Boş blok: öncülleri doğrudan ardıla bağla
          if (s != bi && b.st.empty() && b.phi.empty() && bi != 0) {
            bool ok = true;
            for (int p : b.pred) {
              if (p == bi) ok = false;
              for (Phi& x : t.phi) {
                int a = argFrom(x, s, p);
                if (a != -2 && !sameArg(a, argFrom(x, s, bi))) ok = false;
              }
              if (std::count(b.pred.begin(), b.pred.end(), p) > 1 && !t.phi.empty()) ok = false;
              if (f.bl[(size_t)p].term == Term::Switch && std::find(f.bl[(size_t)p].succ.begin(), f.bl[(size_t)p].succ.end(), s) != f.bl[(size_t)p].succ.end()) ok = false;
            }
            if (ok) {
              std::vector<int> args;
              for (Phi& x : t.phi) args.push_back(argFrom(x, s, bi));
              std::vector<int> ps = b.pred;
              dropPred(s, bi);
              for (int p : ps) {
                for (int& q : f.bl[(size_t)p].succ)
                  if (q == bi) {
                    q = s;
                    t.pred.push_back(p);
                    for (size_t k = 0; k < t.phi.size(); k++) t.phi[k].args.push_back(args[k]);
                    break;
                  }
              }
              b.pred.clear(), b.succ.clear(), b.term = Term::Stop;
              ch = true;
              continue;
            }
          }
        }
        if (b.term == Term::Goto && b.succ.size() == 1 && constBlock(bi)) { ch = true; continue; }
        if (b.term == Term::If && shortCircuit(bi)) { ch = true; continue; }
        if (b.term == Term::If && switchGuard(bi)) { ch = true; continue; }
      }
      any |= ch;
    }
    if (any) index();
    return any;
  }

  // Yalnız sabit atayan ortak blok ("v = 0" için goto) öncüllerine dağıtılır
  bool constBlock(int bi) {
    Block& b = f.bl[(size_t)bi];
    const int s = b.succ[0];
    if (bi == 0 || s == bi || b.st.empty() || b.st.size() > 2 || !b.phi.empty() || b.pred.size() < 2 || b.pred.size() > 4) return false;
    Block& t = f.bl[(size_t)s];
    if (t.phi.empty() || dom.dominates(s, bi)) return false;
    for (Stmt* q : b.st)
      if (q->k != Stmt::Set || !q->e->isC() || q->dst < 0 || q->dst2 >= 0) return false;
    bool any = false;
    for (int p : std::vector<int>(b.pred)) {
      if (b.pred.size() < 2) break;
      const auto& ps = f.bl[(size_t)p].succ;
      if (f.bl[(size_t)p].term == Term::Switch || std::count(ps.begin(), ps.end(), bi) != 1 || std::find(ps.begin(), ps.end(), s) != ps.end()) continue;
      if (!any) {  // sabitler her yeri gören girişe taşınır
        auto& e = f.bl[0].st;
        e.insert(e.begin(), b.st.begin(), b.st.end());
      }
      any = true;
      std::vector<int> args;
      for (Phi& x : t.phi) args.push_back(argFrom(x, s, bi));
      dropPred(bi, p);
      for (int& q : f.bl[(size_t)p].succ)
        if (q == bi) q = s;
      t.pred.push_back(p);
      for (size_t k = 0; k < t.phi.size(); k++) t.phi[k].args.push_back(args[k]);
    }
    if (any) b.st.clear();
    return any;
  }

  // A: if (c1) X ; B(boş): if (c2) X ; Y   ->   if (c1 || c2) X ; Y
  bool shortCircuit(int ai) {
    Block& a = f.bl[(size_t)ai];
    for (int side = 0; side < 2; side++) {
      const int bi = a.succ[(size_t)(1 - side)], x = a.succ[(size_t)side];
      if (bi == ai || x == ai || bi == x) continue;
      Block& b = f.bl[(size_t)bi];
      if (b.term != Term::If || b.pred.size() != 1 || !b.phi.empty()) continue;
      bool empty = true;
      for (Stmt* s : b.st) empty &= s->dead;
      if (!empty || countNodes(a.cond, 60) + countNodes(b.cond, 60) >= 60) continue;
      for (int t = 0; t < 2; t++) {
        if (b.succ[(size_t)t] != x || b.succ[(size_t)(1 - t)] == x) continue;
        bool same = true;
        for (Phi& p : f.bl[(size_t)x].phi) same &= sameArg(argFrom(p, x, ai), argFrom(p, x, bi));
        if (!same) continue;
        // side==0: c1 doğruysa X; side==1: c1 yanlışsa X
        E c1 = side == 0 ? a.cond : simplify(f, f.un(Op::LNot, 1, a.cond));
        E c2 = t == 0 ? b.cond : simplify(f, f.un(Op::LNot, 1, b.cond));
        const int y = b.succ[(size_t)(1 - t)];
        dropPred(x, bi);
        for (int& r : f.bl[(size_t)y].pred)
          if (r == bi) r = ai;
        a.cond = fold(f, f.bin(Op::LOr, 1, c1, c2));
        a.succ = {x, y};
        a.tva = b.tva;
        b.pred.clear(), b.succ.clear(), b.cond = nullptr, b.term = Term::Stop, b.st.clear();
        return true;
      }
    }
    return false;
  }

  // if (x > N) default ; switch (x)
  static E stripExt(E e) {
    while (e->is(Op::ZExt) || e->is(Op::SExt)) e = e->k[0];
    return e;
  }
  bool switchGuard(int ai) {
    Block& a = f.bl[(size_t)ai];
    for (int side = 0; side < 2; side++) {
      const int si = a.succ[(size_t)side], di = a.succ[(size_t)(1 - side)];
      if (si == ai || si == di) continue;
      Block& s = f.bl[(size_t)si];
      if (s.term != Term::Switch || s.sw < 0 || s.pred.size() != 1 || !s.phi.empty() || !s.st.empty() || s.dflt >= 0 || s.cases.empty()) continue;
      E c = a.cond;
      if (!c->is(Op::ULt) && !c->is(Op::ULe) && !c->is(Op::SLt) && !c->is(Op::SLe) && !c->is(Op::Eq) && !c->is(Op::Ne)) continue;
      E x = c->k[0]->isC() ? c->k[1] : c->k[0];
      if (!c->k[0]->isC() && !c->k[1]->isC()) continue;
      // Aynı indeks mi? (sabit kaydırma ve genişletme farkı olabilir)
      auto base = [&](E e, i64& off) {
        e = stripExt(e);
        off = 0;
        if (e->is(Op::Add) && e->k[1]->isC()) off = signExt(e->k[1]->val, e->size), e = stripExt(e->k[0]);
        while (e->is(Op::Extract) && e->aux == 0) e = e->k[0];
        return e;
      };
      i64 o1, o2;
      E p = base(x, o1), q = base(s.cond, o2);
      if (!sameExpr(p, q)) continue;
      bool same = true;
      for (Phi& ph : f.bl[(size_t)di].phi) {
        int v = argFrom(ph, di, si);
        if (v != -2 && !sameArg(v, argFrom(ph, di, ai))) same = false;
      }
      if (!same) continue;
      // Birleştir: a artık switch
      a.term = Term::Switch, a.cond = s.cond, a.sw = s.sw, a.cases = s.cases, a.tva = s.tva;
      std::vector<int> ns = s.succ;
      bool had = std::find(ns.begin(), ns.end(), di) != ns.end();
      if (had) {
        dropPred(di, si);
        a.dflt = (int)(std::find(ns.begin(), ns.end(), di) - ns.begin());
        std::erase_if(a.cases, [&](auto& t) { return t.second == a.dflt; });
      } else {
        a.dflt = (int)ns.size();
        ns.push_back(di);
      }
      a.succ = ns;
      for (int t : s.succ)
        if (t != di)
          for (int& r : f.bl[(size_t)t].pred)
            if (r == si) r = ai;
      s.pred.clear(), s.succ.clear(), s.cond = nullptr, s.term = Term::Stop, s.cases.clear();
      return true;
    }
    return false;
  }

  // Sıfırla/işaretle genişletilmiş değer taşıyan değişkenleri asıl genişliğine indirir (indeks olarak kullanılan
  // 32 bitlik sayaçlar gibi)
  bool unextend() {
    std::vector<u8> z(f.vars.size(), 0);  // aday genişlik
    auto isCand = [&](const Var& v) { return !v.dead && v.size >= 4 && v.size <= 8; };
    auto widthOf = [&](E e, int self) -> int {  // e'nin sıfırla genişlediği boyut; 0: bilinmiyor, -1: her şeye uyar
      if (e->isC()) return e->size == 8 && f.I.sectionAt(e->val) ? 0 : e->val <= 0xFF ? -1 : e->val <= 0xFFFF ? -2 : e->val <= 0xFFFFFFFF ? -4 : 0;  // düşük tabanlı programda adres
      if (e->is(Op::ZExt)) return isBool(e->k[0]) ? 0 : e->k[0]->size;
      if (e->is(Op::Var) && e->var != self) return z[(size_t)e->var];
      return 0;
    };
    for (size_t i = 0; i < f.vars.size(); i++) {
      const Var& v = f.vars[i];
      if (!isCand(v)) continue;
      if (v.phi >= 0) z[i] = v.size == 8 ? 4 : 0;  // iyimser; aşağıda elenir
      else if (v.def && v.def->dst == (int)i && v.def->dst2 < 0) {
        int w = widthOf(v.def->e, (int)i);
        z[i] = (u8)(w > 0 && w < v.size ? w : 0);
        if (w < 0 && phiUse[i] && v.size == 8 && w >= -4) z[i] = 4;
      }
    }
    for (bool ch = true; ch;) {
      ch = false;
      for (size_t i = 0; i < f.vars.size(); i++) {
        const Var& v = f.vars[i];
        if (!z[i] || v.phi < 0) continue;
        for (int a : f.bl[(size_t)v.block].phi[(size_t)v.phi].args) {
          if (a < 0 || a == (int)i) continue;
          if (z[(size_t)a] != z[i]) { z[i] = 0, ch = true; break; }
        }
      }
      // phi'nin argümanı daraltılıp kendisi daraltılmıyorsa boyut uyuşmaz
      for (size_t i = 0; i < f.vars.size(); i++) {
        const Var& v = f.vars[i];
        if (v.phi < 0 || z[i]) continue;
        for (int a : f.bl[(size_t)v.block].phi[(size_t)v.phi].args)
          if (a >= 0 && z[(size_t)a]) z[(size_t)a] = 0, ch = true;
      }
    }
    bool any = false;
    for (size_t i = 0; i < f.vars.size(); i++)
      if (z[i]) f.vars[i].size = z[i], any = true;
    if (!any) return false;
    for (auto& b : f.bl) {
      for (Stmt* s : b.st) {
        if (s->dead) continue;
        s->e = resize(s->e);
        if (s->addr) s->addr = resize(s->addr);
        if (s->k == Stmt::Set && s->dst >= 0 && s->e->size > f.vars[(size_t)s->dst].size && !s->e->is(Op::Call)) s->e = simplify(f, f.ext(s->e, 0, f.vars[(size_t)s->dst].size));
      }
      if (b.cond) b.cond = resize(b.cond);
    }
    index();
    return true;
  }

  // İmzası bilinmeyen çağrının sonucu yazmaç boyunda sayılır; yalnız alt parçası okunuyorsa sonuç o kadardır: "(int)v1" yerine "v1"
  void narrowCalls() {
    std::vector<u8> width(f.vars.size(), 0);
    auto cand = [&](E e) { return e->is(Op::Call) && e->size >= 4 && e->size <= 8 && e->call->sig.guessed && !e->call->sig.retFloat && e->call->sig.more.empty() && e->call->sig.conv != 'g'; };
    auto round = [](int n) { return n <= 2 ? n : n <= 4 ? 4 : 8; };
    std::vector<u8> made(f.vars.size(), 0);
    auto see = [&](auto&& self, E e, int want) -> void {
      if (e->is(Op::Var)) width[(size_t)e->var] = std::max<u8>(width[(size_t)e->var], (u8)std::min(want ? want : (int)e->size, 16));
      if (e->is(Op::Result)) width[(size_t)e->k[0]->var] = 16;
      for (u32 i = 0; i < e->n; i++) self(self, e->k[i], e->is(Op::Extract) ? e->aux + e->size : 0);
    };
    for (auto& b : f.bl) {
      for (auto& p : b.phi)
        for (int a : p.args)
          if (a >= 0) width[(size_t)a] = 16;
      for (Stmt* s : b.st)
        if (!s->dead && s->k == Stmt::Set && s->dst >= 0 && s->dst2 < 0 && cand(s->e) && f.vars[(size_t)s->dst].size == s->e->size && f.vars[(size_t)s->dst].phi < 0) made[(size_t)s->dst]++;
    }
    eachExpr([&](E& e) { see(see, e, 0); });
    for (auto& b : f.bl)
      for (Stmt* s : b.st) {
        if (s->dead || s->k != Stmt::Set || s->dst < 0 || s->dst2 >= 0 || !cand(s->e)) continue;
        const int w = round(width[(size_t)s->dst]);
        if (made[(size_t)s->dst] != 1 || !w || w >= s->e->size) made[(size_t)s->dst] = 0;
        else made[(size_t)s->dst] = 0x80, f.vars[(size_t)s->dst].size = (u8)w, s->e->size = (u8)w, s->e->call->sig.retSize = (u8)w;
      }
    eachExpr([&](E& e) {
      auto fix = [&](auto&& self, E& x) -> void {
        for (u32 i = 0; i < x->n; i++) self(self, x->k[i]);
        if (x->is(Op::Var) && made[(size_t)x->var] == 0x80) x->size = f.vars[(size_t)x->var].size;
        if (!x->is(Op::Extract) || x->aux) return;
        E c = x->k[0];
        if (cand(c) && x->size < c->size) c->size = x->size, c->call->sig.retSize = x->size;  // "(int)islem(a)" -> islem(a)
        if (c->size == x->size && (c->is(Op::Call) || (c->is(Op::Var) && made[(size_t)c->var] == 0x80))) x = c;
      };
      fix(fix, e);
    });
  }

  // Dallı derleyici kalıpları: x % 2^k (işaretli)
  bool phiIdioms() {
    bool ch = false;
    for (int ji : rpo) {
      Block& j = f.bl[(size_t)ji];
      if (j.pred.size() < 2) continue;
      for (Phi& p : j.phi) {
        if (p.dead || p.args.size() != 2) continue;
        for (int k = 0; k < 2; k++) {
          const int a = p.args[(size_t)k], b = p.args[(size_t)(1 - k)];
          if (a < 0 || b < 0) continue;
          const Stmt *da = f.vars[(size_t)a].def, *db = f.vars[(size_t)b].def;
          if (!da || !db || da->dst != a || db->dst != b) continue;
          E x = da->e, y = db->e;
          // Koşul biçimi: a' = x & (işaret | 2^k-1) ; phi(a' != 0, ((a' - 1) | ~(2^k-1)) != -1)
          if ((x->is(Op::Ne) || x->is(Op::Eq)) && x->op == y->op && x->k[0]->is(Op::Var) && x->k[1]->isC(0) && y->k[0]->is(Op::Or) && y->k[0]->k[1]->isC() && y->k[1]->isC()) {
            const int av = x->k[0]->var;
            const Stmt* dv = f.vars[(size_t)av].def;
            E z = y->k[0]->k[0], m = dv && dv->dst == av ? dv->e : nullptr;
            const int s = x->k[0]->size;
            if (m && m->is(Op::And) && m->k[1]->isC() && z->is(Op::Add) && z->k[1]->isC(maskOf(s)) && z->k[0]->is(Op::Var) && z->k[0]->var == av && y->k[1]->val == maskOf(s)) {
              const u64 sign = 1ull << (s * 8 - 1), low = m->k[1]->val & ~sign;
              if ((m->k[1]->val & sign) && !(low & (low + 1)) && y->k[0]->k[1]->val == (maskOf(s) & ~low) && pure(m)) {
                Stmt* n = newSet(p.dst, f.bin(x->op, 1, f.bin(Op::SMod, s, f.clone(m->k[0]), f.c(low + 1, s)), f.c(0, s)), da->va);
                p.dead = true, ch = true;
                j.st.insert(j.st.begin(), n);
                break;
              }
            }
          }
          // a = x & (işaret | 2^k-1) ; b = ((a - 1) | ~(2^k-1)) + 1
          if (!x->is(Op::And) || !x->k[1]->isC() || !y->is(Op::Add) || !y->k[1]->isC(1) || !y->k[0]->is(Op::Or) || !y->k[0]->k[1]->isC()) continue;
          const int s = x->size;
          const u64 sign = 1ull << (s * 8 - 1), low = x->k[1]->val & ~sign;
          if (!(x->k[1]->val & sign) || (low & (low + 1)) || y->k[0]->k[1]->val != (maskOf(s) & ~low)) continue;
          E z = y->k[0]->k[0];
          if (!z->is(Op::Add) || !z->k[1]->isC(maskOf(s)) || !z->k[0]->is(Op::Var) || z->k[0]->var != a) continue;
          const int pb = j.pred[(size_t)(1 - k)], pa = j.pred[(size_t)k];
          if (f.vars[(size_t)b].block != pb || f.bl[(size_t)pb].pred.size() != 1 || f.bl[(size_t)pb].pred[0] != pa) continue;
          Stmt* n = newSet(p.dst, f.bin(Op::SMod, s, f.clone(x->k[0]), f.c(low + 1, s)), da->va);
          p.dead = true, ch = true;
          j.st.insert(j.st.begin(), n);
          break;
        }
      }
    }
    if (ch) index();
    return ch;
  }

  // "if (!p) p = 0": kenarda değeri zaten bilinen değişken, sabitin yerine geçer
  bool knownArgs() {
    bool ch = false;
    for (int ji : rpo) {
      Block& j = f.bl[(size_t)ji];
      for (Phi& p : j.phi) {
        if (p.dead) continue;
        for (size_t i = 0; i < p.args.size(); i++) {
          const int a = p.args[i];
          const Stmt* d = a < 0 ? nullptr : f.vars[(size_t)a].def;
          if (!d || d->dst != a || !d->e->isC()) continue;
          int x = ji, y = j.pred[i];
          for (int g = 0; g < 8; g++) {
            const Block& k = f.bl[(size_t)y];
            if (k.term == Term::If && k.succ[0] != k.succ[1]) {
              E c = k.cond;
              bool yes = k.succ[0] == x;
              if (c->is(Op::LNot)) c = c->k[0], yes = !yes;
              if (((c->is(Op::Eq) && yes) || (c->is(Op::Ne) && !yes)) && c->k[0]->is(Op::Var) && c->k[1]->isC(d->e->val) && c->k[0]->size == d->e->size) {
                const int w = c->k[0]->var;
                if (w != a && std::find(p.args.begin(), p.args.end(), w) != p.args.end()) p.args[i] = w, ch = true;
              }
              break;
            }
            if (k.pred.size() != 1) break;
            x = y, y = k.pred[0];
          }
        }
      }
    }
    if (ch) index();
    return ch;
  }

  // ---------------------------------------------------------------- satır içine açılmış kitaplık kalıpları
  bool stops(int b) const { return f.bl[(size_t)b].term == Term::Stop && f.bl[(size_t)b].succ.empty() && live(b); }
  static E addK(E a, E b) { return a->k[1]->isC() ? a : b; }

  // do { c = *p++ } while (c)  ->  strlen ; aynı döngüde yazma da varsa strcpy
  bool strLoops() {
    bool ch = false;
    for (int bi : std::vector<int>(rpo)) {
      Block& b = f.bl[(size_t)bi];
      if (b.term != Term::If || b.succ[0] == b.succ[1]) continue;
      const int side = b.succ[0] == bi ? 0 : b.succ[1] == bi ? 1 : -1;
      if (side < 0 || b.pred.size() < 2 || std::count(b.pred.begin(), b.pred.end(), bi) != 1) continue;
      const size_t back = (size_t)(std::find(b.pred.begin(), b.pred.end(), bi) - b.pred.begin());
      E cond = b.cond;
      bool yes = side == 0;
      if (cond->is(Op::LNot)) cond = cond->k[0], yes = !yes;
      if (!((cond->is(Op::Ne) && yes) || (cond->is(Op::Eq) && !yes)) || !cond->k[1]->isC(0)) continue;
      E x = cond->k[0];
      const int cv = x->is(Op::Var) ? x->var : -1;
      E ld = cv >= 0 && f.vars[(size_t)cv].def && f.vars[(size_t)cv].def->bl == bi && f.vars[(size_t)cv].def->dst == cv ? f.vars[(size_t)cv].def->e : x;
      if (!ld->is(Op::Load) || ld->size > 2) continue;
      std::map<int, std::pair<int, i64>> next;  // sonraki değer -> (phi, adım)
      bool ok = true;
      Stmt* copy = nullptr;
      for (Stmt* s : b.st) {
        if (s->dead) continue;
        if (s->k == Stmt::Store && !copy) { copy = s; continue; }
        if (s->k != Stmt::Set || s->dst2 >= 0) { ok = false; break; }
        if (s->dst == cv && s->e == ld) continue;
        if (!s->e->is(Op::Add) || !s->e->k[0]->is(Op::Var) || !s->e->k[1]->isC()) { ok = false; break; }
        next[s->dst] = {s->e->k[0]->var, signExt(s->e->k[1]->val, s->e->size)};
      }
      if (!ok || next.empty()) continue;
      std::map<int, i64> step;
      for (Phi& p : b.phi) {
        auto it = next.find(p.args[back]);
        if (it == next.end() || it->second.first != p.dst || f.vars[(size_t)p.dst].size != f.ps) { ok = false; break; }
        step[p.dst] = it->second.second;
      }
      for (auto& [n, q] : next) ok &= step.count(q.first) > 0;
      if (!ok || step.empty()) continue;
      if (copy && !(sameExpr(copy->e, ld) || (copy->e->is(Op::Var) && copy->e->var == cv))) continue;
      // Adres döngü değişkeninde doğrusal olmalı; ilk değeri: sonraki değerler yerine (phi + adım)
      auto linear = [&](E a, i64& stride) -> E {
        std::vector<std::pair<E, i64>> tm;
        i64 c = 0;
        flattenAddr(a, 1, tm, c);
        stride = 0;
        for (auto& t : tm) {
          if (t.first->is(Op::Var)) {
            if (auto it = next.find(t.first->var); it != next.end()) stride += t.second * it->second.second;
            else if (auto j = step.find(t.first->var); j != step.end()) stride += t.second * j->second;
            continue;
          }
          bool in = !pure(t.first);
          walk(t.first, [&](E q) { in |= q->is(Op::Var) && f.vars[(size_t)q->var].block == bi; });
          if (in) return nullptr;
        }
        std::function<E(E)> sub = [&](E e) -> E {
          if (e->is(Op::Var))
            if (auto it = next.find(e->var); it != next.end()) return f.bin(Op::Add, e->size, f.v(it->second.first), f.c((u64)it->second.second, e->size));
          E n = f.raw(e->op, e->size, e->n);
          n->aux = e->aux, n->var = e->var, n->val = e->val, n->hi = e->hi;
          for (u32 i = 0; i < e->n; i++) n->k[i] = sub(e->k[i]);
          return n;
        };
        return simplify(f, sub(a));
      };
      i64 st1 = 0, st2 = 0;
      E src = linear(ld->k[0], st1), dst = copy ? linear(copy->addr, st2) : nullptr;
      if (!src || st1 != ld->size || (copy && (!dst || st2 != st1))) continue;
      // Döngü yerine: uzunluk, (varsa) kopya, son değerler
      const bool wide = ld->size == 2;
      const u64 va = b.va;
      const int len = f.newVar(VK::Temp, f.ps);
      std::vector<Stmt*> out{newSet(len, f.intrin(wide ? "wcslen" : "strlen", f.ps, {f.clone(src)}), va)};
      if (copy) {
        Stmt* n = newSet(-1, f.intrin(wide ? "wcscpy" : "strcpy", 0, {dst, src}), copy->va);
        n->k = Stmt::Eval;
        out.push_back(n);
      }
      auto after = [&](int p, i64 k, i64 extra) {  // p + adım * (uzunluk + ek)
        E n = f.v(len);
        if (k != 1) n = f.bin(Op::Mul, f.ps, n, f.c((u64)k, f.ps));
        return simplify(f, f.bin(Op::Add, f.ps, f.bin(Op::Add, f.ps, f.v(p), n), f.c((u64)(k * extra), f.ps)));
      };
      std::map<int, int> last;  // döngü dışında kullanılan phi -> son turdaki değeri
      for (auto& [p, k] : step) {
        bool used = false;
        for (size_t o = 0; o < f.bl.size(); o++) {
          if ((int)o == bi) continue;
          Block& q = f.bl[o];
          auto look = [&](E e) { walk(e, [&](E y) { used |= y->is(Op::Var) && y->var == p; }); };
          for (Stmt* s : q.st) look(s->e), look(s->addr);
          look(q.cond);
          for (Phi& h : q.phi)
            for (int a : h.args) used |= a == p;
        }
        if (!used) continue;
        const int v = f.newVar(VK::Temp, f.ps);
        last[p] = v;
        out.push_back(newSet(v, after(p, k, 0), va));
      }
      for (auto& [n, q] : next) out.push_back(newSet(n, after(q.first, q.second, 1), va));
      if (cv >= 0) out.push_back(newSet(cv, f.c(0, f.vars[(size_t)cv].size), va));
      if (!last.empty())
        for (size_t o = 0; o < f.bl.size(); o++) {
          if ((int)o == bi) continue;
          Block& q = f.bl[o];
          auto put = [&](E e) {
            walk(e, [&](E y) {
              if (y->is(Op::Var))
                if (auto it = last.find(y->var); it != last.end()) y->var = it->second;
            });
          };
          for (Stmt* s : q.st) put(s->e), put(s->addr);
          put(q.cond);
          for (Phi& h : q.phi)
            for (int& a : h.args)
              if (auto it = last.find(a); it != last.end()) a = it->second;
        }
      b.st = std::move(out);
      const int exit = b.succ[(size_t)(1 - side)];
      b.succ = {exit}, b.term = Term::Goto, b.cond = nullptr;
      dropPred(bi, bi);
      grow(), index();
      ch = true;
    }
    return ch;
  }

  // Büyük blok hilesi: MSVC 4096 baytı aşan bellek için 32'ye hizalı adres verir, asıl adresi önüne yazar.
  // Ayırma ve bırakmada görünen bu yol yalnız kitaplığın işidir; sade operator new / delete kalır.
  bool bigBlocks() {
    bool any = false;
    for (int ei : std::vector<int>(rpo)) {
      Block& e = f.bl[(size_t)ei];
      if (!live(ei) || e.pred.size() < 2) continue;
      for (size_t pi = 0; pi < e.phi.size(); pi++) {
        Phi& r = e.phi[pi];
        for (size_t i = 0; i < r.args.size(); i++) {
          const int q = r.args[i];
          const Stmt* d = q < 0 ? nullptr : f.vars[(size_t)q].def;
          if (!d || d->dst != q || e.pred.size() < 2) continue;
          bool hit = false;
          if (d->e->is(Op::Load) && d->e->k[0]->is(Op::Add) && d->e->k[0]->k[0]->is(Op::Var) && d->e->k[0]->k[1]->isC((u64)-(i64)f.ps & maskOf(f.ps))) {
            for (int a : r.args) hit |= a == d->e->k[0]->k[0]->var;  // p = p[-1]
          } else if (d->e->is(Op::And) && d->e->k[1]->isC(maskOf(f.ps) & ~31ull) && d->e->k[0]->is(Op::Add) && d->e->k[0]->k[1]->isC(f.x64 ? 0x27 : 0x23)) {
            hit = true;  // (p + 39) & ~31
          }
          if (!hit) continue;
          int c = e.pred[i], x = -1;
          for (int g = 0; g < 5; g++) {
            const Block& k = f.bl[(size_t)c];
            if (k.pred.size() != 1) break;
            const int y = k.pred[0];
            const Block& t = f.bl[(size_t)y];
            if (t.term == Term::If && t.succ[0] != t.succ[1] && !stops(t.succ[0] == c ? t.succ[1] : t.succ[0])) { x = y; break; }
            if (t.term == Term::Switch) break;
            c = y;
          }
          if (x < 0) continue;
          Block& t = f.bl[(size_t)x];
          bool lim = false;
          walk(t.cond, [&](E y) { lim |= y->isC(0x1000) || y->isC(0xFFF); });
          if (!lim) continue;
          const int other = t.succ[0] == c ? t.succ[1] : t.succ[0];
          dropPred(c, x);
          t.succ = {other}, t.term = Term::Goto, t.cond = nullptr;
          for (bool more = true; more;) {
            more = false;
            for (size_t b = 1; b < f.bl.size(); b++)
              if (f.bl[b].pred.empty() && !f.bl[b].succ.empty()) kill((int)b), more = true;
          }
          index();
          any = true;
          pi = e.phi.size();
          break;
        }
      }
    }
    return any;
  }

  // std::string: 15 (wstring: 7) karakterden uzunsa veri yığından (heap), değilse nesnenin içinden okunur
  int strOffset() const { return 16 + f.ps; }
  bool isCap(E c, E& obj, bool& wide, bool& neg) const {  // 15 < [obj + 24]; neg: tersi yazılmış
    neg = false;
    if (c->is(Op::LNot)) c = c->k[0], neg = true;
    int l = 0;  // küçük olan taraf (sabit)
    if (c->is(Op::ULe) && c->k[1]->isC()) l = 1, neg = !neg;
    else if (!c->is(Op::ULt) || !c->k[0]->isC()) return false;
    const u64 lim = c->k[(size_t)l]->val;
    E cap = c->k[(size_t)(1 - l)];
    if ((lim != 15 && lim != 7) || !cap->is(Op::Load) || cap->size != f.ps) return false;
    wide = lim == 7;
    E a = cap->k[0];
    if (a->is(Op::Stack)) {
      obj = const_cast<Func&>(f).stack(S(a) - strOffset());
      return true;
    }
    if (a->is(Op::Add) && a->k[1]->isC((u64)strOffset())) return obj = a->k[0], true;
    if (a->is(Op::Add) && a->k[1]->isC() && (i64)a->k[1]->val > strOffset() && a->k[0]->is(Op::Var))
      return obj = const_cast<Func&>(f).bin(Op::Add, f.ps, a->k[0], const_cast<Func&>(f).c(a->k[1]->val - (u64)strOffset(), f.ps)), true;
    if (a->isC()) return obj = const_cast<Func&>(f).c(a->val - (u64)strOffset(), f.ps), true;
    return false;
  }
  bool strings() {
    bool ch = false;
    std::function<E(E)> go = [&](E e) -> E {
      for (u32 i = 0; i < e->n; i++) e->k[i] = go(e->k[i]);
      if (!e->is(Op::Select) || e->size != f.ps) return e;
      E c = e->k[0], a = e->k[1], b = e->k[2], obj;
      bool wide, neg;
      if (!isCap(c, obj, wide, neg)) return e;
      if (neg) std::swap(a, b);
      if (a->is(Op::Load) && sameExpr(a->k[0], obj) && sameExpr(b, obj)) {
        ch = true;
        return f.intrin(wide ? "__wstr_data" : "__str_data", f.ps, {b});
      }
      return e;
    };
    eachExpr([&](E& e) { e = go(e); });
    // Yıkıcı: if (15 < s.kapasite) operator delete(s.veri)
    for (int xi : std::vector<int>(rpo)) {
      Block& x = f.bl[(size_t)xi];
      E obj;
      bool wide, neg;
      if (x.term != Term::If || x.succ[0] == x.succ[1] || !isCap(x.cond, obj, wide, neg)) continue;
      const int side = neg;
      const int di = x.succ[(size_t)side], ji = x.succ[(size_t)(1 - side)];
      Block& d = f.bl[(size_t)di];
      if (d.pred.size() != 1 || d.term != Term::Goto || d.succ[0] != ji || !d.phi.empty()) continue;
      const Stmt* call = nullptr;
      bool ok = true;
      for (Stmt* s : d.st) {
        if (s->k == Stmt::Set && !hasEffect(s->e)) continue;
        if (s->e->is(Op::Call) && !s->e->call->indirect && !call && s->e->n >= 1 && (s->dst < 0 || !f.vars[(size_t)s->dst].uses)) call = s;
        else ok = false;
      }
      if (!ok || !call) continue;
      E p = defOf(call->e->k[0]);
      if (!p->is(Op::Load) || !sameExpr(p->k[0], obj)) continue;
      for (Phi& h : f.bl[(size_t)ji].phi) ok &= sameArg(argFrom(h, ji, di), argFrom(h, ji, xi));
      if (!ok) continue;
      Stmt* n = newSet(-1, f.intrin(wide ? "__wstr_dtor" : "__str_dtor", 0, {f.clone(obj)}), call->va);
      n->k = Stmt::Eval;
      x.st.push_back(n);
      dropPred(ji, di), dropPred(di, xi);
      x.succ = {ji}, x.term = Term::Goto, x.cond = nullptr;
      d.st.clear(), d.succ.clear(), d.term = Term::Stop, d.cond = nullptr;
      ch = true;
      index();
    }
    if (ch) index();
    return ch;
  }

  // ---------------------------------------------------------------- kodun içinde kurulan metinler
  bool constBytes(Stmt* s, i64& off, std::vector<u8>& out) {  // yığına yazılan sabit baytlar
    if (s->k == Stmt::Eval && s->e->is(Op::Intrin) && !strcmp(s->e->name, "__stosb") && s->e->k[0]->is(Op::Stack) && s->e->k[1]->isC() && s->e->k[2]->isC() && s->e->k[2]->val <= 256) {
      off = S(s->e->k[0]);
      out.assign((size_t)s->e->k[2]->val, (u8)s->e->k[1]->val);
      return true;
    }
    if (s->k != Stmt::Store || !s->addr->is(Op::Stack)) return false;
    E e = defOf(s->e);
    off = S(s->addr);
    const int z = s->e->size;
    out.assign((size_t)z, 0);
    if (e->isC() && z <= 16) {
      for (int i = 0; i < z; i++) out[(size_t)i] = (u8)((i < 8 ? e->val : e->hi) >> (i % 8 * 8));
      return true;
    }
    if (!e->is(Op::Load) || e->size != z || !readOnly(e->k[0])) return false;
    const u8* p = f.I.at(e->k[0]->val, (size_t)z);
    if (p) memcpy(out.data(), p, (size_t)z);
    return p != nullptr;
  }
  E literal(const std::string& t, bool wide, u64 va) {
    f.lits.push_back({t, wide}), f.litAt.push_back({va, f.lits.size() - 1});
    return f.intrin(wide ? "__wlit" : "__lit", f.ps, {f.c(f.lits.size() - 1, 4)});
  }
  bool usedLater(int bi, size_t ix, i64 lo, i64 hi) {  // [lo, hi) yığın aralığı bundan sonra anılıyor mu?
    std::vector<int> todo{bi};
    std::vector<u8> seen(f.bl.size(), 0);
    bool first = true;
    while (!todo.empty()) {
      const int b = todo.back();
      todo.pop_back();
      bool hit = false;
      auto look = [&](E x) { walk(x, [&](E q) { hit |= q->is(Op::Stack) && S(q) >= lo && S(q) < hi; }); };
      const Block& k = f.bl[(size_t)b];
      for (size_t i = first ? ix : 0; i < k.st.size() && !hit; i++)
        if (!k.st[i]->dead) look(k.st[i]->e), look(k.st[i]->addr);
      look(k.cond);
      if (hit) return true;
      first = false;
      for (int s : k.succ)
        if (!seen[(size_t)s]) seen[(size_t)s] = 1, todo.push_back(s);
    }
    return false;
  }
  void builtStrings() {
    index();
    std::map<i64, bool> objs;  // std::string nesneleri -> geniş mi
    eachExpr([&](E& e) {
      walk(e, [&](E x) {
        if (x->is(Op::Intrin) && x->n && x->k[0]->is(Op::Stack) && (!strncmp(x->name, "__str_", 6) || !strncmp(x->name, "__wstr_", 7))) objs[S(x->k[0])] = x->name[2] == 'w';
      });
    });
    const int ps = f.ps;
    for (int bi : rpo) {
      Block& b = f.bl[(size_t)bi];
      for (size_t i = 0; i < b.st.size(); i++) {
        i64 off = 0;
        std::vector<u8> by;
        // Yıkıcının ardından nesneye yazılan boş değerler
        if (Stmt* s = b.st[i]; !s->dead && s->k == Stmt::Eval && s->e->is(Op::Intrin) && s->e->n && s->e->k[0]->is(Op::Stack) && (!strcmp(s->e->name, "__str_dtor") || !strcmp(s->e->name, "__wstr_dtor"))) {
          const i64 o = S(s->e->k[0]), end = o + 16 + 2 * ps;
          size_t j = i + 1;
          std::vector<Stmt*> tidy;
          for (; j < b.st.size(); j++) {
            if (b.st[j]->dead) continue;
            if (!constBytes(b.st[j], off, by) || off < o || off + (i64)by.size() > end) break;
            tidy.push_back(b.st[j]);
          }
          if (!tidy.empty() && !usedLater(bi, j, o, end))
            for (Stmt* t : tidy) t->dead = true;
          continue;
        }
        if (b.st[i]->dead || !constBytes(b.st[i], off, by)) continue;
        std::map<i64, std::pair<u8, size_t>> m;  // bayt -> (değer, deyim)
        std::map<size_t, std::pair<i64, i64>> run;
        size_t j = i;
        for (; j < b.st.size(); j++) {
          Stmt* s = b.st[j];
          if (s->dead) continue;
          if (constBytes(s, off, by)) {
            run[j] = {off, off + (i64)by.size()};
            for (size_t k = 0; k < by.size(); k++) m[off + (i64)k] = {by[k], j};
            continue;
          }
          if (s->k != Stmt::Set || hasEffect(s->e)) break;
          bool own = false;
          walk(s->e, [&](E x) { own |= x->is(Op::Load) && !readOnly(x->k[0]); });
          if (own) break;
        }
        i = j - 1;
        auto num = [&](i64 at, int n, u64& v) {
          v = 0;
          for (int k = 0; k < n; k++) {
            auto it = m.find(at + k);
            if (it == m.end()) return false;
            v |= (u64)it->second.first << (k * 8);
          }
          return true;
        };
        // [lo, hi) içine yazan deyimler; dışarı taşan varsa boş döner
        auto inside = [&](i64 lo, i64 hi) {
          std::vector<size_t> v;
          for (auto& [k, r] : run)
            if (r.first < hi && lo < r.second) {
              if (r.first < lo || r.second > hi) return std::vector<size_t>{};
              v.push_back(k);
            }
          return v;
        };
        auto put = [&](const std::vector<size_t>& v, E call) {
          for (size_t k : v) b.st[k]->dead = true, run.erase(k);
          if (!call) return;
          Stmt* n = newSet(-1, call, b.st[v.back()]->va);
          n->k = Stmt::Eval;
          b.st[v.back()] = n;
        };
        auto text = [&](i64 at, int w, size_t max, std::string& t) {  // sıfırla biten okunur metin; dönüş: sıfırdan sonraki yer
          std::wstring ws;
          for (size_t k = 0;; k++, at += w) {
            u64 c;
            if (k > max || !num(at, w, c)) return INT64_MIN;
            if (!c) break;
            if (c < 0x20 ? c != '\t' && c != '\n' && c != '\r' : c == 0x7F || (w == 1 && c >= 0x80) || (w == 2 && c >= 0x250)) return INT64_MIN;
            w == 1 ? (void)t.push_back((char)c) : ws.push_back((wchar_t)c);
          }
          if (w == 2) t = toUtf8(ws);
          return at + w;
        };
        for (auto& [o, wide] : objs) {
          u64 len, cap;
          const int w = wide ? 2 : 1;
          if (!num(o + 16, ps, len) || !num(o + 16 + ps, ps, cap) || len > 15u / (u64)w) continue;
          const std::vector<size_t> v = inside(o, o + 16 + 2 * ps);
          if (v.empty()) continue;
          if (!cap) {  // kurucudan önceki sıfırlama
            if (!len) put(v, nullptr);
            continue;
          }
          std::string t;
          if (cap != 15u / (u64)w || text(o, w, 16, t) == INT64_MIN) continue;
          put(v, f.intrin(wide ? "__wstr_set" : "__str_set", 0, {f.stack(o), literal(t, wide, b.st[v[0]]->va)}));
        }
        if (run.empty()) continue;
        for (auto it = m.begin(); it != m.end();) {
          const i64 at = it->first;
          auto reg = std::find_if(f.frame.begin(), f.frame.end(), [&](auto& r) { return at >= r.first && at < r.second; });
          const bool head = it == m.begin() || std::prev(it)->first != at - 1 || (reg != f.frame.end() && reg->first == at);
          if (!head || !run.count(it->second.second)) { ++it; continue; }
          i64 next = at + 1;
          for (int w : {1, 2}) {
            std::string t;
            i64 end = text(at, w, 4096, t);
            if (end == INT64_MIN || t.size() < 4) continue;
            const i64 lim = reg != f.frame.end() ? reg->second : end;
            u64 z;
            while (end < lim && num(end, 1, z) && !z) end++;
            const std::vector<size_t> v = inside(at, end);
            if (v.empty()) continue;
            put(v, f.intrin(w == 2 ? "wcscpy" : "strcpy", 0, {f.stack(at), literal(t, w == 2, b.st[v[0]]->va)}));
            next = end;
            break;
          }
          it = m.lower_bound(next);
        }
      }
    }
    compact(), index();
  }

  // ---------------------------------------------------------------- Windows yapılarının ilk değerleri
  // Çağrılara verilen yığın nesnelerinin yapısı: çerçeve sırası -> yapı
  std::map<size_t, const ApiStruct*> frameStructs() {
    std::map<size_t, const ApiStruct*> r;
    eachExpr([&](E& e) {
      walk(e, [&](E x) {
        if (!x->is(Op::Call)) return;
        for (u32 i = x->call->indirect; i < x->n && i - x->call->indirect < x->call->sig.params.size(); i++) {
          const ParamInfo& p = x->call->sig.params[i - x->call->indirect];
          if (p.code != "pz" || !x->k[i]->is(Op::Stack)) continue;
          for (size_t k = 0; k < f.frame.size(); k++)
            if (f.frame[k].first == S(x->k[i]))
              if (const ApiStruct* s = findStructSized(p.type, f.frame[k].second - f.frame[k].first, f.x64)) r.try_emplace(k, s);
        }
      });
    });
    return r;
  }
  mutable bool guidHit = false;               // pieces: aralık bir GUID'in tamamı
  std::unordered_set<const Stmt*> guidStore;  // GUID'in tamamına sabit yazan deyimler
  // [off, off + size) aralığını dolduran alanlar; bir alanı bölüyorsa false
  bool pieces(const ApiStruct* s, i64 base, i64 off, i64 size, std::vector<std::pair<i64, int>>& out, int depth = 0) const {
    const int w = f.x64 ? 0 : 1;
    if (base == off && size == 16 && s->name == "GUID") return guidHit = true, false;  // clsid = CLSID_...: bölünmez
    i64 at = INT64_MIN;
    for (const ApiField& q : s->f) {
      const i64 a = base + q.off[w], z = q.size[w];
      if (a >= off + size || a + z <= off || a < at) continue;  // örtüşen (union) alanların ilki
      if (q.code == "z") {
        const ApiStruct* k = findStruct(q.type);
        if (!k || !k->size[w] || depth > 5) return false;
        for (i64 b = a; b < a + z; b += k->size[w])
          if (b < off + size && b + k->size[w] > off && !pieces(k, b, off, size, out, depth + 1)) return false;
      } else {
        const i64 e = q.array ? std::max(1, ApiParam::sizeOfCode(q.code, f.x64)) : z;
        if (e > 8 || (e & (e - 1))) return false;
        for (i64 b = a; b < a + z; b += e) {
          if (b >= off + size || b + e <= off) continue;
          if (b < off || b + e > off + size) return false;
          out.push_back({b, (int)e});
        }
      }
      at = a + z;
    }
    return true;
  }
  void zeroInit() {
    index();
    if (f.frame.empty()) return;
    const auto known = frameStructs();
    // Adresi değer olarak kullanılan (sızabilen) bloklar
    auto uses = [&](E e, i64 lo, i64 hi, bool& hit) { walk(e, [&](E x) { hit |= x->is(Op::Stack) && S(x) >= lo && S(x) < hi; }); };
    for (size_t r = 0; r < f.frame.size(); r++) {
      const i64 lo = f.frame[r].first, hi = f.frame[r].second, len = hi - lo;
      if (len < 8 || len > 8192) continue;
      const auto ks = known.find(r);
      const ApiStruct* sd = ks == known.end() ? nullptr : ks->second;
      for (int bi : rpo) {
        Block& b = f.bl[(size_t)bi];
        for (size_t i0 = 0; i0 < b.st.size(); i0++) {
          i64 off = 0;
          std::vector<u8> by;
          auto target = [&](const Stmt* s, i64& o, i64& n, bool& zero) {  // bu nesneye yazan deyim
            if (s->dead) return false;
            if (s->k == Stmt::Store && s->addr->is(Op::Stack)) {
              o = S(s->addr), n = s->e->size;
              zero = s->e->isC() && !s->e->val && (n <= 8 || !s->e->hi) && n <= 16;
              return o >= lo && o < hi;
            }
            if (s->k == Stmt::Eval && s->e->is(Op::Intrin) && !strncmp(s->e->name, "__stos", 6) && s->e->k[0]->is(Op::Stack) && s->e->k[1]->isC(0) && s->e->k[2]->isC()) {
              const char u = s->e->name[6];
              o = S(s->e->k[0]), n = (i64)s->e->k[2]->val * (u == 'b' ? 1 : u == 'w' ? 2 : u == 'd' ? 4 : 8), zero = true;
              return o >= lo && o < hi;
            }
            return false;
          };
          i64 n = 0;
          bool zero = false;
          if (!target(b.st[i0], off, n, zero)) continue;
          // Nesnenin adresi bu noktaya gelmeden önce dışarı verilmiş olabilir mi?
          bool early = bi != 0;
          if (early) {
            early = false;
            std::vector<int> work2{bi};
            std::vector<u8> seen(f.bl.size(), 0);
            while (!work2.empty() && !early) {
              const int x = work2.back();
              work2.pop_back();
              for (int p : f.bl[(size_t)x].pred) {
                if (seen[(size_t)p]) continue;
                seen[(size_t)p] = 1, work2.push_back(p);
                for (const Stmt* s : f.bl[(size_t)p].st) {
                  if (s->dead) continue;
                  i64 o2, n2;
                  bool z2;
                  if (target(s, o2, n2, z2)) { uses(s->k == Stmt::Eval ? s->e->k[1] : s->e, lo, hi, early); continue; }
                  uses(s->e, lo, hi, early), uses(s->addr, lo, hi, early);
                }
                uses(f.bl[(size_t)p].cond, lo, hi, early);
              }
            }
          }
          std::vector<u8> mark((size_t)len, 0);  // 1 sıfır, 2 değer
          std::vector<size_t> zs;
          i64 zeros = 0;
          size_t j = i0;
          for (; j < b.st.size(); j++) {
            Stmt* s = b.st[j];
            if (s->dead) continue;
            if (target(s, off, n, zero)) {
              bool self = false;
              if (s->k == Stmt::Store) uses(s->e, lo, hi, self);
              if (self || off + n > hi || (s->k == Stmt::Store && hasEffect(s->e) && early)) break;
              if (zero) {
                bool over = false;
                for (i64 q = off; q < off + n; q++) over |= mark[(size_t)(q - lo)] == 2;
                if (over) break;
                zs.push_back(j), zeros += n;
              }
              for (i64 q = off; q < off + n; q++) mark[(size_t)(q - lo)] = zero ? 1 : 2;
              continue;
            }
            bool ref = false;
            uses(s->e, lo, hi, ref), uses(s->addr, lo, hi, ref);
            if (ref || (early && (hasEffect(s->e) || hasLoad(s->e)))) break;
          }
          i64 bare = 0;  // yazılmamış baytlar (sondaki hizalama dolgusu dışında)
          for (i64 q = 0; q < len; q++) bare += !mark[(size_t)q];
          i64 tail = 0;
          while (tail < len && !mark[(size_t)(len - 1 - tail)]) tail++;
          const bool full = !bare || (bare == tail && tail < 8);
          if (full && (sd ? zeros >= 12 : zeros > 4 * f.ps && zs.size() >= 2)) {
            Stmt* z = newSet(-1, f.intrin("__stosb", 0, {f.stack(lo), f.c(0, 1), f.c((u64)len, f.ps)}), b.st[i0]->va);
            z->k = Stmt::Eval;
            for (size_t q : zs) b.st[q]->dead = true;
            b.st.insert(b.st.begin() + (ptrdiff_t)i0, z);
            j++;
          }
          i0 = std::max(j, i0 + 1) - 1;  // en az bir deyim ilerle
        }
        // Birkaç alanı birden dolduran sabitler alanlarına ayrılır
        if (!sd) continue;
        for (size_t i = 0; i < b.st.size(); i++) {
          Stmt* s = b.st[i];
          if (s->dead || s->k != Stmt::Store || !s->addr->is(Op::Stack) || !s->e->isC() || s->e->size < 2 || s->e->size > 16) continue;
          const i64 off = S(s->addr) - lo;
          if (off < 0 || off + s->e->size > len) continue;
          std::vector<std::pair<i64, int>> v;
          guidHit = false;
          if (!pieces(sd, 0, off, s->e->size, v) && guidHit) {
            guidStore.insert(s);
            if (!s->e->val && !s->e->hi) s->k = Stmt::Eval, s->e = f.intrin("__stosb", 0, {s->addr, f.c(0, 1), f.c(16, f.ps)}), s->addr = nullptr;
            continue;
          }
          if (v.size() < 2 || v.size() > 16) continue;
          std::vector<Stmt*> put;
          for (auto& [o, z] : v) {
            const int sh = (int)(o - off);
            const u64 w = sh < 8 ? s->e->val >> (sh * 8) : s->e->hi >> (sh * 8 - 64);
            Stmt* q = newSet(-1, f.c(z == 8 ? w : w & ((1ull << (z * 8)) - 1), z), s->va);
            q->k = Stmt::Store, q->addr = f.stack(lo + o);
            put.push_back(q);
          }
          b.st.erase(b.st.begin() + (ptrdiff_t)i);
          b.st.insert(b.st.begin() + (ptrdiff_t)i, put.begin(), put.end());
          i += put.size() - 1;
        }
      }
    }
    compact(), index();
  }

  // if (v == 5) { ... v ... }  ->  dalın içinde v'nin değeri bellidir
  bool edgeConsts() {
    index();
    std::vector<std::vector<int>> kids(f.bl.size());
    for (int b : rpo)
      if (b != 0 && dom.idom[(size_t)b] >= 0 && dom.idom[(size_t)b] != b) kids[(size_t)dom.idom[(size_t)b]].push_back(b);
    std::unordered_map<int, E> known;
    bool ch = false;
    std::function<void(E, bool, std::vector<std::pair<int, E>>&)> facts = [&](E c, bool val, std::vector<std::pair<int, E>>& out) {
      if (c->is(Op::LNot)) return facts(c->k[0], !val, out);
      if (c->is(Op::LAnd) && val) return facts(c->k[0], true, out), facts(c->k[1], true, out);
      if (c->is(Op::LOr) && !val) return facts(c->k[0], false, out), facts(c->k[1], false, out);
      if ((c->is(Op::Eq) && val) || (c->is(Op::Ne) && !val)) {
        if (c->k[0]->is(Op::Var) && c->k[1]->isC() && c->k[0]->size <= 8 && !f.I.contains(c->k[1]->val)) out.push_back({c->k[0]->var, c->k[1]});
      } else if (c->is(Op::Var) && !val && c->size == 1) {
        out.push_back({c->var, f.c(0, 1)});
      }
    };
    std::function<E(E)> put = [&](E e) -> E {
      if (e->is(Op::Var)) {
        auto it = known.find(e->var);
        if (it == known.end() || it->second->size != e->size) return e;
        ch = true;
        return f.c(it->second->val, e->size);
      }
      for (u32 i = 0; i < e->n; i++) e->k[i] = put(e->k[i]);
      return e;
    };
    struct Frame {
      int b;
      size_t kid = 0;
      std::vector<std::pair<int, E>> undo;  // önceki değer (yoksa nullptr)
    };
    std::vector<Frame> st;
    auto enter = [&](int b) {
      Frame fr;
      fr.b = b;
      Block& k = f.bl[(size_t)b];
      if (k.pred.size() == 1) {
        const Block& p = f.bl[(size_t)k.pred[0]];
        if (p.term == Term::If && p.succ.size() == 2 && p.succ[0] != p.succ[1]) {
          std::vector<std::pair<int, E>> v;
          facts(p.cond, p.succ[0] == b, v);
          for (auto& [var, c] : v) {
            auto it = known.find(var);
            fr.undo.push_back({var, it == known.end() ? nullptr : it->second});
            known[var] = c;
          }
        }
      }
      if (!known.empty()) {
        for (Stmt* s : k.st) {
          if (s->dead) continue;
          s->e = put(s->e);
          if (s->addr) s->addr = put(s->addr);
        }
        if (k.cond) k.cond = put(k.cond);
        for (int s : k.succ) {  // dönüş değerini birleştiren phi
          Block& t = f.bl[(size_t)s];
          if (t.term != Term::Ret || t.phi.empty() || std::count(t.pred.begin(), t.pred.end(), b) != 1) continue;
          const size_t at = (size_t)(std::find(t.pred.begin(), t.pred.end(), b) - t.pred.begin());
          for (Phi& p : t.phi)
            if (at < p.args.size() && p.args[at] >= 0)
              if (auto it = known.find(p.args[at]); it != known.end() && f.vars[(size_t)p.args[at]].size == it->second->size) {
                const int v = f.newVar(VK::Temp, it->second->size);
                k.st.push_back(newSet(v, f.c(it->second->val, it->second->size), k.tva ? k.tva : k.va));
                p.args[at] = v, ch = true;
              }
        }
      }
      st.push_back(std::move(fr));
    };
    enter(0);
    while (!st.empty()) {
      Frame& t = st.back();
      if (t.kid < kids[(size_t)t.b].size()) {
        const int next = kids[(size_t)t.b][t.kid++];
        enter(next);
        continue;
      }
      for (size_t i = t.undo.size(); i--;)
        if (t.undo[i].second) known[t.undo[i].first] = t.undo[i].second;
        else known.erase(t.undo[i].first);
      st.pop_back();
    }
    if (ch) grow(), index();
    return ch;
  }

  // Satır içine açılmış strcmp / wcscmp: birer ya da ikişer karşılaştıran döngü, sonunda "sbb eax, eax; or eax, 1"
  E peel(E e) const {
    for (int g = 0; g < 8 && e; g++) {
      if (e->is(Op::Var)) {
        const Stmt* d = f.vars[(size_t)e->var].def;
        if (!d || d->dead || d->k != Stmt::Set || d->dst != e->var || d->dst2 >= 0) break;
        e = d->e;
      } else if (e->is(Op::ZExt) || e->is(Op::SExt)) {
        e = e->k[0];
      } else {
        break;
      }
    }
    return e;
  }
  struct Fork {
    E x = nullptr, y = nullptr;
    int eq = -1, ne = -1;
  };
  bool fork(int bi, Fork& r) const {
    const Block& b = f.bl[(size_t)bi];
    if (b.term != Term::If || b.succ.size() != 2 || b.succ[0] == b.succ[1]) return false;
    E c = b.cond;
    bool inv = false;
    while (c->is(Op::LNot)) c = c->k[0], inv = !inv;
    if (!c->is(Op::Eq) && !c->is(Op::Ne)) return false;
    const bool ne = c->is(Op::Ne) != inv;
    r = {c->k[0], c->k[1], b.succ[ne ? 1 : 0], b.succ[ne ? 0 : 1]};
    return true;
  }
  bool cmpLoops() {
    bool any = false;
    for (int h : std::vector<int>(rpo)) {
      if (!live(h) || f.bl[(size_t)h].phi.empty() || f.bl[(size_t)h].pred.size() != 2) continue;
      Fork a;
      if (!fork(h, a)) continue;
      E l1 = peel(a.x), l2 = peel(a.y);
      if (!l1->is(Op::Load) || !l2->is(Op::Load) || l1->size != l2->size || l1->size > 2) continue;
      const int s = l1->size;
      // Adres: döngü değişkeni (+ döngüde değişmeyen fark)
      auto parts = [&](E ad, int& p, E& d, i64& c) {
        std::vector<std::pair<E, i64>> tm;
        c = 0, p = -1, d = nullptr;
        flattenAddr(ad, 1, tm, c);
        for (auto& t : tm) {
          if (t.second != 1 || !t.first->is(Op::Var)) return false;
          const Var& v = f.vars[(size_t)t.first->var];
          if (v.phi >= 0 && v.block == h && p < 0) p = t.first->var;
          else if (v.block != h && !d) d = t.first;
          else return false;
        }
        return p >= 0;
      };
      int p1, p2;
      E d1, d2;
      i64 c1, c2;
      if (!parts(l1->k[0], p1, d1, c1) || !parts(l2->k[0], p2, d2, c2) || (d1 && d2) || c1 || c2 || (p1 == p2 && !d1 && !d2)) continue;
      std::set<int> in{h};
      int cur2 = h, bad = -1, zero = -1, steps = 0;
      bool ok = true, closed = false;
      std::vector<std::pair<int, int>> zeroFrom;
      while (ok && !closed && steps < 4) {
        Fork m, n;
        if (!fork(cur2, m)) { ok = false; break; }
        E x = peel(m.x), y = peel(m.y);
        int q1, q2;
        E e1, e2;
        i64 k1, k2;
        ok = x->is(Op::Load) && y->is(Op::Load) && x->size == s && y->size == s && parts(x->k[0], q1, e1, k1) && parts(y->k[0], q2, e2, k2) && q1 == p1 && q2 == p2 && k1 == steps * s && k2 == steps * s &&
             !e1 == !d1 && !e2 == !d2 && (!e1 || e1->var == d1->var) && (!e2 || e2->var == d2->var) && (bad < 0 || bad == m.ne);
        if (!ok) break;
        bad = m.ne;
        in.insert(m.eq);
        ok = m.eq != h && f.bl[(size_t)m.eq].pred.size() == 1 && fork(m.eq, n) && n.y->isC(0);
        if (!ok) break;
        E t = peel(n.x);
        ok = t->is(Op::Load) && (sameExpr(t, x) || sameExpr(t, y)) && (zero < 0 || zero == n.eq);
        if (!ok) break;
        zero = n.eq, zeroFrom.push_back({m.eq, n.eq});
        steps++;
        if (n.ne == h) closed = true;
        else ok = f.bl[(size_t)n.ne].pred.size() == 1, in.insert(cur2 = n.ne);
      }
      if (!ok || !closed || bad < 0 || zero < 0 || in.count(bad) || in.count(zero)) continue;
      Block& H = f.bl[(size_t)h];
      const size_t back = in.count(H.pred[0]) ? 0 : 1;
      if (!in.count(H.pred[back]) || in.count(H.pred[1 - back])) continue;
      for (int p : {p1, p2}) {  // p = p + adım * boy
        const Phi& ph = H.phi[(size_t)f.vars[(size_t)p].phi];
        E n = ph.args[back] < 0 ? nullptr : peel(f.v(ph.args[back]));
        ok &= n && n->is(Op::Add) && n->k[0]->is(Op::Var) && n->k[0]->var == p && n->k[1]->isC((u64)(steps * s));
      }
      // Çıkışlar: bad bloğu -c | 1, sıfır yolu 0 verir ve aynı yerde birleşir
      const Block& B = f.bl[(size_t)bad];
      if (!ok || B.term != Term::Goto || B.succ.size() != 1) continue;
      const int join = B.succ[0];
      if (join != zero && !(f.bl[(size_t)zero].term == Term::Goto && f.bl[(size_t)zero].succ[0] == join)) continue;
      for (int p : B.pred) ok &= in.count(p) > 0;
      if (join != zero)
        for (int p : f.bl[(size_t)zero].pred) ok &= in.count(p) > 0;
      if (!ok) continue;
      Block& J = f.bl[(size_t)join];
      int res = -1;
      std::vector<int> carry(J.phi.size(), -1);
      for (size_t i = 0; i < J.phi.size() && ok; i++) {
        int fromBad = -2, fromZero = -2;
        for (size_t q = 0; q < J.pred.size(); q++) {
          const int p = J.pred[q], v = J.phi[i].args[q];
          if (p == bad) fromBad = v;
          else if (p == zero || (join == zero && in.count(p))) ok &= fromZero == -2 || fromZero == v || (fromZero >= 0 && v >= 0 && peel(f.v(v))->isC(0) && peel(f.v(fromZero))->isC(0)), fromZero = v;
        }
        if (fromBad == fromZero) { carry[i] = fromBad; continue; }
        E n = fromBad >= 0 ? peel(f.v(fromBad)) : nullptr;
        if (n && n->is(Op::Or) && n->k[1]->isC(1) && peel(n->k[0])->is(Op::Neg) && fromZero >= 0 && peel(f.v(fromZero))->isC(0) && res < 0) res = (int)i;
        else ok = false;
      }
      if (!ok || res < 0) continue;
      // Döngüde tanımlanan değerler dışarıda kullanılmamalı
      std::set<int> lost = in;
      lost.insert(bad);
      if (join != zero) lost.insert(zero);
      auto inside = [&](int v) { return lost.count(f.vars[(size_t)v].block) && (f.vars[(size_t)v].def || f.vars[(size_t)v].phi >= 0); };
      for (size_t b = 0; b < f.bl.size() && ok; b++) {
        if (lost.count((int)b)) {
          for (Stmt* q : f.bl[b].st) ok &= q->dead || (q->k == Stmt::Set && !hasEffect(q->e));
          continue;
        }
        auto look = [&](E e) { walk(e, [&](E y) { if (y->is(Op::Var) && inside(y->var)) ok = false; }); };
        for (Stmt* q : f.bl[b].st)
          if (!q->dead) look(q->e), look(q->addr);
        look(f.bl[b].cond);
        for (size_t i = 0; i < f.bl[b].phi.size(); i++)
          for (size_t q = 0; q < f.bl[b].phi[i].args.size(); q++) {
            const int v = f.bl[b].phi[i].args[q];
            if (v >= 0 && inside(v) && !lost.count(f.bl[b].pred[q])) ok = false;
          }
      }
      for (int v : carry) ok &= v < 0 || !inside(v);
      if (!ok) continue;
      auto init = [&](int p, E d) {
        const int v = H.phi[(size_t)f.vars[(size_t)p].phi].args[1 - back];
        if (!d) return f.v(v);
        E e = f.bin(Op::Add, f.ps, f.v(v), f.clone(d));  // p + (q - p)
        const Stmt* t = f.vars[(size_t)d->var].def;
        if (t && !t->dead && t->e->is(Op::Sub)) e = f.bin(Op::Add, f.ps, f.v(v), f.clone(t->e));
        return simplify(f, e);
      };
      const int size = f.vars[(size_t)J.phi[(size_t)res].dst].size;
      const int out = f.newVar(VK::Temp, 4);
      E call = f.intrin(s == 2 ? "wcscmp" : "strcmp", 4, {init(p1, d1), init(p2, d2)});
      std::vector<Stmt*> st{newSet(out, call, H.va)};
      int val = out;
      if (size != 4) {
        val = f.newVar(VK::Temp, (u8)size);
        st.push_back(newSet(val, size > 4 ? f.un(Op::SExt, size, f.v(out)) : f.ext(f.v(out), 0, size), H.va));
      }
      const int entry = H.pred[1 - back];
      for (int q : std::vector<int>(H.succ)) dropPred(q, h);
      for (int g : lost)
        if (g != h) {
          for (int q : std::vector<int>(f.bl[(size_t)g].succ)) dropPred(q, g);
          Block& G = f.bl[(size_t)g];
          G.succ.clear(), G.pred.clear(), G.st.clear(), G.phi.clear(), G.cond = nullptr, G.term = Term::Stop;
        }
      Block& H2 = f.bl[(size_t)h];
      H2.pred = {entry}, H2.phi.clear(), H2.st = std::move(st), H2.cond = nullptr, H2.term = Term::Goto, H2.succ = {join};
      Block& J2 = f.bl[(size_t)join];
      J2.pred.push_back(h);
      for (size_t i = 0; i < J2.phi.size(); i++) J2.phi[i].args.push_back((int)i == res ? val : carry[i]);
      grow(), index();
      any = true;
    }
    return any;
  }

  // *(int*)(p + v), *(int*)(p + v + 40): birkaç alanına erişilen "p + v" ayrı bir işaretçidir (PE başlığı gibi)
  bool structBases() {
    index();
    struct Hit {
      Stmt* s;      // nullptr: blok koşulu
      int b, ix;
      E at;         // Add(p, v) düğümü
      i64 off;
      int size;
    };
    std::map<std::pair<int, int>, std::vector<Hit>> m;
    for (int bi : rpo) {
      Block& b = f.bl[(size_t)bi];
      auto look = [&](E e, Stmt* s, int ix) {
        walk(e, [&](E x) {
          if (!x->is(Op::Load)) return;
          note(m, x->k[0], x->size, s, bi, ix);
        });
      };
      for (size_t i = 0; i < b.st.size(); i++) {
        Stmt* s = b.st[i];
        if (s->dead) continue;
        look(s->e, s, (int)i), look(s->addr, s, (int)i);
        if (s->k == Stmt::Store) note(m, s->addr, s->e->size, s, bi, (int)i);
      }
      look(b.cond, nullptr, (int)b.st.size());
    }
    bool ch = false;
    for (auto& [key, v] : m) {
      std::set<i64> offs;
      std::set<int> sizes;
      bool pe = false, small = false;
      for (Hit& h : v) offs.insert(h.off), sizes.insert(h.size), small |= h.size < 2;
      if (offs.size() < 2 || small) continue;
      for (Hit& h : v) pe |= h.off == 0 && h.size == 4;
      if (offs.size() < 3 && sizes.size() < 2 && !(pe && *offs.begin() == 0 && *offs.rbegin() >= 16)) continue;
      // Bütün kullanımları kapsayan blok
      int db = v[0].b;
      for (Hit& h : v)
        while (!dom.dominates(db, h.b)) db = dom.idom[(size_t)db];
      Block& b = f.bl[(size_t)db];
      size_t at = b.st.size();
      for (Hit& h : v)
        if (h.b == db) at = std::min(at, (size_t)h.ix);
      E e = f.clone(v[0].at);
      const int nv = f.newVar(VK::Temp, f.ps);
      Stmt* d = newSet(nv, e, at < b.st.size() ? b.st[at]->va : b.tva);
      for (Hit& h : v) *h.at = *f.v(nv);
      b.st.insert(b.st.begin() + (ptrdiff_t)at, d);
      pinned.insert(nv);
      f.vars[(size_t)nv].own = true;
      ch = true;
      grow(), index();
      break;  // konumlar değişti: kalanlar sonraki turda
    }
    return ch;
  }
  template <class M>
  void note(M& m, E a, int size, Stmt* s, int b, int ix) {
    i64 off = 0;
    if (a->is(Op::Add) && a->k[1]->isC()) off = signExt(a->k[1]->val, f.ps), a = a->k[0];
    if (!a->is(Op::Add) || off < 0) return;
    auto id = [](E q) { return q->is(Op::Var) ? q->var * 4 : (q->is(Op::SExt) || q->is(Op::ZExt)) && q->k[0]->is(Op::Var) ? q->k[0]->var * 4 + (q->is(Op::SExt) ? 1 : 2) : -1; };
    int x = id(a->k[0]), y = id(a->k[1]);
    if (x < 0 || y < 0) return;
    if (x > y) std::swap(x, y);
    m[{x, y}].push_back({s, b, ix, a, off, size});
  }
  std::set<int> pinned;  // yerine açılmayacak değişkenler

  // x = *p; if (...) { döngü; x = *p; }  ->  iki yolun birleştiği yerde tek okuma
  bool phiLoads() {
    bool ch = false;
    for (int ji : rpo) {
      Block& j = f.bl[(size_t)ji];
      if (j.pred.size() != 2 || j.pred[0] == j.pred[1]) continue;
      for (Phi& p : j.phi) {
        if (p.dead || p.args.size() != 2 || p.args[0] < 0 || p.args[1] < 0) continue;
        for (size_t k = 0; k < 2; k++) {
          const int a = p.args[k], c = p.args[1 - k];
          Stmt *da = f.vars[(size_t)a].def, *dc = f.vars[(size_t)c].def;
          if (!da || !dc || da == dc || da->dst != a || dc->dst != c || !da->e->is(Op::Load) || !sameExpr(da->e, dc->e)) continue;
          const int pa = j.pred[k], pc = j.pred[1 - k];
          if (f.vars[(size_t)c].block != pc || f.vars[(size_t)c].uses != 1) continue;
          bool ok = true;
          walk(da->e, [&](E x) { ok &= !x->is(Op::Var) || dom.dominates(f.vars[(size_t)x->var].block, ji); });
          // İki yolda da okumadan sonra o yeri bozan bir şey olmamalı
          auto clean = [&](int from, const Stmt* d) {
            for (int x = from, g = 0; g < 16; g++) {
              const auto& v = f.bl[(size_t)x].st;
              for (size_t i = v.size(); i-- > 0;) {
                if (v[i] == d) return true;
                if (clobbers(v[i], da->e)) return false;
              }
              if (f.bl[(size_t)x].pred.size() != 1) return false;
              x = f.bl[(size_t)x].pred[0];
            }
            return false;
          };
          if (!ok || !clean(pa, da) || !clean(pc, dc)) continue;
          j.st.insert(j.st.begin(), newSet(p.dst, f.clone(da->e), dc->va));
          dc->dead = true, p.dead = true, ch = true;
          break;
        }
      }
    }
    if (ch) compact(), index();
    return ch;
  }

  // Yarımları ayrı ayrı kullanılan yazmaç (al ile ah, ax ile üstü) parçalarına ayrılır: tanımı yalnız parçaların bir araya
  // konması olan ve her okuyanı tek bir parçaya bakan değişkenin her parçası ayrı değişken olur
  bool lanes() {
    bool found = false;
    for (auto& b : f.bl)
      for (Stmt* s : b.st) found |= !s->dead && s->k == Stmt::Set && s->dst2 < 0 && s->dst >= 0 && s->e->size <= 4 && (s->e->is(Op::Insert) || s->e->is(Op::Concat));
    return found && (lanes({{0, 1}, {1, 1}, {2, 2}}) || lanes({{0, 2}, {2, 2}}));
  }
  bool lanes(const std::vector<std::pair<int, int>>& cut) {
    index();
    auto lane = [&](int off, int size) {
      for (size_t i = 0; i < cut.size(); i++)
        if (off >= cut[i].first && off + size <= cut[i].first + cut[i].second) return (int)i;
      return -1;
    };
    const size_t n = f.vars.size();
    std::vector<u8> ok(n, 0);
    std::vector<std::vector<int>> leans(n);  // u -> tanımında geçtiği için u'nun da ayrılmasını isteyenler
    auto shifted = [](E e) { return e->is(Op::Shl) && e->k[1]->isC() && e->k[1]->val % 8 == 0 && e->k[1]->val && e->k[0]->is(Op::ZExt) && e->k[0]->k[0]->size + (int)e->k[1]->val / 8 <= e->size; };
    std::function<bool(E, int)> built = [&](E e, int at) -> bool {
      if (e->is(Op::Var) || e->isC() || e->is(Op::Undef) || lane(at, e->size) >= 0) return true;
      if (e->is(Op::Insert)) return built(e->k[0], at) && built(e->k[1], at + e->aux);
      if (e->is(Op::Concat)) return built(e->k[1], at) && built(e->k[0], at + e->k[1]->size);
      if (shifted(e)) return built(e->k[0], at + (int)e->k[1]->val / 8);
      return e->is(Op::ZExt) && built(e->k[0], at);
    };
    auto whole = [&](size_t v) { return f.vars[v].size == 2 || f.vars[v].size == 4; };
    for (size_t v = 0; v < n; v++) {
      const Var& x = f.vars[v];
      if (!whole(v) || x.kind == VK::Param || !x.uses) continue;
      ok[v] = x.phi >= 0 || (x.def && x.def->k == Stmt::Set && x.def->dst == (int)v && x.def->dst2 < 0 && x.def->e->size == x.size && built(x.def->e, 0));
    }
    // Okuyanlar: tek parça, ayrılabilir bir tanımın içi ya da değişkenin bütünü
    std::function<void(E)> reads = [&](E e) {
      if (e->is(Op::Var)) ok[(size_t)e->var] = 0;
      else if (e->is(Op::Extract) && e->k[0]->is(Op::Var) && lane(e->aux, e->size) >= 0) return;
      for (u32 i = 0; i < e->n; i++) reads(e->k[i]);
    };
    std::function<void(E, int, int)> inside = [&](E e, int at, int owner) {
      if (e->is(Op::Var) && at == 0 && lane(at, e->size) < 0) return leans[(size_t)owner].push_back(e->var);
      if (e->is(Op::Var) || lane(at, e->size) >= 0) return reads(e);
      if (e->is(Op::Insert)) inside(e->k[0], at, owner), inside(e->k[1], at + e->aux, owner);
      else if (e->is(Op::Concat)) inside(e->k[1], at, owner), inside(e->k[0], at + e->k[1]->size, owner);
      else if (shifted(e)) inside(e->k[0]->k[0], at + (int)e->k[1]->val / 8, owner);
      else if (e->is(Op::ZExt)) inside(e->k[0], at, owner);
    };
    for (auto& b : f.bl) {
      for (Phi& p : b.phi)
        for (int a : p.args)
          if (a >= 0) leans[(size_t)p.dst].push_back(a);
      for (Stmt* s : b.st) {
        if (s->addr) reads(s->addr);
        if (!s->e) continue;
        if (s->k == Stmt::Set && s->dst >= 0 && s->dst2 < 0 && ok[(size_t)s->dst] && f.vars[(size_t)s->dst].phi < 0) inside(s->e, 0, s->dst);
        else reads(s->e);
      }
      if (b.cond) reads(b.cond);
    }
    std::vector<int> bad;
    for (size_t v = 0; v < n; v++)
      if (!ok[v]) bad.push_back((int)v);
    while (!bad.empty()) {
      const int u = bad.back();
      bad.pop_back();
      for (int v : leans[(size_t)u])
        if (ok[(size_t)v]) ok[(size_t)v] = 0, bad.push_back(v);
    }
    // Bağlı kümelerden en az bir parça yazması olanlar ayrılır
    std::vector<int> root(n);
    for (size_t v = 0; v < n; v++) root[v] = (int)v;
    auto top = [&](int v) {
      while (root[(size_t)v] != v) v = root[(size_t)v] = root[(size_t)root[(size_t)v]];
      return v;
    };
    for (size_t u = 0; u < n; u++)
      if (ok[u])
        for (int v : leans[u])
          if (ok[(size_t)v]) root[(size_t)top(v)] = top((int)u);
    std::vector<u8> useful(n, 0);
    for (size_t v = 0; v < n; v++)
      if (ok[v] && f.vars[v].phi < 0 && (f.vars[v].def->e->is(Op::Insert) || f.vars[v].def->e->is(Op::Concat) || shifted(f.vars[v].def->e))) useful[(size_t)top((int)v)] = 1;
    bool any = false;
    for (size_t v = 0; v < n; v++) any |= ok[v] = ok[v] && useful[(size_t)top((int)v)];
    if (!any) return false;
    std::vector<std::vector<int>> part(n);
    for (size_t v = 0; v < n; v++)
      if (ok[v])
        for (auto [a, s] : cut)
          if (a + s <= f.vars[v].size) {
            const int id = f.newVar(VK::Temp, s, f.vars[v].reg);
            part[v].push_back(id);
          }
    std::function<E(E)> swap = [&](E e) -> E {
      if (e->is(Op::Extract) && e->k[0]->is(Op::Var) && (size_t)e->k[0]->var < n && ok[(size_t)e->k[0]->var]) {
        const int l = lane(e->aux, e->size);
        E v = f.v(part[(size_t)e->k[0]->var][(size_t)l]);
        return cut[(size_t)l].second == e->size ? v : f.ext(v, e->aux - cut[(size_t)l].first, e->size);
      }
      bool ch = false;
      for (u32 i = 0; i < e->n; i++) {
        E k = swap(e->k[i]);
        ch |= k != e->k[i], e->k[i] = k;
      }
      return ch ? fold(f, e) : e;
    };
    for (size_t bi = 0; bi < f.bl.size(); bi++) {
      std::vector<Phi> fresh;
      for (Phi& p : f.bl[bi].phi) {
        if (!ok[(size_t)p.dst]) continue;
        for (size_t l = 0; l < part[(size_t)p.dst].size(); l++) {
          Phi q;
          q.dst = part[(size_t)p.dst][l];
          for (size_t i = 0; i < p.args.size(); i++) {
            const int a = p.args[i];
            if (a < 0 || ok[(size_t)a]) {
              q.args.push_back(a < 0 ? -1 : part[(size_t)a][l]);
              continue;
            }
            Block& pb = f.bl[(size_t)f.bl[bi].pred[i]];
            const int t = f.newVar(VK::Temp, cut[l].second);
            pb.st.push_back(newSet(t, simplify(f, f.ext(f.v(a), cut[l].first, cut[l].second)), pb.tva));
            q.args.push_back(t);
          }
          fresh.push_back(std::move(q));
        }
        p.dead = true;
      }
      for (Phi& p : fresh) f.bl[bi].phi.push_back(std::move(p));
    }
    for (auto& b : f.bl) {
      std::vector<Stmt*> st;
      for (Stmt* s : b.st) {
        if (s->k == Stmt::Set && s->dst >= 0 && (size_t)s->dst < n && ok[(size_t)s->dst]) {
          for (size_t l = 0; l < part[(size_t)s->dst].size(); l++) st.push_back(newSet(part[(size_t)s->dst][l], swap(simplify(f, f.ext(f.clone(s->e), cut[l].first, cut[l].second))), s->va));
          continue;
        }
        if (s->e) s->e = swap(s->e);
        if (s->addr) s->addr = swap(s->addr);
        st.push_back(s);
      }
      b.st = std::move(st);
      if (b.cond) b.cond = swap(b.cond);
    }
    grow(), index();
    return true;
  }

  // x86: hep birlikte kullanılan iki 4 baytlık phi (64 bitlik sayaç, toplam) tek phi olur
  bool pairPhis() {
    if (f.x64) return false;
    index();
    std::set<std::pair<int, int>> cand;
    eachExpr([&](E& e) {
      walk(e, [&](E x) {
        if (!x->is(Op::Concat) || x->size != 8 || !x->k[0]->is(Op::Var) || !x->k[1]->is(Op::Var) || x->k[0]->size != 4 || x->k[1]->size != 4) return;
        const Var &h = f.vars[(size_t)x->k[0]->var], &l = f.vars[(size_t)x->k[1]->var];
        if (h.phi >= 0 && l.phi >= 0 && h.block == l.block && x->k[0]->var != x->k[1]->var) cand.insert({x->k[0]->var, x->k[1]->var});
      });
    });
    std::set<int> used;
    for (auto [h, l] : cand) {
      if (used.count(h) || used.count(l)) continue;
      used.insert(h), used.insert(l);
      const int bi = f.vars[(size_t)h].block;
      const Phi ph = f.bl[(size_t)bi].phi[(size_t)f.vars[(size_t)h].phi], pl = f.bl[(size_t)bi].phi[(size_t)f.vars[(size_t)l].phi];
      Phi n;
      n.dst = f.newVar(VK::Temp, 8);
      for (size_t i = 0; i < ph.args.size(); i++) {
        const int a = ph.args[i], c = pl.args[i];
        if (a < 0 && c < 0) { n.args.push_back(-1); continue; }
        const int nv = f.newVar(VK::Temp, 8), pb = f.bl[(size_t)bi].pred[i];
        E e = f.bin(Op::Concat, 8, a < 0 ? f.undef(4) : f.v(a), c < 0 ? f.undef(4) : f.v(c));
        f.bl[(size_t)pb].st.push_back(newSet(nv, simplify(f, e), f.bl[(size_t)pb].tva));
        n.args.push_back(nv);
      }
      Block& b = f.bl[(size_t)bi];
      for (Phi& p : b.phi)
        if (p.dst == h || p.dst == l) p.dead = true;
      b.phi.push_back(n);
      Stmt* front[] = {newSet(l, f.ext(f.v(n.dst), 0, 4), b.va), newSet(h, f.ext(f.v(n.dst), 4, 4), b.va)};
      b.st.insert(b.st.begin(), front, front + 2);
    }
    if (!cand.empty()) grow(), index();
    return !cand.empty();
  }
  // x86: hep (yüksek:alçak) birlikte okunan iki yığın parametresi aslında tek 64 bitlik parametredir
  bool pairParams() {
    if (f.x64 || f.sig.known) return false;
    index();
    bool any = false;
    for (size_t i = 0; i + 1 < f.sig.params.size(); i++) {
      const ParamInfo &p = f.sig.params[i], &q = f.sig.params[i + 1];
      if (p.kind != ParamInfo::Stack || q.kind != ParamInfo::Stack || q.where != p.where + 4 || p.isFloat || q.isFloat || p.size > 4 || q.size != 4 || p.size != 4 || !p.code.empty() || !q.code.empty()) continue;
      const int l = f.paramVars[i], h = f.paramVars[i + 1];
      int pairs = 0;
      eachExpr([&](E& e) {
        walk(e, [&](E x) {
          if (x->is(Op::Concat) && x->size == 8 && x->k[0]->is(Op::Var) && x->k[1]->is(Op::Var) && x->k[0]->var == h && x->k[1]->var == l) pairs++;
        });
      });
      if (!pairs || f.vars[(size_t)h].uses != pairs) continue;
      const int n = f.newVar(VK::Param, 8);
      f.vars[(size_t)n].slot = (i32)i, f.vars[(size_t)n].block = 0;
      f.vars[(size_t)l].kind = f.vars[(size_t)h].kind = VK::Temp;
      Stmt* front[] = {newSet(l, f.ext(f.v(n), 0, 4), f.F.va), newSet(h, f.ext(f.v(n), 4, 4), f.F.va)};
      f.bl[0].st.insert(f.bl[0].st.begin(), front, front + 2);
      f.sig.params[i].size = 8;
      f.sig.params.erase(f.sig.params.begin() + (ptrdiff_t)i + 1);
      f.paramVars[i] = n;
      f.paramVars.erase(f.paramVars.begin() + (ptrdiff_t)i + 1);
      for (size_t k = i + 1; k < f.paramVars.size(); k++) f.vars[(size_t)f.paramVars[k]].slot = (i32)k;
      any = true;
      index();
    }
    if (any) grow(), index();
    return any;
  }
  // Komşu iki yarıma ayrı ayrı yazılan 8 baytlık değer tek yazma olur (x86)
  bool pairStores() {
    if (f.x64) return false;
    bool any = false;
    for (auto& b : f.bl)
      for (size_t i = 0; i < b.st.size(); i++) {
        Stmt* s = b.st[i];
        if (s->dead || s->k != Stmt::Store || s->e->size != 4) continue;
        const Addr a = split(s->addr);
        for (size_t j = i + 1; j < b.st.size() && j < i + 6; j++) {
          Stmt* t = b.st[j];
          if (t->dead) continue;
          if (t->k == Stmt::Store && t->e->size == 4) {
            const Addr c = split(t->addr);
            const bool same = a.kind == c.kind && (!a.base || sameExpr(a.base, c.base)) && std::abs(a.off - c.off) == 4;
            if (same) {
              const bool up = c.off > a.off;
              E hi = up ? t->e : s->e, lo = up ? s->e : t->e;
              const bool part = lo->is(Op::Extract) || hi->is(Op::Extract) || (lo->is(Op::Var) && hi->is(Op::Var));
              if (part) {
                E w = simplify(f, f.bin(Op::Concat, 8, f.clone(hi), f.clone(lo)));
                if (!w->is(Op::Concat) && !hasEffect(w) && !(w->is(Op::ZExt) || w->is(Op::SExt))) {
                  t->addr = up ? s->addr : t->addr, t->e = w;
                  s->dead = true, any = true;
                  break;
                }
              }
            }
          }
          if (t->k != Stmt::Set || hasEffect(t->e) || clobbers(s, t->e)) break;
          bool dep = false;
          walk(s->addr, [&](E x) { dep |= x->is(Op::Var) && x->var == t->dst; });
          if (dep) break;
        }
      }
    if (any) index();
    return any;
  }
  // return phi(..) : değer, geldiği yolda doğrudan döndürülür
  bool splitReturns() {
    index();
    bool any = false;
    for (size_t ri = 1; ri < f.bl.size(); ri++) {
      Block& r = f.bl[ri];
      if (r.term != Term::Ret || !r.cond || r.phi.empty() || r.pred.size() < 2) continue;
      int nodes = countNodes(r.cond, 40);
      bool ok = r.st.size() <= 2;
      for (Stmt* s : r.st) ok &= s->k == Stmt::Set && s->dst >= 0 && s->dst2 < 0 && pure(s->e), nodes += countNodes(s->e, 40);
      bool used = false;
      auto usesPhi = [&](E e) { walk(e, [&](E x) { used |= x->is(Op::Var) && f.vars[(size_t)x->var].phi >= 0 && f.vars[(size_t)x->var].block == (int)ri; }); };
      usesPhi(r.cond);
      for (Stmt* s : r.st) usesPhi(s->e);
      if (!ok || !used || nodes > 16) continue;
      for (size_t pi = r.pred.size(); pi--;) {
        const int p = r.pred[pi];
        Block& b = f.bl[(size_t)p];
        if (b.term != Term::Goto || p == (int)ri) continue;
        std::map<int, E> sub;
        for (Phi& x : r.phi) sub[x.dst] = x.args[pi] < 0 ? f.undef(f.vars[(size_t)x.dst].size) : f.zx(f.v(x.args[pi]), f.vars[(size_t)x.dst].size);
        std::function<E(E)> copy = [&](E e) -> E {
          if (e->is(Op::Var))
            if (auto it = sub.find(e->var); it != sub.end()) return f.clone(it->second);
          E n = f.raw(e->op, e->size, e->n);
          n->aux = e->aux, n->var = e->var, n->val = e->val, n->hi = e->hi;
          for (u32 i = 0; i < e->n; i++) n->k[i] = copy(e->k[i]);
          return n;
        };
        for (Stmt* s : r.st) {
          const int nv = f.newVar(VK::Temp, f.vars[(size_t)s->dst].size);
          b.st.push_back(newSet(nv, simplify(f, copy(s->e)), s->va));
          sub[s->dst] = f.v(nv);
        }
        b.cond = simplify(f, copy(r.cond));
        b.term = Term::Ret, b.succ.clear(), b.tva = r.tva;
        dropPred((int)ri, p);
        any = true;
      }
    }
    if (any) grow(), index();
    return any;
  }

  // Dolaylı atlama adresinden switch değişkenini çıkarır
  void switches() {
    for (auto& b : f.bl) {
      if (b.term != Term::Switch || b.sw < 0 || !b.cond) continue;
      const SwitchTable& t = f.F.switches[(size_t)b.sw];
      E idx = nullptr;
      i64 first = 0;
      bool down = false;  // "neg ecx / jmp [ecx*4+tablo]": hücreler geriye doğru gider
      std::function<void(E)> find = [&](E e) {
        if (e->is(Op::Load)) {
          E a = e->k[0];
          const u64 want = t.byteTable ? t.byteTable : t.table;
          const u64 unit = t.byteTable ? 1 : t.entrySize;
          if (e->size != unit) {
            for (u32 i = 0; i < e->n && !idx; i++) find(e->k[i]);
            return;
          }
          i64 c = 0;
          E x = a;
          if (a->is(Op::Add) && a->k[1]->isC()) c = signExt(a->k[1]->val, a->size), x = a->k[0];
          // Tablonun k. hücresi, indeksin k + (tablo - c) / birim değerine karşılık gelir
          i64 gap = f.x64 ? (i64)want - c : (i32)((u32)want - (u32)c);
          if (gap % (i64)unit == 0 && std::abs(gap) < 0x10000 * (i64)unit) {
            if (unit == 1) idx = x;
            else if (x->is(Op::Mul) && x->k[1]->isC(unit)) idx = x->k[0];
            else if (x->is(Op::Shl) && x->k[1]->isC() && (1ull << x->k[1]->val) == unit) idx = x->k[0];
            else if (x->is(Op::Mul) && x->k[1]->isC() && signExt(x->k[1]->val, x->size) == -(i64)unit) idx = x->k[0], down = true;
            if (idx) first = gap / (i64)unit;
          }
        }
        if (idx) return;
        for (u32 i = 0; i < e->n && !idx; i++) find(e->k[i]);
      };
      find(b.cond);
      if (!idx) continue;
      for (auto& c : b.cases) c.first += first - t.low;
      if (down)
        for (auto& c : b.cases) c.first = -c.first;
      idx = stripExt(idx);
      // switch (x - 5) -> switch (x), case'ler 5 kaydırılır
      if (idx->is(Op::Add) && idx->k[1]->isC()) {
        i64 k = signExt(idx->k[1]->val, idx->size);
        for (auto& c : b.cases) c.first -= k;
        idx = stripExt(idx->k[0]);
      }
      b.cond = idx;
      b.sw = -2 - b.sw;  // çözüldü
    }
    for (auto& b : f.bl)
      if (b.sw <= -2) b.sw = -2 - b.sw;
  }
  bool solvedSwitches = false;

  bool ck(const char* pass, bool ch = false) {
#ifdef NESTER_IZLE  // geliştirme: NESTER_FN adresli fonksiyonun ara dilini her adımdan sonra yazar
    if (const char* q = getenv("NESTER_IR"), *w = getenv("NESTER_FN"); q && w && strtoull(w, nullptr, 16) == f.F.va && (!*q || strstr(q, pass))) fprintf(stderr, "== %s\n%s\n", pass, dump(f).c_str());
#endif
    if (f.check && f.broken.empty())
      if (std::string e = verify(f); !e.empty()) f.broken = std::string(pass) + ": " + e;
    return ch;
  }
  void run() {
    ck("ssa");
    index();
    for (int i = 0; i < 6 && ck("sweep0", sweep(0)); i++) index();
    ck("demand0", demand());
    promoteStack(), ck("promoteStack");
    pruneCalls(), ck("pruneCalls");
    for (int round = 0; round < 16; round++) {
      index();
      bool ch = false;
      if (round) sink(), ck("sink");
      index();
      ch |= ck("sweep", sweep(1));
      ch |= ck("demand", demand());
      if (round) ch |= ck("lanes", lanes());
      if (round) ch |= ck("untangle", untangle(f, tangled) > 0);
      if (round) ch |= ck("phiIdioms", phiIdioms()), ch |= ck("knownArgs", knownArgs());
      if (round) ch |= ck("strLoops", strLoops());
      if (round >= 2 && !f.exact) ch |= ck("bigBlocks", bigBlocks()), ch |= ck("strings", strings());
      if (round >= 2) ch |= ck("unextend", unextend());
      if (!solvedSwitches && round == 2) solvedSwitches = true, switches(), ck("switches"), ch = true, index();
      if (round >= 2 && !f.exact) ch |= ck("phiLoads", phiLoads()), ch |= ck("cmpLoops", cmpLoops());
      if (round >= 2) ch |= ck("cfg", cfg());
      if (round >= 2) ch |= ck("pairPhis", pairPhis()), ch |= ck("pairStores", pairStores());
      if (round >= 3) ch |= ck("pairParams", pairParams());
      if (!ch && round >= 3) {
        if (split_) break;
        split_ = true;
        if (!ck("splitReturns", splitReturns())) break;
      }
    }
    if (!f.exact) {
      bool more = false;
      for (int i = 0; i < 12 && ck("structBases", structBases()); i++) more = true;
      more |= ck("edgeConsts", edgeConsts());
      if (more)
        for (int i = 0; i < 4 && ck("sweep+cfg", sweep(1) | cfg()); i++) index();
      builtStrings(), ck("builtStrings"), zeroInit(), ck("zeroInit");
    }
    index(), narrowCalls(), ck("narrowCalls");
    vecConsts(), ck("vecConsts");
    if (purge()) index();
    callTables();
    if (f.F.ehPad) catchTypes();
  }
  bool split_ = false;
  std::unordered_set<u64> tangled;  // kısalmadığı görülen ifadeler

  // GCC: __cxa_begin_catch'in verdiği nesnenin tipi, o dala girmek için sınanan sıradan bellidir
  void catchTypes() {
    std::map<int, std::string> kinds;
    for (auto& b : f.P.ehOf(f.F.ehOwner))
      if (b.pad && b.kind == EhBlock::Catch && b.handler == f.F.va) kinds[b.index] = b.type;
    if (kinds.empty()) return;
    const int sel = f.paramVars.size() > 1 ? f.paramVars[1] : -1;
    const Dom d = dominators(f);
    // Koşul "secici == n" ise n; ne: "!="
    auto test = [&](E e, int& n, bool& ne) {
      if (!e || (!e->is(Op::Eq) && !e->is(Op::Ne)) || !e->k[1]->isC()) return false;
      E v = e->k[0];
      while (v->is(Op::Extract) || v->is(Op::ZExt) || v->is(Op::SExt)) v = v->k[0];
      if (!v->is(Op::Var) || v->var != sel) return false;
      n = (int)e->k[1]->val, ne = e->is(Op::Ne);
      return true;
    };
    auto typeAt = [&](int b) -> std::string {
      std::map<int, std::string> left = kinds;
      for (int g = 0; g < 1000 && b > 0 && d.idom[(size_t)b] >= 0 && d.idom[(size_t)b] != b; g++) {
        const int a = d.idom[(size_t)b];
        const Block& q = f.bl[(size_t)a];
        int n = 0;
        bool ne = false;
        if (q.term == Term::If && f.bl[(size_t)b].pred.size() == 1 && q.succ[0] != q.succ[1] && test(q.cond, n, ne)) {
          if ((q.succ[0] == b) != ne) return left.count(n) ? left[n] : "";
          left.erase(n);
        }
        b = a;
      }
      return left.size() == 1 ? left.begin()->second : "";
    };
    static const std::map<std::string_view, const char*> basic = {
        {"int", "i4"}, {"unsigned int", "u4"}, {"char", "c1"}, {"bool", "b1"}, {"long", "i4"}, {"unsigned long", "u4"}, {"__int64", "i8"}, {"long long", "i8"}, {"unsigned __int64", "u8"}, {"unsigned long long", "u8"},
        {"short", "i2"}, {"unsigned short", "u2"}, {"wchar_t", "w2"}, {"float", "f4"}, {"double", "f8"}, {"signed char", "i1"}, {"unsigned char", "u1"}};
    auto look = [&](E top, int b) {
      walk(top, [&](E e) {
        if (!e->is(Op::Call) || e->call->indirect) return;
        const std::string n = e->call->import >= 0 ? f.I.imports[(size_t)e->call->import].name : f.P.symbol(e->call->func);
        if (n != "__cxa_begin_catch" && n != "__cxa_get_exception_ptr") return;
        std::string t = typeAt(b);
        if (t.empty() || t == "..." || t == "?") return;
        Signature& g = e->call->sig;
        const bool ptr = t.back() == '*';  // işaretçi fırlatılmışsa sonuç o işaretçidir
        std::string in = ptr ? t.substr(0, t.size() - 1) : t;
        if (in.ends_with(" const")) in.resize(in.size() - 6);
        if (in.starts_with("const ")) in.erase(0, 6);
        const auto k = basic.find(in);
        g.retCode = k != basic.end() ? std::string("p") + k->second : in.ends_with("*") ? "pp" : in == "void" ? "pv" : "pz";
        if (g.retCode == "pp") { g.retCode = "pv"; return; }
        g.retType = (ptr && k != basic.end() ? "const " : "") + in + "*";
      });
    };
    for (int b = 0; b < (int)f.bl.size(); b++) {
      if (d.order[(size_t)b] < 0) continue;
      for (Stmt* s : f.bl[(size_t)b].st)
        if (!s->dead) look(s->e, b), look(s->addr, b);
      look(f.bl[(size_t)b].cond, b);
    }
  }

  // Hedefi programdaki sabit bir yerden okunan çağrılar: "tablo[i](...)", "komutlar[i].isle(...)"
  void callTables() {
    index();
    auto look = [&](E top) {
      walk(top, [&](E e) {
        if (!e->is(Op::Call) || !e->call->indirect) return;
        E t = e->k[0];
        for (int g = 0; g < 8 && t->is(Op::Var); g++) {
          const Var& v = f.vars[(size_t)t->var];
          if (v.phi >= 0 || !v.def || v.def->dst != t->var) return;
          t = v.def->e;
        }
        if (!t->is(Op::Load) || t->size != f.ps) return;
        std::vector<std::pair<E, i64>> tm;
        i64 c = 0, step = 0;
        flattenAddr(t->k[0], 1, tm, c);
        const u64 at = f.ps == 4 ? (u32)c : (u64)c;
        if (!f.I.contains(at, (size_t)f.ps)) return;
        for (auto& x : tm) step = step ? std::min(step, std::abs(x.second)) : std::abs(x.second);
        if (tm.empty() ? false : step < f.ps || step % f.ps) return;
        e->call->table = at, e->call->step = (u32)step;
      });
    };
    for (int b : rpo) {
      for (Stmt* s : f.bl[(size_t)b].st)
        if (!s->dead) look(s->e), look(s->addr);
      look(f.bl[(size_t)b].cond);
    }
  }

  // ---------------------------------------------------------------- vektörle yazılan sabitler
  // Derleyici "int a[4] = {5, 3, 9, 1}" ilk değerini tek 16 baytlık yazmaya çevirir; elemanlarına geri ayrılır.
  // Ardışık sıfırlamalar da tek memset olur.
  struct Use {
    int kind;
    E base;
    i64 off;
    int size;
    bool idx;
  };
  bool sameBase(const Use& a, int kind, E base, i64 off) const {
    if (a.kind != kind) return false;
    if (kind == 0) return sameExpr(a.base, base);
    if (kind == 1) {
      for (auto& r : f.frame)
        if (off >= r.first && off < r.second) return a.off >= r.first && a.off < r.second;
      return false;
    }
    return std::abs(a.off - off) < 256;
  }
  void vecConsts() {
    index();
    std::vector<Use> us;
    auto note = [&](E addr, int size) {
      std::vector<std::pair<E, i64>> tm;
      i64 c = 0;
      flattenAddr(addr, 1, tm, c);
      if (f.ps == 4) c = (i32)c;
      Use u{2, nullptr, f.ps == 4 ? (i64)(u32)c : c, size, false};
      if (tm.empty()) return us.push_back(u);
      int b = -1;
      for (size_t i = 0; i < tm.size(); i++)
        if (tm[i].second == 1 && (b < 0 || tm[i].first->is(Op::Stack))) b = (int)i;
      if (b < 0) return;
      u.idx = tm.size() > 1;
      for (size_t i = 0; i < tm.size(); i++)
        if ((int)i != b && tm[i].second % size) return;
      if (tm[(size_t)b].first->is(Op::Stack)) u.kind = 1, u.off = S(tm[(size_t)b].first) + c;
      else u.kind = 0, u.base = tm[(size_t)b].first, u.off = c;
      us.push_back(u);
    };
    bool vec = false;
    for (auto& b : f.bl)
      for (Stmt* s : b.st) {
        if (s->k == Stmt::Store && s->e->size <= 8) note(s->addr, s->e->size);
        if (s->k == Stmt::Store && s->e->size >= 16 && s->e->isC()) vec = true;
      }
    if (!vec) return;
    eachExpr([&](E& e) {
      walk(e, [&](E x) {
        if (x->is(Op::Load) && x->size <= 8) note(x->k[0], x->size);
        if (x->is(Op::Call))
          for (u32 i = x->call->indirect; i < x->n && i - x->call->indirect < x->call->sig.params.size(); i++) {
            const std::string& c = x->call->sig.params[i - x->call->indirect].code;
            if (c.size() == 3 && c[0] == 'p' && (c[1] == 'i' || c[1] == 'u' || c[1] == 'f') && c[2] >= '2') note(x->k[i], c[2] - '0');
          }
      });
    });
    auto nice = [](u64 v) {  // yuvarlak bir double'a benziyor mu?
      const int ex = (int)(v >> 52 & 0x7FF);
      return v == 0 || ((v & 0xFFFFF) == 0 && ex > 0x3FF - 40 && ex < 0x3FF + 60);
    };
    for (auto& b : f.bl) {
      std::vector<Stmt*> out;
      for (size_t ix = 0; ix < b.st.size(); ix++) {
        Stmt* s = b.st[ix];
        if (s->k != Stmt::Store || s->e->size < 16 || !s->e->isC()) { out.push_back(s); continue; }
        if (const u64 g[2] = {s->e->val, s->e->hi}; s->e->size == 16 && (guidStore.count(s) || !guidName((const u8*)g).empty())) { out.push_back(s); continue; }
        const Addr a = split(s->addr);
        const int z = s->e->size;
        const bool zero = !s->e->val && !s->e->hi;
        int k = 0;
        bool mixed = false;
        for (int step = 0; step < 2 && !k && !mixed; step++)
          for (const Use& u : us) {
            if (!sameBase(u, a.kind, a.base, a.off)) continue;
            const bool in = u.off < a.off + z && a.off < u.off + u.size, near = u.idx || (u.off < a.off + z + 16 && a.off < u.off + u.size + 16);
            if (step == 0 ? !in : zero ? !u.idx : !near) continue;
            if ((u.off - a.off) % u.size || (k && k != u.size)) mixed = true;
            k = u.size;
          }
        if (mixed || (k == 1 && zero)) k = 0;
        if (!k && !mixed && zero && z == 16 && a.off % f.ps == 0 && a.kind == 1) {
          bool more = false;  // yanında başka sıfırlama varsa aşağıda memset olur
          for (size_t q : {ix - 1, ix + 1})
            if (q < b.st.size() && b.st[q]->k == Stmt::Store && b.st[q]->e->isC() && b.st[q]->e->size >= 16 && !b.st[q]->e->val && !b.st[q]->e->hi) {
              const Addr c = split(b.st[q]->addr);
              more |= c.kind == a.kind && (c.off == a.off + z || c.off + b.st[q]->e->size == a.off);
            }
          if (!more) k = f.ps;
        }
        if (!k && !zero && z == 16) {
          const u64 v[2] = {s->e->val, s->e->hi};
          bool small = true;
          for (u64 x : v)
            for (int i = 0; i < 2; i++) small &= std::abs((i64)(i32)(x >> (i * 32))) < 1 << 24;
          if (nice(v[0]) && nice(v[1])) k = 8;
          else if (small) k = 4;
        }
        if (!k) { out.push_back(s); continue; }
        for (int i = 0; i < z; i += k) {
          const u64 w = i < 8 ? s->e->val : i < 16 ? s->e->hi : 0;
          Stmt* n = newSet(-1, f.c(w >> ((i & 7) * 8), k), s->va);
          n->k = Stmt::Store;
          n->addr = i ? simplify(f, f.bin(Op::Add, f.ps, f.clone(s->addr), f.c((u64)i, f.ps))) : s->addr;
          out.push_back(n);
        }
      }
      // Sıfırlama dizileri
      std::vector<Stmt*> o2;
      for (size_t i = 0; i < out.size();) {
        auto zeroSt = [&](size_t j) { return j < out.size() && out[j]->k == Stmt::Store && out[j]->e->isC() && !out[j]->e->val && (out[j]->e->size < 16 || !out[j]->e->hi) && out[j]->e->size >= 4; };
        if (!zeroSt(i) || out[i]->e->size < 16) { o2.push_back(out[i++]); continue; }
        const Addr a = split(out[i]->addr);
        i64 lo = a.off, hi = a.off + out[i]->e->size;
        E at = out[i]->addr;
        size_t j = i + 1;
        for (; zeroSt(j); j++) {
          const Addr c = split(out[j]->addr);
          if (c.kind != a.kind || (a.base && !sameExpr(a.base, c.base))) break;
          if (c.off == hi) hi += out[j]->e->size;
          else if (c.off + out[j]->e->size == lo) lo = c.off, at = out[j]->addr;
          else break;
        }
        if (j == i + 1) { o2.push_back(out[i++]); continue; }
        Stmt* n = newSet(-1, f.intrin("__stosb", 0, {at, f.c(0, 1), f.c((u64)(hi - lo), f.ps)}), out[i]->va);
        n->k = Stmt::Eval;
        o2.push_back(n);
        i = j;
      }
      b.st = std::move(o2);
    }
    index();
  }
};
}  // namespace

void optimize(Func& f) { Opt{f}.run(); }

std::vector<u8> idleParams(const Func& f) {
  std::vector<u8> r(f.paramVars.size(), 0);
  if (f.sig.known || f.sig.varargs || f.F.go || f.exact || r.empty() || !f.P.ehOf(f.F.va).empty()) return r;
  std::unordered_set<int> used;
  std::function<void(E)> look = [&](E e) {
    if (e->is(Op::Var)) used.insert(e->var);
    for (u32 i = 0; i < e->n; i++) {
      if (e->is(Op::Call) && Opt::unread(*e->call, i)) {
        E a = e->k[i];
        while ((a->is(Op::ZExt) || a->is(Op::Extract)) && !a->aux) a = a->k[0];
        if (a->is(Op::Var)) continue;
      }
      look(e->k[i]);
    }
  };
  for (const Block& b : f.bl) {
    for (const Stmt* s : b.st) {
      if (s->dead) continue;
      look(s->e);
      if (s->addr) look(s->addr);
    }
    if (b.cond) look(b.cond);
    for (const Phi& p : b.phi)
      for (int a : p.args)
        if (a >= 0) used.insert(a);
  }
  for (size_t i = 0; i < r.size(); i++) r[i] = !used.count(f.paramVars[i]) && f.sig.params[i].name != "this";
  return r;
}

}  // namespace nester::ir
