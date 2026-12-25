// Programın bütününe bakarak imzaları iyileştirir: her fonksiyon bir kez çözülür, parametre ve dönüş değerlerinden
// öğrenilen tipler çağıranlara, çağrı yerinde bilinen sınıflar çağrılanlara taşınır; sanal çağrılar imzasını bulur.
#include "backend.h"
#include "golang.h"
#include "helpers.h"
#include "nester/decompiler.h"
#include "vcalls.h"

namespace nester {
namespace {

bool learnFrom(const Program& p, const Signatures& s, const ClassMap* c, const Function& f, ir::Learned& l) {
  ir::Func fn(p, s, c, f);
  const TypeScope scope(fn.ov->types.get(), p.debug.get());
  std::string err;
  if (!ir::lift(fn, err) || !ir::toSSA(fn)) return false;
  ir::optimize(fn);
  const std::vector<u8> idle = ir::idleParams(fn);
  ir::leaveSSA(fn);
  if (!fn.ov->locals.empty()) ir::nameKeys(fn);
  ir::Types t(fn);
  t.solve();
  t.learn(l);
  for (size_t i = 0; i < idle.size() && i < l.sig.params.size(); i++) l.sig.params[i].filler |= idle[i] != 0;
  return true;
}

bool isA(const ClassMap& c, int k, const std::string& base) {
  const ClassInfo& q = c.classes[(size_t)k];
  return q.name == base || std::find(q.ancestors.begin(), q.ancestors.end(), base) != q.ancestors.end();
}
// Nesnenin başı aynı zamanda "base" nesnesinin başı mı?
bool startsWith(const ClassMap& c, int k, const std::string& base) {
  for (int g = 0; g < 32 && k >= 0; g++) {
    const ClassInfo& q = c.classes[(size_t)k];
    if (q.name == base) return true;
    if (q.bases.empty() || q.bases[0].offset != 0 || q.bases[0].isVirtual) return false;
    if (q.bases[0].name == base) return true;
    k = c.byName(q.bases[0].name);
  }
  return false;
}
int commonClass(const ClassMap& c, const std::vector<int>& v) {
  if (v.empty() || std::find(v.begin(), v.end(), -1) != v.end()) return -1;
  std::vector<std::string> cand{c.classes[(size_t)v[0]].name};
  cand.insert(cand.end(), c.classes[(size_t)v[0]].ancestors.begin(), c.classes[(size_t)v[0]].ancestors.end());
  for (const std::string& n : cand) {
    const int k = c.byName(n);
    if (k >= 0 && std::all_of(v.begin(), v.end(), [&](int q) { return isA(c, q, n); })) return k;
  }
  return -1;
}
}  // namespace

// Aynı yerden çağrılan fonksiyonların ortak imzası
static void joinInto(Signature& a, const Signature& g) {
  const size_t both = std::min(a.params.size(), g.params.size());
  for (size_t i = 0; i < both; i++) {
    ParamInfo& p = a.params[i];
    const ParamInfo& q = g.params[i];
    p.size = std::max(p.size, q.size), p.filler &= q.filler;
    if (p.code.empty()) p.code = q.code, p.type = q.type;
    else if (!q.code.empty() && (q.code != p.code || q.type != p.type)) p.code.clear(), p.type.clear();
  }
  for (size_t i = both; i < g.params.size(); i++) a.params.push_back(g.params[i]);
  if (g.retSize && g.retFloat && !a.retFloat) a.retFloat = true, a.inXmm = g.inXmm, a.retSize = g.retSize, a.retCode = g.retCode, a.retType = g.retType;
  if (g.retSize > a.retSize && !a.retFloat) a.retSize = g.retSize;
  if (a.retCode.empty() && a.retFloat == g.retFloat) a.retCode = g.retCode, a.retType = g.retType;
  for (size_t i = 0; i < g.more.size(); i++)
    if (i >= a.more.size()) a.more.push_back(g.more[i]);
    else if (a.more[i].code.empty() && a.more[i].isFloat == g.more[i].isFloat) a.more[i].code = g.more[i].code, a.more[i].type = g.more[i].type;
  a.pops = std::max(a.pops, g.pops);
}

static bool sameSignature(const Signature& a, const Signature& b) {
  auto one = [](const auto& p, const auto& q) { return p.size == q.size && p.code == q.code && p.type == q.type && p.where == q.where; };
  for (size_t i = 0; i < a.params.size() && i < b.params.size(); i++)
    if (a.params[i].filler != b.params[i].filler) return false;
  return a.retSize == b.retSize && a.retFloat == b.retFloat && a.inXmm == b.inXmm && a.retCode == b.retCode && a.retType == b.retType && a.pops == b.pops && std::equal(a.params.begin(), a.params.end(), b.params.begin(), b.params.end(), one) &&
         std::equal(a.more.begin(), a.more.end(), b.more.begin(), b.more.end(), one);
}

std::vector<u64> Signatures::tableTargets(const Program& p, u64 table, u32 step) {
  std::vector<u64> r;
  for (u64 at = table; r.size() < 4096; at += step) {
    u64 v = 0;
    if (!p.img->readPtr(at, v) || p.functionIndex(v) < 0) break;
    if (at != table && step == (u32)p.img->ptrSize() && !p.xrefsTo(at).empty()) break;  // başka bir tablo başlıyor
    r.push_back(v);
    if (!step) break;
  }
  return r;
}
std::span<const u64> Signatures::targetsAt(u64 callVa) const {
  auto it = targets_.find(callVa);
  return it == targets_.end() ? std::span<const u64>{} : std::span<const u64>(it->second);
}

Signatures::Signatures() = default;
Signatures::~Signatures() = default;

std::vector<u64> Signatures::settle() {
  std::vector<u64> r;
  if (P->img->x64 || vcalls_.size() != P->funcs.size()) return r;
  auto known = [&](size_t i, const x86::Insn& in) -> i32 {
    u64 t = in.target();
    i32 k = -1;
    if (!t && in.nops && in.op[0].absMem()) k = P->importIndex((u64)in.op[0].imm);
    if (!t && k < 0)
      if (auto it = imports_[i].find(in.va); it != imports_[i].end()) k = it->second;
    const Function* f = t ? P->functionAt(t) : nullptr;
    for (int hop = 0; f && f->thunk && hop < 6; hop++) {
      if (f->thunkImport >= 0) {
        k = f->thunkImport, t = 0;
        break;
      }
      t = f->thunkTarget, f = P->functionAt(t);
    }
    switch (const Helper h = classifyHelper(*P, t, k, in)) {
      case Helper::None: break;
      case Helper::Chkstk: return kPopsAlloca;
      case Helper::SehProlog: return kPopsSehProlog;
      case Helper::SehEpilog: return kPopsSehEpilog;
      case Helper::EhProlog: return kPopsEhProlog;
      default: return (h >= Helper::LDiv && h <= Helper::ULRem) || h == Helper::LDivRem || h == Helper::ULDivRem ? 16 : kPopsNoArgs;
    }
    if (k >= 0) {
      const Signature g = forImport((u32)k);
      return g.known ? (i32)g.pops : kPopsUnknown;
    }
    if (t) return !f || f->noreturn ? kPopsUnknown : (i32)of(t).pops;
    if (const Signature* v = virtualAt(in.va)) return (i32)v->pops;
    const auto it = sure_.find(in.va);
    return it == sure_.end() ? kPopsUnknown : it->second;
  };
  std::unordered_map<u64, i32> now = solvePops(*P, vcalls_, known);
  for (auto& [at, v] : sure_) now.try_emplace(at, v);
  for (auto& [at, v] : now)
    if (auto it = pops_.find(at); it == pops_.end() || it->second != v) r.push_back(at);
  pops_ = std::move(now);
  return r;
}

std::optional<Signature> Signatures::virtualOf(const ClassMap& c, int cls, int table, int slot) const {
  if (cls < 0 || (size_t)cls >= c.classes.size()) return {};
  const std::string& name = c.classes[(size_t)cls].name;
  const Image& I = *P->img;
  std::optional<Signature> best;
  bool onStack = false;
  const auto has = [&](const ClassInfo& q) { return (size_t)table < q.vtables.size() && (size_t)slot < q.vtables[(size_t)table].methods.size(); };
  if (const ClassInfo& q = c.classes[(size_t)cls]; (size_t)table < q.vtables.size() && !has(q)) {
    // Giriş bu sınıfın tablosunda yok, nesne aslında türeyen bir sınıftan: ancak hepsi aynı sınıftan alıyorsa anlamı tektir
    std::vector<int> v;
    for (size_t k = 0; k < c.classes.size(); k++)
      if (!table && !c.classes[k].ancestors.empty() && has(c.classes[k]) && startsWith(c, (int)k, name)) v.push_back((int)k);
    if (v.empty()) return {};
    int top = v[0];  // girişi getiren en üst sınıf
    for (int g = 0, k = top; g < 32; g++) {
      const ClassInfo& w = c.classes[(size_t)k];
      if (w.bases.empty() || w.bases[0].offset || w.bases[0].isVirtual || (k = c.byName(w.bases[0].name)) < 0) break;
      if (has(c.classes[(size_t)k])) top = k;
    }
    for (int b : v)
      if (!startsWith(c, b, c.classes[(size_t)top].name)) return {};
  }
  for (size_t k = 0; k < c.classes.size(); k++) {
    const ClassInfo& q = c.classes[k];
    if ((int)k != cls && (table || q.ancestors.empty() || !startsWith(c, (int)k, name))) continue;
    if ((size_t)table >= q.vtables.size() || (size_t)slot >= q.vtables[(size_t)table].methods.size()) continue;
    const int fi = P->functionIndex(q.vtables[(size_t)table].methods[(size_t)slot]);
    if (fi < 0 || P->funcs[(size_t)fi].noreturn) continue;  // saf sanal giriş
    const Signature& g = of(P->funcs[(size_t)fi].va);
    onStack |= c.stackThis(P->funcs[(size_t)fi].va);
    if (!best) {
      best = g;
      continue;
    }
    joinInto(*best, g);
  }
  if (!best || best->varargs) return {};
  if (onStack) {
    if (best->params.empty() || best->params[0].kind != ParamInfo::Stack || best->params[0].where != 4) return best->known = best->guessed = best->noreturn = false, best;
  } else if (best->params.empty() || best->params[0].kind != ParamInfo::Gpr || best->params[0].where != 1) {
    ParamInfo t;
    t.where = 1, t.size = (u8)I.ptrSize();
    best->params.insert(best->params.begin(), t);
  }
  ParamInfo& t = best->params[0];
  t.name = "this", t.code = "pz", t.type = name + "*";
  best->known = best->guessed = best->noreturn = false;
  return best;
}

const Signature* Signatures::virtualAt(u64 callVa) const {
  auto it = virt_.find(callVa);
  return it == virt_.end() ? nullptr : &it->second;
}

void Signatures::refine(const ClassMap* c) {
  const size_t n = P->funcs.size();
  const auto ov = P->overrides();
  const TypeScope scope(ov->types.get(), P->debug.get());
  std::vector<ir::Learned> out(n);
  std::vector<u8> ok(n, 0), changedSig(n, 0), again(n, 1);
  // Aynı fonksiyon yalnız çağırdıklarının imzası ya da içindeki dolaylı çağrıların hedefi değişince yeniden çözülür
  std::vector<std::vector<u32>> callees(n);
  parallelFor(n, [&](size_t i) {
    for (u64 c : P->funcs[i].callees)
      if (const int k = P->functionIndex(c); k >= 0) {
        callees[i].push_back((u32)k);
        for (int hop = 0, t = k; hop < 4 && P->funcs[(size_t)t].thunkTarget; hop++) {
          if ((t = P->functionIndex(P->funcs[(size_t)t].thunkTarget)) < 0) break;
          callees[i].push_back((u32)t);
        }
      }
  });
  std::vector<float> took(timing() ? n : 0);
  for (int round = 0; round < 3; round++) {
    std::fill(took.begin(), took.end(), 0.f);
    parallelFor(n, [&](size_t i) {
      const Function& f = P->funcs[i];
      if (f.blocks.empty() || f.thunk || !again[i]) return;
      if (f.go && of(f.va).known) return;  // imzası kesin; Go'da çağrılanlara taşınacak sınıf da yok
      out[i] = {}, ok[i] = 0;
      struct Args {
        const Program& p;
        const Signatures& s;
        const ClassMap* c;
        const Function& f;
        ir::Learned& l;
        bool ok;
      } a{*P, *this, c, f, out[i], false};
      const auto t0 = std::chrono::steady_clock::now();
      const unsigned long e = guardedCall([](void* q) { Args& x = *(Args*)q; x.ok = learnFrom(x.p, x.s, x.c, x.f, x.l); }, &a);
      ok[i] = !e && a.ok;
      if (!took.empty()) took[i] = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - t0).count();
    });
    if (!took.empty()) timeReport("tip öğrenme", took, [&](size_t i) { return std::format("{:X} ({} blok)", P->funcs[i].va, P->funcs[i].blocks.size()); });
    // Çağrı yerlerinde verilen sınıflar
    std::map<std::pair<u64, int>, std::vector<int>> given;
    if (c)
      for (size_t i = 0; i < n; i++)
        for (auto& a : out[i].args) {
          auto& v = given[{a.func, a.index}];
          if (std::find(v.begin(), v.end(), a.cls) == v.end()) v.push_back(a.cls);
        }
    bool changed = false;
    std::fill(changedSig.begin(), changedSig.end(), (u8)0), std::fill(again.begin(), again.end(), (u8)0);
    // Windows'un geri çağırdığı fonksiyonların prototipi tipinden bellidir
    for (size_t i = 0; i < n; i++)
      for (auto& [va, type] : out[i].callbacks) {
        const ApiProto* a = findCallback(type);
        const int k = P->functionIndex(va);
        if (!a || k < 0 || P->funcs[(size_t)k].thunk || P->funcs[(size_t)k].go) continue;
        Signature& old = map_[va];
        if (old.known) continue;
        Signature g = forApi(*a, P->img->x64);
        // Fonksiyonun kullandığı parametreler prototipe uymalı
        bool fits = P->img->x64 || old.pops == g.pops;
        for (const ParamInfo& p : old.params) fits &= std::any_of(g.params.begin(), g.params.end(), [&](const ParamInfo& q) { return q.kind == p.kind && q.where == p.where; });
        if (!fits) continue;
        g.noreturn = old.noreturn;
        old = std::move(g), changed = true, changedSig[(size_t)k] = again[(size_t)k] = 1;
      }
    for (size_t i = 0; i < n; i++) {
      if (!ok[i]) continue;
      Signature& old = map_[P->funcs[i].va];
      if (old.known) continue;
      Signature g = out[i].sig;
      if (c && g.params.size() == old.params.size())
        for (size_t k = 0; k < g.params.size(); k++) {
          ParamInfo& p = g.params[k];
          if (p.size != P->img->ptrSize() || p.isFloat || (!p.code.empty() && p.code != "pv")) continue;
          auto it = given.find({P->funcs[i].va, (int)k});
          if (it == given.end()) continue;
          if (const int b = commonClass(*c, it->second); b >= 0) {
            const std::string t = c->classes[(size_t)b].name + "*";
            again[i] |= old.params[k].type != t;  // kendi gövdesinin henüz bilmediği tip
            p.code = "pz", p.type = t;
          }
        }
      bool diff = g.params.size() != old.params.size() || g.retCode != old.retCode || g.retType != old.retType || g.more.size() != old.more.size();
      for (size_t k = 0; k < g.more.size() && k < old.more.size(); k++) diff |= g.more[k].code != old.more[k].code || g.more[k].type != old.more[k].type;
      for (size_t k = 0; k < g.params.size() && k < old.params.size(); k++)
        diff |= g.params[k].filler != old.params[k].filler || g.params[k].size != old.params[k].size || g.params[k].code != old.params[k].code || g.params[k].type != old.params[k].type || g.params[k].extent != old.params[k].extent || g.params[k].array != old.params[k].array || g.params[k].keeps != old.params[k].keeps;
      changed |= diff, changedSig[i] = diff;
      old = std::move(g);
    }
    // Köprüler hedefin imzasını taşır
    for (const Function& f : P->funcs)
      if (f.thunkTarget && f.thunkImport < 0)
        if (auto it = map_.find(f.thunkTarget); it != map_.end() && f.thunkTarget != f.va) map_[f.va] = Signature(it->second);
    std::unordered_map<u64, Signature> next;
    targets_.clear();
    for (size_t i = 0; i < n; i++)
      for (auto& t : out[i].tables) {
        std::vector<u64> to = tableTargets(*P, t.table, t.step);
        if (to.empty()) continue;
        std::optional<Signature> g;
        bool ok2 = true;
        for (u64 fn : to) {
          const Signature& q = of(fn);
          if (g && (q.pops != g->pops || q.varargs)) ok2 = false;
          if (!g) g = q;
          else joinInto(*g, q);
        }
        if (ok2 && !g->varargs) g->known = g->guessed = g->noreturn = false, next[t.at] = *g;
        targets_[t.at] = std::move(to);
      }
    if (c) {
      std::map<std::tuple<int, int, int>, std::optional<Signature>> memo;
      for (size_t i = 0; i < n; i++)
        for (auto& v : out[i].virt) {
          auto [it, fresh] = memo.try_emplace({v.cls, v.table, v.slot});
          if (fresh) it->second = virtualOf(*c, v.cls, v.table, v.slot);
          if (it->second) next[v.at] = *it->second;
        }
    }
    changed |= next.size() != virt_.size();
    // Dolaylı çağrısının imzası yeni bulunan ya da değişen fonksiyonlar
    auto indirect = [&](u64 at) {
      if (const int k = P->functionContaining(at); k >= 0) again[(size_t)k] = 1;
    };
    for (auto& [at, g] : next)
      if (auto it = virt_.find(at); it == virt_.end() || !sameSignature(it->second, g)) indirect(at);
    for (auto& [at, g] : virt_)
      if (!next.count(at)) indirect(at);
    virt_ = std::move(next);
    for (u64 at : settle()) indirect(at), changed = true;
    if (!changed) break;
    parallelFor(n, [&](size_t i) {
      for (size_t k = 0; k < callees[i].size() && !again[i]; k++) again[i] = changedSig[callees[i][k]];
    });
  }
}

}  // namespace nester
