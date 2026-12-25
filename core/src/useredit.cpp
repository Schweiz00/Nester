// Kullanıcının tip, imza ve yerel değişken düzenlemeleri: kalıcı anahtarlar, bildirimden imza, metinlerin çözülmesi.
#include "ir.h"

namespace nester {

void Overrides::resolve(bool x64, const UserTypes::Opaque& opaque) {
  const UserTypes none(x64);
  const UserTypes& u = types ? *types : none;
  auto one = [&](Typed& t) {
    std::string e;
    t.ok = !t.text.empty() && u.parseType(t.text, t.t, e, opaque);
  };
  for (auto& [k, t] : globals) one(t);
  for (auto& [k, l] : locals) one(l.type);
}

// Bildirimdeki tipler ve adlar, fonksiyonun bilinen yazmaçlarına ve yığın yerlerine oturtulur
Signature Signatures::fromProto(const ApiProto& a, bool x64, const Signature& now) {
  ApiProto p = a;
  const bool vcall = a.conv == 'x';  // açıkça __vectorcall
  const char conv = a.conv && !vcall ? a.conv : now.conv == 'x' || !now.conv ? 'c' : now.conv;
  p.conv = conv == 't' || conv == 'f' || conv == 'u' ? 's' : conv;
  // Yazmaca sığmayan sonuç çağıranın verdiği yere yazılır, dönen de o yerin adresidir. Yöntemde bu adres "this"ten sonra gelir;
  // __m128 de yöntemden böyle, serbest fonksiyondan ve __vectorcall'dan xmm0'da döner
  if (p.ret.code[0] == 'z') {
    const int rs = ApiParam::sizeOfCode(p.ret.code, x64);
    const bool vec = isVector(p.ret.code, p.ret.type), fits = rs == 1 || rs == 2 || rs == 4 || rs == 8;
    const bool method = !p.params.empty() && (conv == 't' || p.params[0].name == "this" || (vec && !a.conv && now.retSize && !now.retFloat));
    if (vec ? method && !vcall : fits ? method && now.params.size() > p.params.size() : true) {
      p.ret.code = vec ? "pz16" : "pz", p.ret.type += "*";
      p.params.insert(p.params.begin() + method, {p.ret.code, p.ret.type, "sonuc"});
    }
  }
  Signature g = forApi(p, x64);
  g.noreturn |= now.noreturn, g.user = true;
  for (ParamInfo& q : g.params) q.keeps = true;
  // Değeri xmm'de duracak olanlar: ondalıklar ve bildirimdeki __m128'ler (forApi bunları adresiyle vermiş olabilir)
  auto wide = [&](size_t i) { return isVector(p.params[i].code, p.params[i].type); };
  auto inXmm = [&](size_t i, i32 where) {
    ParamInfo& q = g.params[i];
    q.kind = ParamInfo::Xmm, q.where = where;
    if (wide(i)) q.size = 16, q.code = p.params[i].code, q.type = p.params[i].type;
  };
  auto seen = [&](size_t i) { return std::any_of(now.params.begin(), now.params.end(), [&](const ParamInfo& n) { return n.kind == ParamInfo::Xmm && n.where == (i32)i; }); };
  if (x64) {  // __vectorcall'da sırasına göre xmm0-xmm5; bildirimde yazmıyorsa fonksiyonun kendisine bakılır
    for (size_t i = 0; i < std::min<size_t>(g.params.size(), 6); i++)
      if (wide(i) ? vcall || seen(i) : vcall && g.params[i].isFloat) inXmm(i, (i32)i);
    return g;
  }
  g.inXmm = g.retFloat && (g.inXmm || now.inXmm || vcall);
  auto stack = [](ParamInfo& q, i32& off) { q.kind = ParamInfo::Stack, q.where = off, off += std::max(4, (q.size + 3) & ~3); };
  if (vcall) {
    int regs = 0, xmm = 0;
    i32 off = 4;
    for (size_t i = 0; i < g.params.size(); i++) {
      ParamInfo& q = g.params[i];
      if ((q.isFloat || wide(i)) && xmm < 6) inXmm(i, xmm++);
      else if (!q.isFloat && q.size <= 4 && regs < 2) q.kind = ParamInfo::Gpr, q.where = 1 + regs++;
      else stack(q, off);
    }
    g.conv = 'u', g.pops = (u32)(off - 4);
  } else if (conv == 't' || conv == 'f') {  // ilk bir / iki parametre ecx ve edx'te
    int regs = conv == 't' ? 1 : 2, used = 0;
    i32 off = 4;
    for (ParamInfo& q : g.params) {
      if (q.kind == ParamInfo::Xmm) continue;
      if (used < regs && q.size <= 4 && !q.isFloat) q.kind = ParamInfo::Gpr, q.where = 1 + used++;
      else stack(q, off);
    }
    g.conv = conv, g.pops = (u32)(off - 4);
  } else if (conv == 'u') {  // özel yazmaçlar: bilinen yerler korunur
    const size_t n = g.params.size(), m = now.params.size();
    // Önce sıraya bakılır; tutmuyorsa türe: ondalık ve vektör xmm'dekilere, ötekiler kalanlara
    auto fits = [&](size_t i, size_t j) { return now.params[j].kind == ParamInfo::Stack ? !wide(i) : (now.params[j].kind == ParamInfo::Xmm) == (g.params[i].isFloat || wide(i)); };
    std::vector<size_t> at(n, m), to(n, m);
    bool same = true;
    for (size_t i = 0; i < std::min(n, m); i++) at[i] = i, same &= fits(i, i);
    if (!same) {
      std::vector<bool> used(m);
      for (size_t i = 0; i < n; i++)
        for (size_t j = 0; j < m && to[i] == m; j++)
          if (!used[j] && fits(i, j)) to[i] = j, used[j] = true;
      if ((size_t)std::count(to.begin(), to.end(), m) == (n > m ? n - m : 0)) at = to;
    }
    i32 off = 4, xmm = 0;
    for (const ParamInfo& q : now.params)
      if (q.kind == ParamInfo::Stack) off = std::max(off, q.where + std::max(4, (q.size + 3) & ~3));
      else if (q.kind == ParamInfo::Xmm) xmm = std::max(xmm, q.where + 1);
    for (size_t i = 0; i < n; i++) {
      ParamInfo& q = g.params[i];
      if (at[i] == m && wide(i) && xmm < 8) inXmm(i, xmm++);
      else if (at[i] == m) stack(q, off);
      else if (const ParamInfo& w = now.params[at[i]]; w.kind == ParamInfo::Xmm && (q.isFloat || wide(i))) inXmm(i, w.where);
      else q.kind = w.kind, q.where = w.where, q.size = w.size;
    }
    g.conv = 'u', g.pops = now.pops;
  } else if (a.conv == 0 && now.conv == 's') {
    g.conv = 's';
  }
  return g;
}

void Signatures::setUser(std::unordered_map<u64, Signature> m) {
  std::lock_guard lk(userLock_);
  userKept_.push_back(std::make_unique<const std::unordered_map<u64, Signature>>(std::move(m)));
  user_ = userKept_.back()->empty() ? nullptr : userKept_.back().get();
}

namespace ir {

// Değişkenin düzenlemeler arasında değişmeyen adı: ilk yazıldığı komut, yazmacı ve boyu
void nameKeys(Func& f) {
  f.key.assign(f.vars.size(), "");
  std::vector<u64> first(f.vars.size(), ~0ull);
  for (auto& b : f.bl)
    for (Stmt* s : b.st)
      if (!s->dead)
        for (int d : {s->dst, s->dst2})
          if (d >= 0) first[(size_t)d] = std::min(first[(size_t)d], s->va ? s->va : b.va);
  for (size_t i = 0; i < f.paramVars.size(); i++) f.key[(size_t)f.paramVars[i]] = std::format("p{}", i);
  std::unordered_set<std::string> seen;
  for (size_t v = 0; v < f.vars.size(); v++) {
    const Var& x = f.vars[v];
    std::string k = f.key[v];
    if (k.empty() && first[v] != ~0ull) k = std::format("{:X}.{}{}", first[v] - f.I.base, x.reg >= 0 ? std::format("r{}.", x.reg) : "t", x.size);
    else if (k.empty() && x.kind == VK::Entry) k = x.reg >= 0 ? std::format("e{}", x.reg) : std::format("e{:X}", -x.slot);
    if (k.empty()) continue;
    while (!seen.insert(k).second) k += "'";
    f.key[v] = k;
  }
}
std::string regionKey(i64 off) { return off < 0 ? std::format("s-{:X}", -off) : std::format("s{:X}", off); }

const Overrides::Local* userLocal(const Func& f, int v) { return (size_t)v < f.key.size() && !f.key[(size_t)v].empty() ? f.ov->local(f.F.va, f.key[(size_t)v]) : nullptr; }
const Overrides::Local* userRegion(const Func& f, size_t k) { return f.ov->local(f.F.va, regionKey(f.frame[k].first)); }

}  // namespace ir
}  // namespace nester
