// Baskınlık ağacı ve tek atamalı (SSA) biçim. Aynı kurucu önce yazmaçlar, sonra yığın hücreleri için çalışır.
#include "ssa.h"

namespace nester::ir {

Dom dominators(const Func& f) {
  const size_t n = f.bl.size();
  Dom d;
  d.order.assign(n, -1), d.idom.assign(n, -1), d.kids.resize(n), d.tin.assign(n, 0), d.tout.assign(n, 0);
  std::vector<std::pair<int, size_t>> st;
  std::vector<u8> seen(n, 0);
  st.push_back({0, 0}), seen[0] = 1;
  while (!st.empty()) {
    auto& [b, i] = st.back();
    const auto& s = f.bl[(size_t)b].succ;
    if (i < s.size()) {
      // Ters sıra: "atlanmayan" dal rpo'da önce gelsin
      int t = s[s.size() - 1 - i++];
      if (!seen[(size_t)t]) seen[(size_t)t] = 1, st.push_back({t, 0});
    } else {
      d.rpo.push_back(b);
      st.pop_back();
    }
  }
  std::reverse(d.rpo.begin(), d.rpo.end());
  for (size_t i = 0; i < d.rpo.size(); i++) d.order[(size_t)d.rpo[i]] = (int)i;
  d.idom[0] = 0;
  for (bool ch = true; ch;) {
    ch = false;
    for (size_t i = 1; i < d.rpo.size(); i++) {
      int b = d.rpo[i], nd = -1;
      for (int p : f.bl[(size_t)b].pred) {
        if (d.order[(size_t)p] < 0 || d.idom[(size_t)p] < 0) continue;
        if (nd < 0) { nd = p; continue; }
        int x = p, y = nd;
        while (x != y) {
          while (d.order[(size_t)x] > d.order[(size_t)y]) x = d.idom[(size_t)x];
          while (d.order[(size_t)y] > d.order[(size_t)x]) y = d.idom[(size_t)y];
        }
        nd = x;
      }
      if (nd != d.idom[(size_t)b]) d.idom[(size_t)b] = nd, ch = true;
    }
  }
  for (size_t i = 1; i < d.rpo.size(); i++) d.kids[(size_t)d.idom[(size_t)d.rpo[i]]].push_back(d.rpo[i]);
  int t = 0;
  std::vector<std::pair<int, size_t>> w{{0, 0}};
  d.tin[0] = t++;
  while (!w.empty()) {
    auto& [b, i] = w.back();
    if (i < d.kids[(size_t)b].size()) {
      int k = d.kids[(size_t)b][i++];
      d.tin[(size_t)k] = t++;
      w.push_back({k, 0});
    } else {
      d.tout[(size_t)b] = t++;
      w.pop_back();
    }
  }
  return d;
}

void rebuildPreds(Func& f) {
  for (auto& b : f.bl) b.pred.clear();
  for (size_t i = 0; i < f.bl.size(); i++)
    for (int s : f.bl[i].succ) f.bl[(size_t)s].pred.push_back((int)i);
}

namespace {
struct Bits {
  std::vector<u64> w;
  explicit Bits(size_t n = 0) : w((n + 63) / 64) {}
  void set(size_t i) { w[i >> 6] |= 1ull << (i & 63); }
  bool get(size_t i) const { return w[i >> 6] >> (i & 63) & 1; }
};
}  // namespace

void buildSSA(Func& f, int lo, int hi, const std::function<int(int)>& entryValue) {
  const size_t nb = f.bl.size(), nn = (size_t)(hi - lo);
  Dom d = dominators(f);
  auto isName = [&](int v) { return v >= lo && v < hi; };
  // Blok başına: önce okunanlar (gen) ve yazılanlar (kill)
  std::vector<Bits> gen(nb, Bits(nn)), kill(nb, Bits(nn)), live(nb, Bits(nn));
  std::vector<std::vector<int>> defBlocks(nn);
  for (int bi : d.rpo) {
    Block& b = f.bl[(size_t)bi];
    Bits &g = gen[(size_t)bi], &k = kill[(size_t)bi];
    auto use = [&](E e) {
      walk(e, [&](E x) {
        if (x->is(Op::Var) && isName(x->var) && !k.get((size_t)(x->var - lo))) g.set((size_t)(x->var - lo));
      });
    };
    auto def = [&](int v) {
      if (isName(v) && !k.get((size_t)(v - lo))) k.set((size_t)(v - lo)), defBlocks[(size_t)(v - lo)].push_back(bi);
    };
    for (Stmt* s : b.st) {
      use(s->e), use(s->addr);
      if (s->clob && lo == 0)
        for (int r = 0; r < 33; r++)
          if (s->clob >> r & 1) def(r);
      def(s->dst), def(s->dst2);
    }
    use(b.cond);
  }
  for (bool ch = true; ch;) {
    ch = false;
    for (size_t i = d.rpo.size(); i--;) {
      size_t b = (size_t)d.rpo[i];
      for (size_t w = 0; w < live[b].w.size(); w++) {
        u64 out = 0;
        for (int s : f.bl[b].succ) out |= live[(size_t)s].w[w];
        u64 in = gen[b].w[w] | (out & ~kill[b].w[w]);
        if (in != live[b].w[w]) live[b].w[w] = in, ch = true;
      }
    }
  }
  // Baskınlık sınırı
  std::vector<std::vector<int>> df(nb);
  for (int b : d.rpo)
    if (f.bl[(size_t)b].pred.size() >= 2)
      for (int p : f.bl[(size_t)b].pred) {
        if (d.order[(size_t)p] < 0) continue;
        for (int r = p; r != d.idom[(size_t)b]; r = d.idom[(size_t)r]) {
          auto& v = df[(size_t)r];
          if (v.empty() || v.back() != b) v.push_back(b);
          if (r == 0) break;
        }
      }
  // phi yerleştirme (yalnız canlı olanlar)
  std::vector<std::vector<std::pair<int, size_t>>> phiName(nb);  // (ad, phi sırası)
  {
    std::vector<int> mark(nb, -1), queued(nb, -1);
    for (size_t v = 0; v < nn; v++) {
      std::vector<int> work = defBlocks[v];
      for (int b : work) queued[(size_t)b] = (int)v;
      while (!work.empty()) {
        int b = work.back();
        work.pop_back();
        for (int y : df[(size_t)b]) {
          if (mark[(size_t)y] == (int)v) continue;
          mark[(size_t)y] = (int)v;
          if (live[(size_t)y].get(v)) {
            Phi p;
            p.args.assign(f.bl[(size_t)y].pred.size(), -1);
            phiName[(size_t)y].push_back({(int)v, f.bl[(size_t)y].phi.size()});
            f.bl[(size_t)y].phi.push_back(std::move(p));
          }
          if (queued[(size_t)y] != (int)v) queued[(size_t)y] = (int)v, work.push_back(y);
        }
      }
    }
  }
  // Yeniden adlandırma
  constexpr int kNone = -2, kUndef = -1;
  std::vector<int> cur(nn, kNone);
  std::vector<std::pair<int, int>> undo;
  auto value = [&](int name) {
    int& c = cur[(size_t)(name - lo)];
    if (c == kNone) return entryValue(name);
    return c;
  };
  auto setCur = [&](int name, int v) {
    undo.push_back({name - lo, cur[(size_t)(name - lo)]});
    cur[(size_t)(name - lo)] = v;
  };
  std::function<void(E)> ren = [&](E e) {
    if (!e) return;
    if (e->is(Op::Var) && isName(e->var)) {
      int v = value(e->var);
      if (v < 0) e->op = Op::Undef, e->var = -1;
      else e->var = v;
      return;
    }
    for (u32 i = 0; i < e->n; i++) ren(e->k[i]);
  };
  auto fresh = [&](int name, int bi) {
    Var v = f.vars[(size_t)name];
    v.block = bi, v.def = nullptr, v.phi = -1, v.uses = 0;
    f.vars.push_back(v);
    return (int)f.vars.size() - 1;
  };
  struct Frame {
    int b;
    size_t kid = 0, undo = 0;
  };
  std::vector<Frame> st;
  auto enter = [&](int bi) {
    st.push_back({bi, 0, undo.size()});
    for (auto& [name, pi] : phiName[(size_t)bi]) {
      int v = fresh(name + lo, bi);
      f.bl[(size_t)bi].phi[pi].dst = v;
      f.vars[(size_t)v].phi = (int)pi;
      setCur(name + lo, v);
    }
    const size_t cnt = f.bl[(size_t)bi].st.size();
    for (size_t i = 0; i < cnt; i++) {
      Stmt* s = f.bl[(size_t)bi].st[i];
      ren(s->e), ren(s->addr);
      if (s->clob && lo == 0) {
        for (int r = 0; r < 33; r++)
          if (s->clob >> r & 1) setCur(r, kUndef);
        s->clob = 0;
      }
      for (int* p : {&s->dst, &s->dst2})
        if (isName(*p)) {
          int v = fresh(*p, bi);
          setCur(*p, v);
          *p = v;
          f.vars[(size_t)v].def = s;
        }
    }
    ren(f.bl[(size_t)bi].cond);
    std::vector<int> done;
    for (int s : f.bl[(size_t)bi].succ) {
      if (std::find(done.begin(), done.end(), s) != done.end()) continue;
      done.push_back(s);
      for (auto& [name, pi] : phiName[(size_t)s]) {
        int v = value(name + lo);
        const auto& pr = f.bl[(size_t)s].pred;
        for (size_t k = 0; k < pr.size(); k++)
          if (pr[k] == bi) f.bl[(size_t)s].phi[pi].args[k] = v < 0 ? -1 : v;
      }
    }
  };
  enter(0);
  while (!st.empty()) {
    Frame& t = st.back();
    if (t.kid < d.kids[(size_t)t.b].size()) {
      enter(d.kids[(size_t)t.b][t.kid++]);
    } else {
      while (undo.size() > t.undo) cur[(size_t)undo.back().first] = undo.back().second, undo.pop_back();
      st.pop_back();
    }
  }
  // Ulaşılamayan blokların içini boşalt
  for (size_t b = 0; b < nb; b++)
    if (d.order[b] < 0) f.bl[b].st.clear(), f.bl[b].phi.clear(), f.bl[b].cond = nullptr;
}

bool toSSA(Func& f) {
  if (f.bl.empty()) return false;
  rebuildPreds(f);
  if (!f.bl[0].pred.empty()) {  // girişe geri atlanıyor: öne boş blok koy
    Block old = std::move(f.bl[0]);
    int id = (int)f.bl.size();
    f.bl[0] = Block{};
    f.bl[0].va = f.bl[0].tva = old.va;
    f.bl[0].succ = {id};
    f.bl.push_back(std::move(old));
    for (size_t i = 1; i < f.bl.size(); i++)
      for (int& s : f.bl[i].succ)
        if (s == 0) s = id;
    rebuildPreds(f);
  }
  // Geçici değişkenlerin tanımları
  for (size_t b = 0; b < f.bl.size(); b++)
    for (Stmt* s : f.bl[b].st)
      for (int v : {s->dst, s->dst2})
        if (v >= kRegs) f.vars[(size_t)v].def = s, f.vars[(size_t)v].block = (int)b;
  // Giriş değerleri: sp ve yazmaç parametreleri
  std::vector<Stmt*> head;
  auto put = [&](int dst, E e) {
    Stmt* s = new (f.alloc(sizeof(Stmt))) Stmt();
    s->dst = dst, s->e = e, s->va = f.F.va;
    head.push_back(s);
  };
  put(4 /*rsp*/, f.stack(f.F.entrySp));
  if (f.F.entryFpReg >= 0) put(f.F.entryFpReg, f.stack(f.F.entryFp));
  for (int k = 0; k < 8; k++)
    if (f.stIn >> k & 1) put(kX87 + 7 - k, f.intrin("__st", 8, {f.c((u64)k, 4)}));
  for (size_t i = 0; i < f.sig.params.size(); i++) {
    const ParamInfo& p = f.sig.params[i];
    int id = f.newVar(VK::Param, p.size ? p.size : f.ps, p.kind == ParamInfo::Gpr ? p.where : p.kind == ParamInfo::Xmm ? 16 + p.where : -1);
    f.vars[(size_t)id].slot = (i32)i;
    f.vars[(size_t)id].block = 0;
    f.paramVars.push_back(id);
    if (p.kind == ParamInfo::Gpr) put(p.where, f.zx(f.v(id), f.ps));
    if (p.kind == ParamInfo::Xmm) put(16 + p.where, f.zx(f.v(id), f.vars[16].size));
  }
  f.bl[0].st.insert(f.bl[0].st.begin(), head.begin(), head.end());
  buildSSA(f, 0, kRegs, [&](int r) {
    if (r >= 32) return -1;
    int& v = f.entryVars[r];
    if (v < 0) {
      v = f.newVar(VK::Entry, f.vars[(size_t)r].size, r);
      f.vars[(size_t)v].block = 0;
    }
    return v;
  });
  return true;
}

void renameVars(Func& f, int lo, int hi) {
  if (hi <= lo) return;
  buildSSA(f, lo, hi, [](int) { return -1; });
}

// ---------------------------------------------------------------- metin dökümü (geliştirme)
static const char* const kOpNames[] = {"const", "stack", "var", "undef", "load", "neg", "not", "!", "zext", "sext", "ext", "bswap", "fneg", "fabs", "fsqrt", "i2f", "u2f", "f2i", "f2f",
                                       "+", "-", "*", "mulhu", "mulhs", "/u", "/s", "%u", "%s", "&", "|", "^", "<<", ">>", ">>s", "rol", "ror", "concat", "==", "!=", "<u", "<=u", "<s", "<=s",
                                       "==f", "!=f", "<f", "<=f", "&&", "||", "+f", "-f", "*f", "/f", "select", "ins", "flags", "cond", "call", "intrin", "result", "tuple"};
static std::string dumpE(E e) {
  if (!e) return "-";
  std::string s;
  switch (e->op) {
    case Op::Const: s = std::format("0x{:X}", e->val); break;
    case Op::Stack: s = std::format("SP{:+X}", (i64)e->val); break;
    case Op::Var: s = std::format("v{}", e->var); break;
    case Op::Undef: s = "undef"; break;
    default:
      s = e->is(Op::Intrin) ? e->name : e->is(Op::Call) ? (e->call->name.empty() ? std::format("call_{:X}", e->call->func) : e->call->name) : kOpNames[(int)e->op];
      if (e->aux) s += std::format("#{}", e->aux);
      s += "(";
      for (u32 i = 0; i < e->n; i++) s += (i ? ", " : "") + dumpE(e->k[i]);
      s += ")";
  }
  return s + std::format(":{}", e->size);
}
std::string dump(const Func& f) {
  std::string o;
  for (size_t b = 0; b < f.bl.size(); b++) {
    const Block& k = f.bl[b];
    o += std::format("B{} @{:X}  pred:", b, k.va);
    for (int p : k.pred) o += std::format(" {}", p);
    o += "\n";
    for (auto& p : k.phi) {
      if (p.dead) continue;
      o += std::format("    v{}:{} = phi(", p.dst, p.dst >= 0 ? f.vars[(size_t)p.dst].size : 0);
      for (int a : p.args) o += std::format(" v{}", a);
      o += " )\n";
    }
    for (Stmt* s : k.st) {
      if (s->dead) continue;
      o += "    ";
      if (s->k == Stmt::Store) o += "*(" + dumpE(s->addr) + ") = ";
      else if (s->k == Stmt::Set) o += std::format("v{}{} = ", s->dst, s->dst2 >= 0 ? std::format(",v{}", s->dst2) : "");
      o += dumpE(s->e) + "\n";
    }
    static const char* const t[] = {"goto", "if", "switch", "ret", "stop"};
    o += std::format("    {} {} ->", t[(int)k.term], dumpE(k.cond));
    for (int p : k.succ) o += std::format(" B{}", p);
    o += "\n";
  }
  return o;
}

std::string verify(const Func& f) {
  const Dom d = dominators(f);
  struct Def { int block = -1, at = 0; };  // at: 0 phi, 1.. komut sırası
  std::vector<Def> def(f.vars.size());
  std::string err;
  auto fail = [&](std::string s) { if (err.empty()) err = std::move(s); };
  auto define = [&](int v, int b, int at) {
    if (v < 0) return;
    if (def[(size_t)v].block >= 0) fail(std::format("v{} iki kez tanımlı (B{}, B{})", v, def[(size_t)v].block, b));
    def[(size_t)v] = {b, at};
  };
  for (int b : d.rpo) {
    const Block& bl = f.bl[(size_t)b];
    for (auto& p : bl.phi)
      if (!p.dead) define(p.dst, b, 0);
    int at = 1;
    for (const Stmt* s : bl.st) {
      if (!s->dead && s->k == Stmt::Set) define(s->dst, b, at), define(s->dst2, b, at);
      at++;
    }
  }
  std::unordered_set<const Expr*> seen;
  auto known = [&](int v) { return f.vars[(size_t)v].kind == VK::Param || f.vars[(size_t)v].kind == VK::Entry; };
  auto tree = [&](E root, int b, int at) {
    walk(root, [&](E e) {
      if (!seen.insert(e).second) fail(std::format("B{}: bir düğümün iki sahibi var (op {})", b, (int)e->op));
      for (u32 i = 0; i < e->n; i++)
        if (!e->k[i]) return fail(std::format("B{}: boş işlenen (op {})", b, (int)e->op));
      switch (e->op) {
        case Op::Var: {
          const Def& q = def[(size_t)e->var];
          if (q.block < 0) { if (!known(e->var)) fail(std::format("B{}: v{} hiç tanımlanmamış", b, e->var)); break; }
          if (q.block == b ? q.at >= at : !d.dominates(q.block, b)) fail(std::format("B{}: v{} tanımından önce okunuyor (B{})", b, e->var, q.block));
          break;
        }
        case Op::Add: case Op::Sub: case Op::Mul: case Op::And: case Op::Or: case Op::Xor:
          if (e->k[0]->size != e->size || e->k[1]->size != e->size) fail(std::format("B{}: işlenen boyları farklı (op {}: {} {} -> {})", b, (int)e->op, e->k[0]->size, e->k[1]->size, e->size));
          break;
        case Op::Eq: case Op::Ne: case Op::ULt: case Op::ULe: case Op::SLt: case Op::SLe:
          if (e->k[0]->size != e->k[1]->size) fail(std::format("B{}: karşılaştırılan boylar farklı ({} {})", b, e->k[0]->size, e->k[1]->size));
          break;
        case Op::Select:
          if (e->k[1]->size != e->size || e->k[2]->size != e->size) fail(std::format("B{}: seçimin dalları farklı boyda", b));
          break;
        case Op::ZExt: case Op::SExt:
          if (e->k[0]->size >= e->size) fail(std::format("B{}: genişletme küçültüyor ({} -> {})", b, e->k[0]->size, e->size));
          break;
        case Op::Extract:
          if (e->aux + e->size > e->k[0]->size) fail(std::format("B{}: parça taşıyor ({}+{} / {})", b, e->aux, e->size, e->k[0]->size));
          break;
        default: break;
      }
    });
  };
  for (int b : d.rpo) {
    const Block& bl = f.bl[(size_t)b];
    std::vector<int> in;
    for (int q : bl.pred)
      if (d.order[(size_t)q] >= 0) in.push_back(q);
    for (auto& p : bl.phi) {
      if (p.dead) continue;
      if (p.args.size() != bl.pred.size()) { fail(std::format("B{}: phi {} argüman, {} öncül", b, p.args.size(), bl.pred.size())); continue; }
      for (size_t i = 0; i < p.args.size(); i++) {
        const int a = p.args[i], q = bl.pred[i];
        if (a < 0 || d.order[(size_t)q] < 0) continue;
        const Def& w = def[(size_t)a];
        if (w.block < 0) { if (!known(a)) fail(std::format("B{}: phi v{} <- v{} hiç tanımlanmamış", b, p.dst, a)); }
        else if (!d.dominates(w.block, q)) fail(std::format("B{}: phi v{} <- v{}: tanım (B{}) öncülü (B{}) kapsamıyor", b, p.dst, a, w.block, q));
      }
    }
    int at = 1;
    for (const Stmt* s : bl.st) {
      if (!s->dead) {
        if (s->e) tree(s->e, b, at);
        if (s->addr) tree(s->addr, b, at);
        if (s->k == Stmt::Set && s->dst >= 0 && s->dst2 < 0 && s->e->size != f.vars[(size_t)s->dst].size) fail(std::format("B{}: v{} boyu {} ama değeri {}", b, s->dst, f.vars[(size_t)s->dst].size, s->e->size));
      }
      at++;
    }
    if (bl.cond) tree(bl.cond, b, at);
    for (int t : bl.succ) {
      const auto &p = f.bl[(size_t)t].pred;
      if (std::count(p.begin(), p.end(), b) != std::count(bl.succ.begin(), bl.succ.end(), t)) fail(std::format("B{} -> B{}: öncül listesi uyumsuz", b, t));
    }
  }
  return err;
}

}  // namespace nester::ir
