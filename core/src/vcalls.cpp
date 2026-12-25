#include "vcalls.h"

#include <atomic>

#include "helpers.h"

namespace nester {
using namespace x86;

namespace {
u64 mix(u64 h, u64 v) {
  h = (h ^ v) * 0x9E3779B97F4A7C15ull;
  h ^= h >> 32;
  h *= 0xD6E8FEB86659FD93ull;
  return (h ^ (h >> 29)) | 1;
}
enum : u64 { kThis = 1, kOwn, kResult, kImport, kGlobal, kVirtual, kArg, kDirect };

// Değerin nereden geldiği: bir kökten (this, bir fonksiyonun sonucu, genel değişken) başlayan okuma yolu
struct Org {
  u64 h = 0;       // 0: bilinmiyor
  i64 off = 0;     // at 1: this'ten uzaklık; 3: tablodaki yer
  i8 at = 0;       // 1: this, 2: bir sanal tablosu, 3: tablodaki giriş
  i8 table = 0;
  bool operator==(const Org&) const = default;
};

bool isReg(const Operand& o, int r) { return o.isReg() && o.reg.cls == RC::Gpr && o.reg.idx == r; }
}  // namespace

std::vector<VCall> virtualCalls(const Program& p, const ClassMap* c, const Function& f, const std::unordered_map<u64, i32>& imports) {
  std::vector<VCall> out;
  const bool x64 = p.img->x64;
  const int ps = p.img->ptrSize();
  if (f.blocks.empty() || f.go) return out;
  Insn in;
  auto indirect = [&](const Block& b, const Insn& q) { return !q.target() && q.nops && (q.flow == Flow::Call || (q.flow == Flow::Jump && b.succ.empty())); };
  bool any = false;
  for (auto& b : f.blocks)
    for (u64 a = b.start; a < b.end && !any && p.decode(a, in); a = in.next()) any = indirect(b, in);
  if (!any) return out;

  const int cls = c ? c->ownerOf(f.va) : -1;
  int table = 0;
  u32 base = 0;  // this'in nesne içindeki yeri: ikinci bir tabanın metodu oradan başlar
  if (cls >= 0) {
    const auto& vt = c->classes[(size_t)cls].vtables;
    for (size_t t = 0; t < vt.size(); t++)
      if (std::find(vt[t].methods.begin(), vt[t].methods.end(), f.va) != vt[t].methods.end()) {
        table = (int)t, base = vt[t].offset;
        break;
      }
  }
  const u64 self = cls >= 0 ? mix(kThis, (u64)cls) : mix(kOwn, f.va);
  auto thisAt = [&](i64 off) { return Org{mix(self, (u64)(base + off) * 2 + 1), off, 1, (i8)table}; };
  auto load = [&](const Org& o, i64 disp) -> Org {
    if (!o.h) return {};
    Org r{mix(o.h, (u64)disp * 4 + 2), disp, 0, o.table};
    if (o.at == 1) {
      r.h = mix(mix(self, (u64)(base + o.off + disp) * 2 + 1), 2);
      if (cls < 0) return r.at = o.off + disp == 0 ? 2 : 0, r;
      const auto& vt = c->classes[(size_t)cls].vtables;
      for (size_t t = 0; t < vt.size() && t < 100; t++)
        if (vt[t].offset == base + o.off + disp) r.at = 2, r.table = (i8)t;
    } else if (o.at == 2) {
      r.at = 3;
    }
    return r;
  };
  auto moved = [&](const Org& o, i64 by) -> Org { return !o.h ? Org{} : o.at == 1 ? thisAt(o.off + by) : by ? Org{mix(o.h, (u64)by * 4 + 3), 0, 0, 0} : o; };

  struct St {
    std::array<Org, 16> r;
    std::array<std::pair<i64, Org>, 6> s;  // [ebp + x]
    bool frame = false;
  };
  std::vector<std::optional<St>> at(f.blocks.size());
  at[0].emplace();
  const bool onStack = cls >= 0 && c->stackThis(f.va);
  if (!onStack) at[0]->r[RCX] = thisAt(0);
  auto from = [&](St& s, const Operand& o) -> Org {
    if (!o.isMem() || o.seg != SegNone) return {};
    if (o.absMem()) return {mix(kGlobal, (u64)o.imm), 0, 0, 0};
    if (o.index || o.base.cls != RC::Gpr) return {};
    if (o.base.idx == RBP && s.frame) {
      for (auto& [k, v] : s.s)
        if (v.h && k == o.disp) return v;
      return o.disp >= 8 ? Org{mix(mix(kArg, f.va), (u64)o.disp), 0, 0, 0} : Org{};
    }
    return load(s.r[o.base.idx & 15], o.disp);
  };
  const RegSet vol = x64 ? 0x0F07 : 0x07;
  auto run = [&](size_t bi, St& s, bool record) {
    const Block& b = f.blocks[bi];
    for (u64 a = b.start; a < b.end && p.decode(a, in); a = in.next()) {
      const Operand &d = in.op[0], &o = in.op[1];
      const bool ind = indirect(b, in);
      if (in.flow == Flow::Call || ind) {
        Org res;
        if (const u64 t = in.target()) {
          const Function* g = p.functionAt(t);
          for (int i = 0; g && g->thunk && g->thunkTarget && i < 6; i++) g = p.functionAt(g->thunkTarget);
          res.h = g && g->thunkImport >= 0 ? mix(kImport, (u64)g->thunkImport) : mix(kResult, g ? g->va : t);
        } else {
          const auto im = imports.find(in.va);
          const i32 k = im != imports.end() ? im->second : d.absMem() ? p.importIndex((u64)d.imm) : -1;
          Org to = d.isReg() ? s.r[d.reg.idx & 15] : from(s, d);
          if (x64 && classifyHelper(p, 0, k, in) == Helper::GuardDispatch) to = s.r[RAX];
          else if (k >= 0) to = {}, res.h = mix(kImport, (u64)k);
          if (to.h) {
            res.h = mix(kVirtual, to.h);
            if (record) {
              VCall v;
              v.at = in.va, v.key = to.h;
              if (to.at == 3 && cls >= 0 && to.off >= 0 && !(to.off % ps)) v.cls = cls, v.table = to.table, v.slot = (i32)(to.off / ps);
              out.push_back(v);
            }
          }
        }
        for (int r = 0; r < 16; r++)
          if (vol >> r & 1) s.r[(size_t)r] = {};
        s.r[RAX] = res;
        continue;
      }
      Org val;
      const bool toReg = d.isReg() && d.reg.cls == RC::Gpr && d.size == ps;
      if (in.mn == I_mov && toReg) val = o.isReg() && o.reg.cls == RC::Gpr ? s.r[o.reg.idx & 15] : from(s, o);
      else if (in.mn == I_lea && toReg && o.base.cls == RC::Gpr && !o.index) val = moved(s.r[o.base.idx & 15], o.disp);
      else if (in.mn == I_add && toReg && o.isImm()) val = moved(s.r[d.reg.idx & 15], o.imm);
      else if (in.mn == I_mov && d.isMem() && d.base.cls == RC::Gpr && d.base.idx == RBP && !d.index && s.frame) {
        const Org v = o.isReg() && o.reg.cls == RC::Gpr && o.size == ps ? s.r[o.reg.idx & 15] : Org{};
        size_t k = 0;
        while (k < s.s.size() && !(s.s[k].second.h && s.s[k].first == d.disp)) k++;
        if (k == s.s.size() && v.h)
          for (k = 0; k + 1 < s.s.size() && s.s[k].second.h;) k++;
        if (k < s.s.size()) s.s[k] = {d.disp, v};
      }
      const RegSet w = regEffects(in, x64).write;
      for (int r = 0; r < 16; r++)
        if (w >> r & 1) s.r[(size_t)r] = {};
      if (toReg && val.h) s.r[d.reg.idx & 15] = val;
      if (w >> RBP & 1) {
        s.frame = in.mn == I_mov && isReg(o, RSP), s.s = {};
        if (onStack && s.frame) s.s[0] = {8, thisAt(0)};
      }
    }
  };
  std::vector<u32> work{0};
  std::vector<u8> queued(f.blocks.size(), 0);
  for (size_t turns = 0; !work.empty() && turns < f.blocks.size() * 24 + 64; turns++) {
    const u32 bi = work.back();
    work.pop_back(), queued[bi] = 0;
    St s = *at[bi];
    run(bi, s, false);
    for (u32 t : f.blocks[bi].succ) {
      bool ch = false;
      if (!at[t]) {
        at[t] = s, ch = true;
      } else {
        St& q = *at[t];
        for (size_t r = 0; r < 16; r++)
          if (q.r[r].h && !(q.r[r] == s.r[r])) q.r[r] = {}, ch = true;
        for (auto& [k, v] : q.s) {
          if (!v.h) continue;
          bool same = false;
          for (auto& [k2, v2] : s.s) same |= k2 == k && v2 == v;
          if (!same) v = {}, ch = true;
        }
        if (q.frame && !s.frame) q.frame = false, ch = true;
      }
      if (ch && !queued[t]) queued[t] = 1, work.push_back(t);
    }
  }
  for (size_t b = 0; b < f.blocks.size(); b++)
    if (at[b]) {
      St s = *at[b];
      run(b, s, true);
    }
  std::sort(out.begin(), out.end(), [](auto& a, auto& b) { return a.at < b.at; });
  return out;
}

// ---- aynı sanal girişler ----

VGroups::VGroups(const Program& p, const ClassMap& c) {
  const size_t n = c.classes.size();
  first_.resize(n), count_.resize(n);
  std::vector<u32> up;
  for (size_t i = 0; i < n; i++)
    for (auto& t : c.classes[i].vtables) {
      first_[i].push_back((u32)up.size()), count_[i].push_back((u32)t.methods.size());
      for (size_t k = 0; k < t.methods.size(); k++) up.push_back((u32)up.size());
    }
  auto root = [&](u32 v) {
    while (up[v] != v) v = up[v] = up[up[v]];
    return v;
  };
  std::unordered_map<std::string, int> byName;
  for (size_t i = 0; i < n; i++) byName.emplace(c.classes[i].name, (int)i);
  for (size_t i = 0; i < n; i++)
    for (auto& b : c.classes[i].bases) {
      const auto it = byName.find(b.name);
      if (it == byName.end() || b.isVirtual) continue;
      const ClassInfo& q = c.classes[(size_t)it->second];
      for (size_t t = 0; t < q.vtables.size(); t++)
        for (size_t m = 0; m < c.classes[i].vtables.size(); m++) {
          if (c.classes[i].vtables[m].offset != (u32)b.offset + q.vtables[t].offset) continue;
          for (u32 k = 0; k < std::min(count_[i][m], count_[(size_t)it->second][t]); k++) up[root(first_[i][m] + k)] = root(first_[(size_t)it->second][t] + k);
          break;
        }
    }
  group_.assign(up.size(), -1);
  u32 at = 0;
  for (size_t i = 0; i < n; i++)
    for (auto& t : c.classes[i].vtables)
      for (u64 m : t.methods) {
        const u32 r = root(at);
        if (group_[r] < 0) group_[r] = (i32)funcs.size(), funcs.emplace_back();
        group_[at++] = group_[r];
        const int k = p.functionIndex(m);
        if (k < 0 || p.funcs[(size_t)k].noreturn || p.funcs[(size_t)k].thunkImport >= 0) continue;  // saf sanal giriş
        auto& v = funcs[(size_t)group_[r]];
        if (std::find(v.begin(), v.end(), (u32)k) == v.end()) v.push_back((u32)k);
      }
}

int VGroups::of(int cls, int table, int slot) const {
  if (cls < 0 || (size_t)cls >= first_.size() || table < 0 || (size_t)table >= first_[(size_t)cls].size() || slot < 0 || (u32)slot >= count_[(size_t)cls][(size_t)table]) return -1;
  return group_[first_[(size_t)cls][(size_t)table] + (u32)slot];
}

// ---- çağrılanın attığı bayt ----

namespace {
struct Site {
  u64 at = 0, key = 0;
  i32 guess = 0, most = 0, val = -1;
  u32 var = 0;  // aynı anahtarlı ilk çağrı
};
// Bloktaki yığın olayları: itilen baytlar, bilinen sayıda bayt atan çağrı ya da "add esp", bilinmeyen çağrı
struct Item {
  i32 push = 0, take = 0, site = -1;
};
struct Eq {  // toplam(katsayı * değişken) = sum
  std::vector<std::pair<u32, i32>> t;
  i32 sum = 0;
  bool dead = false;
};
struct Balance {
  std::vector<Site> sites;
  std::vector<Eq> eqs;
  std::vector<Eq> most;  // toplam(katsayı * değişken) <= sum: [esp+x] okuması parametrelerin ötesine geçemez
  std::vector<std::vector<Item>> runs;  // blok başına
};

Balance collect(const Program& p, const Function& f, size_t fi, const std::vector<VCall>& calls, const std::function<i32(size_t, const Insn&)>& known) {
  Balance r;
  std::unordered_map<u64, u32> ix;
  auto isSp = [](const Operand& o) { return isReg(o, RSP); };
  Insn in, nx;
  // İlk tahmin: ardında çağıranın temizliği görünüyor mu?
  auto guess = [&](const Block& b, u64 next, i32 run) {
    i32 need = run;
    for (u64 q = next; q < b.end && p.decode(q, nx); q = nx.next()) {
      if (nx.mn == I_push) need += 4;
      else if (nx.mn == I_add && isSp(nx.op[0]) && nx.op[1].isImm()) return nx.op[1].imm >= need ? 0 : run;
      else if (nx.mn == I_pop) return nx.op[0].isGpr() && nx.op[0].reg.idx == RCX ? 0 : run;
      else if (nx.flow == Flow::Call) {
        if (const i32 k = known(fi, nx); k > 0) need -= k;
      } else if (nx.flow != Flow::Next) {
        break;
      }
    }
    return run;
  };
  struct St {
    i32 sp = 0, bp = 0, pend = 0;  // pend: girişten beri itilen ve henüz atılmamış argüman baytı (üst sınır)
    bool spOk = true, bpOk = false;
    RegSet entry = gprBit(RBX) | gprBit(RSI) | gprBit(RDI) | gprBit(RBP);
    std::array<std::pair<i32, u32>, 8> saved{};  // saklanan yazmacın yeri ve o ana kadarki bilinmeyen sayısı
    RegSet has = 0;
    std::optional<i32> eax;
    std::vector<u32> seen;
    u32 bpSeen = 0;
    i32 room = 0;  // girişte yerel değişkenlere ayrılan bayt
  };
  const size_t n = f.blocks.size();
  std::vector<std::optional<St>> at(n);
  at[0].emplace();
  std::vector<u32> work{0};
  auto equation = [&](const std::vector<u32>& plus, size_t from, const std::vector<u32>& minus, i32 sum) {
    std::map<u32, i32> t;
    for (size_t i = from; i < plus.size(); i++) t[plus[i]]++;
    for (u32 v : minus) t[v]--;
    Eq e;
    for (auto& [v, k] : t)
      if (k) e.t.push_back({v, k});
    e.sum = sum;
    if (!e.t.empty()) r.eqs.push_back(std::move(e));
  };
  std::optional<i32> args;  // "ret N"
  while (!work.empty()) {
    const u32 bi = work.back();
    work.pop_back();
    St s = *at[bi];
    const Block& b = f.blocks[bi];
    // Sondaki "pop edi / pop esi / ret": saklanan yazmaçlar konduğu yerden alınır
    u64 epilog = 0;
    {
      u64 last = 0;
      bool ends = false;
      for (u64 a = b.start; a < b.end && p.decode(a, in); a = in.next()) {
        if (in.mn == I_push || in.flow == Flow::Call) last = in.next();
        ends = in.flow == Flow::Ret || (in.flow == Flow::Jump && b.succ.empty());
      }
      if (ends) epilog = last ? last : b.start;
    }
    i32 run = 0;
    std::vector<Item> items;
    bool leaving = false;  // saklanan yazmaçlar geri alınıyor: bundan sonra atılan yer argüman değil, yerel değişkenlerdir
    for (u64 a = b.start; a < b.end && p.decode(a, in); a = in.next()) {
      const Operand &d = in.op[0], &o = in.op[1];
      if (in.flow == Flow::Ret || (in.flow == Flow::Jump && b.succ.empty())) {
        if (s.spOk) equation(s.seen, 0, {}, -s.sp);
        if (in.flow == Flow::Ret) args = std::max(args.value_or(0), in.nops ? (i32)in.op[0].imm : 0);
        break;
      }
      if (in.flow == Flow::Call) {
        const i32 k = known(fi, in);
        if (k == kPopsNoArgs) {
          s.eax.reset();
          continue;
        }
        if (k == kPopsAlloca) {
          if (s.eax) s.sp -= (*s.eax + 3) & ~3;
          else s.spOk = false;
        } else if (k == kPopsSehProlog) {  // ebp yeni çerçeveyi gösterir
          s.bp = s.sp + run - 4, s.bpOk = s.spOk, s.bpSeen = (u32)s.seen.size();
          s.sp = -0x100000, s.pend = 0, s.has = 0;
        } else if (k == kPopsEhProlog) {
          s.bp = s.sp - 4, s.bpOk = s.spOk, s.bpSeen = (u32)s.seen.size(), s.sp -= 16;
        } else if (k == kPopsSehEpilog) {
          s.sp = s.bp + 4, s.spOk = s.bpOk, s.bpOk = false, s.seen.resize(std::min<size_t>(s.bpSeen, s.seen.size()));
        } else if (k >= 0) {
          s.sp += k, s.pend = std::max(0, s.pend - k);
          if (k) items.push_back({0, k, -1});
        } else if (s.pend) {
          auto [it, fresh] = ix.try_emplace(in.va, (u32)r.sites.size());
          if (fresh) {
            Site q;
            q.at = in.va, q.most = s.pend, q.var = it->second;
            const auto v = std::lower_bound(calls.begin(), calls.end(), in.va, [](const VCall& x, u64 y) { return x.at < y; });
            if (v != calls.end() && v->at == in.va) q.key = v->key;
            else if (in.target()) q.key = mix(kDirect, in.target());
            else if (d.absMem()) q.key = p.importIndex((u64)d.imm) >= 0 ? mix(kImport, (u64)p.importIndex((u64)d.imm)) : mix(kGlobal, (u64)d.imm);
            q.guess = std::min(guess(b, in.next(), run), q.most);
            r.sites.push_back(q);
          }
          s.seen.push_back(it->second);
          items.push_back({0, 0, (i32)it->second});
        }
        run = 0, s.eax.reset();
        continue;
      }
      if (s.spOk && !s.seen.empty() && r.most.size() < 256)
        for (int g = 0; g < in.nops; g++) {
          const Operand& m = in.op[g];
          if (!m.isMem() || in.mn == I_lea || m.base.cls != RC::Gpr || m.base.idx != RSP || m.index || m.size <= 0 || m.size > 8) continue;
          Eq e;
          for (u32 v : s.seen) {
            const auto q = std::find_if(e.t.begin(), e.t.end(), [&](auto& x) { return x.first == v; });
            if (q == e.t.end()) e.t.push_back({v, 1});
            else q->second++;
          }
          e.sum = s.sp + (i32)m.disp + m.size;  // sonunda 4 + N'den çıkarılır
          r.most.push_back(std::move(e));
        }
      const RegSet w = regEffects(in, false).write;
      switch (in.mn) {
        case I_push: case I_pushf: {
          const i32 z = in.opsz == 2 ? 2 : 4;
          s.sp -= z;
          if (in.mn == I_push && d.isReg() && d.reg.cls == RC::Gpr && z == 4 && (s.entry >> d.reg.idx & 1)) {
            s.saved[d.reg.idx & 7] = {s.sp, (u32)s.seen.size()}, s.has |= gprBit(d.reg.idx);
          } else {
            s.pend += z, run += z, items.push_back({z, 0, -1});
          }
          break;
        }
        case I_pop: case I_popf: {
          const i32 z = in.opsz == 2 ? 2 : 4;
          const int g = in.mn == I_pop && d.isReg() && d.reg.cls == RC::Gpr ? d.reg.idx : -1;
          if (g >= 0 && z == 4 && (s.has >> g & 1) && epilog && a >= epilog && s.spOk) {
            const auto [pos, cnt] = s.saved[(size_t)g & 7];
            if (cnt <= s.seen.size()) equation(s.seen, cnt, {}, pos - s.sp);
            s.has &= ~gprBit(g), leaving = true;
          } else if (g < 0 || !(s.has >> g & 1)) {
            s.pend = std::max(0, s.pend - z);
            if (!leaving) items.push_back({0, z, -1});
          }
          s.sp += z, run = std::max(0, run - z);
          if (g == RBP) s.bpOk = false;
          if (g == RSP) s.spOk = false;
          break;
        }
        case I_pusha: s.sp -= 32; break;
        case I_popa: s.sp += 32, s.bpOk = false; break;
        case I_leave: s.sp = s.bp + 4, s.spOk = s.bpOk, s.bpOk = false, s.seen.resize(std::min<size_t>(s.bpSeen, s.seen.size())); break;
        case I_enter: s.spOk = s.bpOk = false; break;
        default:
          if (isSp(d) && (d.acc & AccW)) {
            const bool room = in.mn == I_sub && o.isImm() && o.imm > 0 && o.imm <= 32 && (bi || run);  // "sub esp, 8 / fstp [esp]": ondalık argümana yer
            if (!room) run = 0;
            if ((in.mn == I_add || in.mn == I_sub) && o.isImm()) {
              const i32 by = (i32)(in.mn == I_add ? o.imm : -o.imm);
              s.sp += by, s.pend = std::max(0, s.pend - by);
              if (room) run -= by;
              if (room) items.push_back({-by, 0, -1});
              else if (by < 0) s.room -= by;
              else if (const i32 drop = epilog && a >= epilog ? by - s.room : by; drop > 0 && !leaving) items.push_back({0, drop, -1});
            } else if (in.mn == I_mov && isReg(o, RBP)) {
              s.sp = s.bp, s.spOk = s.bpOk, s.pend = 0, s.seen.resize(std::min<size_t>(s.bpSeen, s.seen.size()));
            } else if (in.mn == I_lea && o.base.cls == RC::Gpr && !o.index && (o.base.idx == RBP || o.base.idx == RSP)) {
              if (o.base.idx == RBP) s.spOk = s.bpOk, s.sp = s.bp, s.pend = 0, s.seen.resize(std::min<size_t>(s.bpSeen, s.seen.size()));
              s.sp += (i32)o.disp;
            } else {
              s.spOk = false;
            }
          } else if (isReg(d, RBP) && (d.acc & AccW)) {
            s.bpSeen = (u32)s.seen.size();
            if (in.mn == I_mov && isSp(o)) s.bp = s.sp, s.bpOk = s.spOk;
            else if (in.mn == I_lea && o.base.cls == RC::Gpr && o.base.idx == RSP && !o.index) s.bp = s.sp + (i32)o.disp, s.bpOk = s.spOk;
            else s.bpOk = false;
          }
      }
      if (w >> RAX & 1) s.eax = in.mn == I_mov && isReg(d, RAX) && o.isImm() ? std::optional<i32>((i32)o.imm) : std::nullopt;
      s.entry &= ~w;
    }
    if (!items.empty()) r.runs.push_back(std::move(items));
    for (u32 t : b.succ) {
      if (!at[t]) {
        at[t] = s, work.push_back(t);
      } else if (at[t]->spOk && s.spOk) {
        const St& q = *at[t];
        size_t same = 0;
        while (same < q.seen.size() && same < s.seen.size() && q.seen[same] == s.seen[same]) same++;
        equation(s.seen, same, std::vector<u32>(q.seen.begin() + (ptrdiff_t)same, q.seen.end()), q.sp - s.sp);
      }
    }
  }
  // Aynı yoldan ulaşılan çağrılar tek değişkendir
  std::unordered_map<u64, u32> first;
  for (u32 i = 0; i < r.sites.size(); i++)
    if (r.sites[i].key) {
      const u32 v = r.sites[i].var = first.try_emplace(r.sites[i].key, i).first->second;
      r.sites[v].most = std::min(r.sites[v].most, r.sites[i].most);
    }
  if (args.value_or(0) > 0)
    for (Eq& e : r.most) e.sum = 4 + *args - e.sum;
  else r.most.clear();
  for (auto* list : {&r.eqs, &r.most})
  for (Eq& e : *list) {
    std::map<u32, i32> t;
    for (auto& [v, k] : e.t) t[r.sites[v].var] += k;
    e.t.clear();
    for (auto& [v, k] : t)
      if (k) e.t.push_back({v, k});
    e.dead = e.t.empty();
  }
  return r;
}

// Tek çözümü olan denklemleri işler; yeni bir değer bulunduysa true
bool propagate(Balance& q) {
  bool any = false;
  for (bool ch = true; ch;) {
    ch = false;
    for (Eq& e : q.most) {
      if (e.dead) continue;
      i32 left = e.sum;
      for (auto& [v, k] : e.t)
        if (q.sites[v].val > 0) left -= k * q.sites[v].val;
      if (left < 0) {
        e.dead = true;
        continue;
      }
      for (auto& [v, k] : e.t) {
        Site& s = q.sites[v];
        if (s.val >= 0 || s.most <= (left / k & ~3)) continue;
        s.most = left / k & ~3, ch = true;
        if (!s.most) s.val = 0, any = true;
      }
    }
    for (Eq& e : q.eqs) {
      if (e.dead) continue;
      i32 sum = e.sum, lo = 0, hi = 0, open = 0;
      for (auto& [v, k] : e.t) {
        const Site& s = q.sites[v];
        if (s.val >= 0) sum -= k * s.val;
        else open++, (k > 0 ? hi : lo) += k * s.most;
      }
      if (!open || sum < lo || sum > hi) {
        e.dead = true;
        continue;
      }
      auto put = [&](u32 v, i32 x) { q.sites[v].val = x, ch = any = true; };
      if (open == 1) {
        e.dead = true;
        for (auto& [v, k] : e.t)
          if (q.sites[v].val < 0 && sum % k == 0 && !(sum / k & 3)) put(v, sum / k);
      } else if (sum == lo || sum == hi) {
        e.dead = true;
        for (auto& [v, k] : e.t)
          if (q.sites[v].val < 0) put(v, (k > 0) == (sum == hi) ? q.sites[v].most : 0);
      }
    }
  }
  return any;
}
}  // namespace

std::unordered_map<u64, i32> solvePops(const Program& p, const std::vector<std::vector<VCall>>& calls, const std::function<i32(size_t, const Insn&)>& known) {
  const size_t n = p.funcs.size();
  std::vector<Balance> all(n);
  parallelFor(n, [&](size_t i) {
    if (!p.funcs[i].blocks.empty()) all[i] = collect(p, p.funcs[i], i, calls[i], known);
  });
  // Bir fonksiyonda kesin çözülen metot, geçtiği her yerde bilinir
  std::unordered_map<u64, i32> learned;
  for (int round = 0; round < 12; round++) {
    parallelFor(n, [&](size_t i) {
      for (Site& s : all[i].sites)
        if (s.val < 0 && s.key)
          if (auto it = learned.find(s.key); it != learned.end() && it->second <= s.most) s.val = it->second;
      propagate(all[i]);
    });
    std::unordered_map<u64, std::map<i32, u32>> votes;
    for (auto& b : all)
      for (u32 i = 0; i < b.sites.size(); i++)
        if (b.sites[i].var == i && b.sites[i].key && b.sites[i].val >= 0) votes[b.sites[i].key][b.sites[i].val]++;
    const size_t before = learned.size();
    for (auto& [k, v] : votes) {
      if (learned.count(k)) continue;
      const auto best = std::max_element(v.begin(), v.end(), [](auto& a, auto& b) { return a.second < b.second; });
      u32 sum = 0;
      for (auto& [x, c] : v) sum += c;
      if (best->second * 3 >= sum * 2) learned[k] = best->first;
    }
    if (learned.size() == before) break;
  }
  // Kalanlarda tahminden başlanır, denge tutmuyorsa sondaki çağrılar düzeltilir
  std::unordered_map<u64, i32> out;
  std::vector<std::vector<std::pair<u64, i32>>> part(n);
  parallelFor(n, [&](size_t i) {
    Balance& b = all[i];
    if (b.sites.empty()) return;
    std::vector<i32> v(b.sites.size());
    for (size_t k = 0; k < v.size(); k++) v[k] = b.sites[k].val >= 0 ? b.sites[k].val : std::min(b.sites[k].guess, b.sites[k].most);
    // İç içe çağrı: "push a / push b / call f / push eax / call g": g'nin bilinen argümanları a ve b'yi de kapsıyorsa f onları atmaz
    for (auto& l : b.runs) {
      std::vector<i32> have(l.size(), 0);  // olaydan önce blokta itilmiş ve duran bayt (üst sınır)
      i32 h = 0;
      for (size_t k = 0; k < l.size(); k++) have[k] = h, h = std::max(0, h + l[k].push - l[k].take);
      i32 need = 0;
      for (size_t k = l.size(); k--;) {
        const Item& q = l[k];
        if (q.site < 0) {
          need = std::max(0, need - q.push) + q.take;
          continue;
        }
        const u32 x = b.sites[(size_t)q.site].var;
        if (b.sites[x].val < 0 && need && v[x] > have[k] - need) v[x] = std::max(0, have[k] - need) & ~3;
        need += v[x];
      }
    }
    for (int round = 0; round < 40; round++) {
      bool ch = false;
      for (const Eq& e : b.eqs) {
        i32 sum = e.sum;
        for (auto& [x, k] : e.t) sum -= k * v[x];
        for (size_t t = e.t.size(); sum && t--;) {
          const auto [x, k] = e.t[t];
          if (b.sites[x].val >= 0 || sum % k) continue;
          const i32 to = std::clamp(v[x] + sum / k, 0, b.sites[x].most) & ~3;
          if (to != v[x]) sum -= k * (to - v[x]), v[x] = to, ch = true;
        }
      }
      if (!ch) break;
    }
    for (const Site& s : b.sites) part[i].push_back({s.at, v[s.var]});
  });
  for (auto& l : part)
    for (auto& [at, k] : l) out[at] = k;
  return out;
}

}  // namespace nester
