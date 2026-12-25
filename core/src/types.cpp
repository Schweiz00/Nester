// Tip çıkarımı. Her değişken, alan ve genel adres bir düğümdür; atamalar düğümleri birleştirir, işlemler oy verir
// (işaretli, işaretsiz, ondalık, işaretçi, karakter...). İşaretçilerin gösterdiği nesnelerde hangi uzaklıklara hangi
// boyda erişildiği toplanır; dizi mi yapı mı olduğuna buradan karar verilir.
#include <bit>
#include <charconv>
#include <numeric>

#include "backend.h"
#include "golang.h"

namespace nester::ir {

void flattenAddr(E e, i64 k, std::vector<std::pair<E, i64>>& terms, i64& c) {
  switch (e->op) {
    case Op::Const: c += k * signExt(e->val, e->size); return;
    case Op::Add: flattenAddr(e->k[0], k, terms, c), flattenAddr(e->k[1], k, terms, c); return;
    case Op::Sub: flattenAddr(e->k[0], k, terms, c), flattenAddr(e->k[1], -k, terms, c); return;
    case Op::Neg: flattenAddr(e->k[0], -k, terms, c); return;
    case Op::Mul:
      if (e->k[1]->isC()) return flattenAddr(e->k[0], k * signExt(e->k[1]->val, e->size), terms, c);
      break;
    case Op::Shl:
      if (e->k[1]->isC() && e->k[1]->val < 32) return flattenAddr(e->k[0], k << e->k[1]->val, terms, c);
      break;
    default: break;
  }
  for (auto& t : terms)
    if (sameExpr(t.first, e)) {
      t.second += k;
      return;
    }
  terms.push_back({e, k});
}

struct Types::Impl {
  Types& T;
  Func& f;
  const int ps;

  struct Api {
    std::string code, name;
    int prio;
  };
  std::vector<Api> apis;
  struct N {
    int up = -1;
    u8 size = 0;
    bool ptr = false;
    bool gd = false;  // GUID sabiti yazılan yer
    int num = 0;  // sayı olduğuna dair kanıt
    int sg = 0, us = 0, fl = 0, ch = 0, wc = 0, bo = 0, vs = 0, vd = 0, vi = 0, weak = 0, flw = 0;
    int obj = -1, api = -1, type = -1;
  };
  struct Fl {
    int size, node, uses;
  };
  struct Ix {
    i64 scale, off;
    int size, node, uses;
  };
  struct O {
    int up = -1;
    std::map<i64, std::vector<Fl>> f;
    std::vector<Ix> ix;
    std::set<i64> steps;
    std::map<i64, int> sub;  // nesnenin içini gösteren işaretçiler
    std::string api;         // bilinen yapı adı
    std::string elem, elemName;  // kullanıcının bildirdiği eleman ("int* p"): alanlara bölünmez
    int cls = -1;
    int vtCls = -1;          // sanal tablo nesnesi: sınıfı ve tablonun sırası
    int vtNo = 0;
    bool arr = false;  // metin / bayt tamponu
    int type = -1;
    bool busy = false;
  };
  std::vector<N> n;
  std::vector<O> o;
  std::vector<int> varNode, regObj, regNode;
  std::map<u64, int> globObj;
  std::vector<std::pair<int, int>> links;  // işaret bilgisi paylaşan düğümler
  std::vector<u8> ptrVar;                  // ilk turda işaretçi olduğu anlaşılan değişkenler
  int retNode = -1;
  std::vector<int> moreNode;  // ilkinden sonraki dönüş değerleri
  int pass = 0;

  Impl(Types& t) : T(t), f(t.f), ps(t.f.ps) {}

  // ---------------------------------------------------------------- düğümler
  int fresh(int size) {
    N x;
    x.up = (int)n.size(), x.size = (u8)size;
    n.push_back(x);
    return x.up;
  }
  int find(int a) {
    while (n[(size_t)a].up != a) a = n[(size_t)a].up = n[(size_t)n[(size_t)a].up].up;
    return a;
  }
  N& at(int a) { return n[(size_t)find(a)]; }
  int newObj() {
    O x;
    x.up = (int)o.size();
    o.push_back(std::move(x));
    return (int)o.size() - 1;
  }
  int ofind(int a) {
    while (o[(size_t)a].up != a) a = o[(size_t)a].up = o[(size_t)o[(size_t)a].up].up;
    return a;
  }
  O& oat(int a) { return o[(size_t)ofind(a)]; }
  int objOf(int node) {
    const int r = find(node);
    n[(size_t)r].ptr = true;
    if (n[(size_t)r].obj < 0) {
      int k = newObj();
      n[(size_t)r].obj = k;
    }
    return ofind(n[(size_t)r].obj);
  }
  int apiPrio(int a) const { return a < 0 ? -1 : apis[(size_t)a].prio; }

  void unify(int a, int b) {
    std::vector<std::pair<int, int>> nodes{{a, b}}, objs;
    while (!nodes.empty() || !objs.empty()) {
      if (!nodes.empty()) {
        auto [x, y] = nodes.back();
        nodes.pop_back();
        if (x < 0 || y < 0) continue;
        x = find(x), y = find(y);
        if (x == y || n[(size_t)x].size != n[(size_t)y].size) continue;
        N &p = n[(size_t)x], &q = n[(size_t)y];
        if ((p.fl && q.ptr && !q.fl) || (q.fl && p.ptr && !p.fl)) continue;
        // Farklı sınıfların nesneleri (taban işaretçisine atanan türemiş nesne) aynı tip sayılmaz
        if (p.obj >= 0 && q.obj >= 0) {
          const int c = oat(p.obj).cls, d = oat(q.obj).cls;
          if (c >= 0 && d >= 0 && c != d) continue;
        }
        q.up = x;
        p.ptr |= q.ptr, p.num += q.num, p.sg += q.sg, p.us += q.us, p.fl += q.fl, p.ch += q.ch, p.wc += q.wc, p.bo += q.bo, p.vs += q.vs, p.vd += q.vd, p.vi += q.vi, p.gd |= q.gd, p.weak += q.weak, p.flw += q.flw;
        if (apiPrio(q.api) > apiPrio(p.api)) p.api = q.api;
        if (q.obj >= 0) {
          if (p.obj < 0) p.obj = q.obj;
          else objs.push_back({p.obj, q.obj});
        }
        continue;
      }
      auto [x, y] = objs.back();
      objs.pop_back();
      x = ofind(x), y = ofind(y);
      if (x == y) continue;
      O q = std::move(o[(size_t)y]);
      o[(size_t)y] = O{};
      o[(size_t)y].up = x;
      O& p = o[(size_t)x];
      for (auto& [off, v] : q.f)
        for (Fl& g : v) {
          auto& w = p.f[off];
          bool hit = false;
          for (Fl& h : w)
            if (h.size == g.size) nodes.push_back({h.node, g.node}), h.uses += g.uses, hit = true;
          if (!hit) w.push_back(g);
        }
      for (Ix& g : q.ix) {
        bool hit = false;
        for (Ix& h : p.ix)
          if (h.scale == g.scale && h.off == g.off && h.size == g.size) nodes.push_back({h.node, g.node}), h.uses += g.uses, hit = true;
        if (!hit) p.ix.push_back(g);
      }
      p.steps.insert(q.steps.begin(), q.steps.end());
      for (auto& [off, s] : q.sub) {
        auto [it, fr] = p.sub.try_emplace(off, s);
        if (!fr) objs.push_back({it->second, s});
      }
      if (p.api.empty()) p.api = q.api;
      if (p.elem.empty()) p.elem = q.elem, p.elemName = q.elemName;
      if (p.cls < 0) p.cls = q.cls;
      if (p.vtCls < 0) p.vtCls = q.vtCls, p.vtNo = q.vtNo;
      p.arr |= q.arr;
    }
  }
  int field(int obj, i64 off, int size) {
    O& x = oat(obj);
    for (Fl& g : x.f[off])
      if (g.size == size) return g.uses++, g.node;
    int k = fresh(size);
    x.f[off].push_back({size, k, 1});
    return k;
  }
  int indexed(int obj, i64 scale, i64 off, int size) {
    O& x = oat(obj);
    for (Ix& g : x.ix)
      if (g.scale == scale && g.off == off && g.size == size) return g.uses++, g.node;
    // Aynı katta, elemanın aynı yerine düşen erişim aynı tiptedir (a[i], a[i + 1])
    int k = -1;
    for (Ix& g : x.ix)
      if (g.scale == scale && g.size == size && (g.off - off) % scale == 0) k = g.node;
    if (k < 0) k = fresh(size);
    x.ix.push_back({scale, off, size, k, 1});
    return k;
  }
  // Nesnenin off uzaklığını gösteren işaretçi
  int inside(int obj, i64 off) {
    int r = fresh(ps);
    n[(size_t)r].ptr = true;
    obj = ofind(obj);
    if (off == 0) {
      n[(size_t)r].obj = obj;
      return r;
    }
    auto it = o[(size_t)obj].sub.find(off);
    int s;
    if (it == o[(size_t)obj].sub.end()) {
      s = newObj();
      o[(size_t)obj].sub[off] = s;
    } else {
      s = it->second;
    }
    n[(size_t)r].obj = s;
    return r;
  }
  int vote(int a, int N::*m, int k = 1) {
    if (a >= 0) at(a).*m += k;
    return a;
  }
  void link(int a, int b) {
    if (a >= 0 && b >= 0) links.push_back({a, b});
  }
  void numeric(int a) {
    if (a >= 0) at(a).num++;
  }

  // ---------------------------------------------------------------- API tipleri
  static std::string structOf(const std::string& ty) {  // "LPSTARTUPINFOA" -> "STARTUPINFOA", "const sockaddr*" -> "sockaddr"
    std::string s = ty;
    if (s.rfind("const ", 0) == 0) s = s.substr(6);
    if (s.rfind("struct ", 0) == 0) s = s.substr(7);
    if (!s.empty() && s.back() == '*') {
      while (!s.empty() && (s.back() == '*' || s.back() == ' ')) s.pop_back();
      return s;
    }
    if (s.rfind("LPC", 0) == 0 && s.size() > 4) return s.substr(3);
    if (s.rfind("LP", 0) == 0) return s.substr(2);
    if (s.rfind("PC", 0) == 0 && s.size() > 3 && isupper((unsigned char)s[2])) return s.substr(2);
    if (s.rfind("P", 0) == 0) return s.substr(1);
    return s;
  }
  // sure: ipucu değil, bildirimin kendisi
  void apply(int a, const std::string& code, const std::string& name, bool sure = false) {
    if (a < 0 || code.empty()) return;
    const int size = ApiParam::sizeOfCode(code, f.x64);
    if (at(a).size != size) return;
    if (code[0] == 'z' && name.starts_with("__m")) {
      vote(a, name.ends_with('d') ? &N::vd : name.ends_with('i') ? &N::vi : &N::vs, 2);
      return;
    }
    int prio = 2;

    switch (code[0]) {
      case 'p': {
        at(a).ptr = true;
        const std::string in = code.substr(1);
        if (in == "v") {
          prio = 0;
        } else if (in == "f") {
          prio = 4;
        } else if (in[0] == 'z' && !(in == "z16" && name.find("__m128") != name.npos)) {
          const ApiStruct* sd = findStruct(name);
          const std::string st = sd ? structName(name) : structOf(name);
          if (!sd && (name.find("PROC") != name.npos || name.find("proc") != name.npos || name.find("CALLBACK") != name.npos || name.find("ROUTINE") != name.npos || name.find("Function") != name.npos ||
              name.find("_FILTER") != name.npos || name.find("HANDLER") != name.npos)) {
            prio = 4;
          } else {
            int ob = objOf(a);
            const int k = f.C ? f.C->byName(st) : -1;
            if (k >= 0) {
              if (o[(size_t)ob].cls < 0) o[(size_t)ob].cls = k;
              prio = 0;
            } else {
              if (std::string& to = o[(size_t)ob].api; to.empty() || (to == "LIST_ENTRY" && st.starts_with("LDR_DATA_TABLE_ENTRY"))) to = st;
              prio = 3;
            }
          }
        } else {
          int ob = objOf(a);
          if (in[0] == 'p') oat(ob).steps.insert(ps);  // char** argv: işaretçi dizisi
          if (in == "c1" || in == "w2" || in == "u1" || in == "i1") oat(ob).arr = true;
          const int isz = ApiParam::sizeOfCode(in, f.x64);
          if (isz) {
            int q = field(ob, 0, isz);
            std::string inner = name;
            if (!inner.empty() && inner.back() == '*') {
              inner.pop_back();
              while (!inner.empty() && inner.back() == ' ') inner.pop_back();
              if (inner.rfind("const ", 0) == 0) inner = inner.substr(6);
            } else {
              inner = structOf(name);
            }
            apply(q, in, inner, sure);
            if (sure && in != "pv" && in != "pf") oat(ob).elem = in, oat(ob).elemName = inner;
          }
          prio = 1;
        }
        break;
      }
      case 'h': at(a).ptr = true, prio = 5; break;
      case 'i': vote(a, &N::sg, 2); break;
      case 'b': vote(a, size == 1 ? &N::bo : &N::sg, 2), prio = 3; break;
      case 'u': vote(a, &N::us, 2); break;
      case 'c': vote(a, &N::ch, 4); break;
      case 'w': vote(a, &N::wc, 4); break;
      case 'f': vote(a, &N::fl, 2); break;
      default: break;
    }
    static const std::unordered_set<std::string> plain = {"int", "unsigned int", "unsigned", "char", "short", "long", "void*", "wchar_t", "double", "float", "__int64", "unsigned __int64", "INT", "CHAR", "WCHAR", "VOID"};
    if (plain.count(name)) prio = std::min(prio, 1);
    N& x = at(a);
    if (prio > apiPrio(x.api)) x.api = (int)apis.size(), apis.push_back({code, name, prio});
  }

  // ---------------------------------------------------------------- adresler
  // Stack düğümü + c: düğüm nesnesini taşıyorsa o, yoksa adresin düştüğü bölge ("buf - 4 + i * 4" için düğümün kendisi)
  int regionOf(E s, i64 c) const {
    int k = s->hi ? regionAt((i64)s->val + (i64)s->hi) : -1;
    if (k < 0) k = regionAt((i64)s->val + c);
    return k < 0 ? regionAt((i64)s->val) : k;
  }
  int regionAt(i64 off) const {
    for (size_t i = 0; i < f.frame.size(); i++)
      if (off >= f.frame[i].first && off < f.frame[i].second) return (int)i;
    return -1;
  }
  // Tabanın hangi terim olduğunu seçer (terimler önceden gezilmiş; nd: düğümleri)
  int pickBase(const std::vector<std::pair<E, i64>>& t, const std::vector<int>& nd) {
    int best = -1, score = -1000;
    for (size_t i = 0; i < t.size(); i++) {
      if (t[i].second != 1 || t[i].first->size != ps) continue;
      E e = t[i].first;
      int s = 0;
      switch (e->op) {
        case Op::Stack: s = 1000; break;
        case Op::Var: s = f.vars[(size_t)e->var].kind == VK::Param ? 12 : 10; break;
        case Op::Load: s = 11; break;
        case Op::Call: s = 12; break;
        case Op::Select: s = 5; break;
        case Op::ZExt: case Op::SExt: s = -50; break;
        default: s = -10;
      }
      if (nd[i] >= 0) {
        const N& x = at(nd[i]);
        if (x.ptr) s += 40;
        if (x.num && !x.ptr) s -= std::min(25, 10 + x.num);
      }
      if (e->is(Op::Var) && pass > 0 && ptrVar[(size_t)e->var]) s += 30;
      if (s > score) score = s, best = (int)i;
    }
    return best;
  }
  struct Ref {
    int obj = -1;
    i64 off = 0;
    std::vector<std::pair<E, i64>> idx;
  };
  // deref: adres kesin bellek erişimi; değilse yalnız tabanı işaretçi olduğu bilinen toplamlar çözülür
  bool refer(E a, bool deref, Ref& r) {
    std::vector<std::pair<E, i64>> tm;
    i64 c = 0;
    flattenAddr(a, 1, tm, c);
    if (ps == 4) c = (i32)c;
    std::vector<int> nd;
    for (auto& x : tm) nd.push_back(visit(x.first));
    const bool onStack = std::any_of(tm.begin(), tm.end(), [](auto& x) { return x.first->is(Op::Stack); });
    const bool glob = !onStack && f.I.contains(ps == 4 ? (u32)c : (u64)c) && (u64)c >= f.I.base + 0x1000;
    int b = -1;
    if (!glob) b = pickBase(tm, nd);
    if (!glob && b < 0) {
      for (int x : nd) numeric(x);
      return false;
    }
    if (!glob && !deref && !tm[(size_t)b].first->is(Op::Stack)) {
      const int q = nd[(size_t)b];
      if (q < 0 || !(at(q).ptr || (tm[(size_t)b].first->is(Op::Var) && pass > 0 && ptrVar[(size_t)tm[(size_t)b].first->var]))) return false;
    }
    for (size_t i = 0; i < tm.size(); i++)
      if ((int)i != b) numeric(nd[i]), r.idx.push_back(tm[i]);
    if (glob) {
      const u64 va = ps == 4 ? (u32)c : (u64)c;
      u64 base = va;
      f.ov->globalAt(va, &base);  // kullanıcının tip verdiği nesnenin içi
      auto [it, fr] = globObj.try_emplace(base, -1);
      if (fr) it->second = newObj();
      r.obj = it->second, r.off = (i64)(va - base);
      return true;
    }
    E base = tm[(size_t)b].first;
    if (base->is(Op::Stack)) {
      const i64 off = (i64)base->val + c;
      const int k = regionOf(base, c);
      if (k < 0) return false;
      r.obj = regObj[(size_t)k], r.off = off - f.frame[(size_t)k].first;
      return true;
    }
    int q = nd[(size_t)b];
    if (q < 0) q = fresh(ps);
    r.obj = objOf(q), r.off = c;
    return true;
  }
  // Sanal taban sınıf: nesnenin içindeki uzaklık tablosundan okunan sayı nesneye eklenir ("this + this->tablo[1]")
  bool virtualBase(E whole, const Ref& r) {
    if (r.idx.size() != 1 || r.idx[0].second != 1) return false;
    E x = r.idx[0].first;
    while (x->is(Op::SExt)) x = x->k[0];
    if (!x->is(Op::Load) || x->size != 4) return false;
    std::vector<std::pair<E, i64>> tm, in;
    i64 c = 0;
    flattenAddr(x->k[0], 1, tm, c);
    if (tm.size() != 1 || tm[0].second != 1 || c <= 0 || c > 0x40 || (c & 3) || !tm[0].first->is(Op::Load) || tm[0].first->size != ps) return false;
    flattenAddr(tm[0].first->k[0], 1, in, c = 0);
    std::vector<std::pair<E, i64>> all;
    flattenAddr(whole, 1, all, c = 0);
    return in.size() == 1 && in[0].second == 1 && std::any_of(all.begin(), all.end(), [&](auto& q) { return q.second == 1 && sameExpr(q.first, in[0].first); });
  }
  std::unordered_map<int, int> baseObj;
  int access(E addr, int size) {
    Ref r;
    if (!refer(addr, true, r)) return fresh(size);
    if (r.idx.empty() && r.off == -ps && size == ps) {  // büyük blokların önündeki asıl ayırma adresi ya da dizi sayacı: nesnenin alanı değil
      const int q = fresh(size);
      return q;
    }
    if (r.idx.empty()) return field(r.obj, r.off, size);
    i64 s = 0;
    for (auto& x : r.idx) s = std::gcd(s, x.second);
    if (s < 0) s = -s;
    if (!s) return fresh(size);
    return indexed(r.obj, s, r.off, size);
  }

  // *(WORD*)p == 0x5A4D ("MZ"), *(DWORD*)p == 0x4550 ("PE"): p bir PE başlığını gösterir
  void magic(E x, u64 v) {
    while ((x->is(Op::Extract) && !x->aux) || x->is(Op::ZExt) || x->is(Op::SExt)) x = x->k[0];
    const char* to = v == 0x5A4D && x->size == 2 ? "IMAGE_DOS_HEADER" : v == 0x4550 && x->size == 4 ? (f.x64 ? "IMAGE_NT_HEADERS64" : "IMAGE_NT_HEADERS32") : nullptr;
    Ref r;
    if (!to || !x->is(Op::Load) || !refer(x->k[0], true, r) || !r.idx.empty() || r.off) return;
    O& ob = oat(r.obj);
    if (ob.api.empty() && ob.cls < 0) ob.api = to;
  }

  // ---------------------------------------------------------------- ifadeler
  int boolean() {
    int r = fresh(1);
    n[(size_t)r].bo = 1, n[(size_t)r].num = 1;
    return r;
  }
  int arith(int size, std::initializer_list<int> from) {
    int r = fresh(size);
    n[(size_t)r].num = 1;
    for (int x : from)
      if (x >= 0 && at(x).size == size) link(r, x);
    return r;
  }
  int constant(E e) {
    if (e->size != ps || !f.I.contains(e->val) || e->val < f.I.base + 0x1000) return -1;
    if (const StringItem* s = f.P.stringAt(e->val)) {
      int r = fresh(ps), ob = objOf(r);
      oat(ob).arr = true;
      vote(field(ob, 0, s->wide ? 2 : 1), s->wide ? &N::wc : &N::ch, 2);
      return r;
    }
    if (f.P.functionIndex(e->val) >= 0) {
      int r = fresh(ps);
      n[(size_t)r].ptr = true;
      n[(size_t)r].api = (int)apis.size();
      apis.push_back({"pf", "", 1});
      return r;
    }
    const Section* s = f.I.sectionAt(e->val);
    if (!s || (!f.x64 && s->exec() && !f.I.isRelocated(e->val) && !f.P.dataInCode(e->val))) return -1;
    auto [it, fr] = globObj.try_emplace(e->val, -1);
    if (fr) it->second = newObj();
    return inside(it->second, 0);
  }

  int visit(E e) {
    if (!e) return -1;
    const int z = e->size;
    switch (e->op) {
      case Op::Const: return constant(e);
      case Op::Var: return varNode[(size_t)e->var];
      case Op::Undef: return -1;
      case Op::Stack: {
        int k = regionOf(e, 0);
        if (k < 0) return -1;
        return inside(regObj[(size_t)k], (i64)e->val - f.frame[(size_t)k].first);
      }
      case Op::Load: return access(e->k[0], z);
      case Op::Neg: { int a = visit(e->k[0]); vote(a, &N::sg, 1), numeric(a); return arith(z, {a}); }
      case Op::Not: { int a = visit(e->k[0]); numeric(a); return arith(z, {a}); }
      case Op::LNot: visit(e->k[0]); return boolean();
      case Op::ZExt: { int a = visit(e->k[0]); if (a >= 0 && at(a).size >= 2) at(a).weak--; numeric(a); int r = fresh(z); n[(size_t)r].num = 1; return r; }
      case Op::SExt: { int a = visit(e->k[0]); vote(a, &N::sg, 2), numeric(a); int r = fresh(z); n[(size_t)r].num = 1, n[(size_t)r].sg = 1; return r; }
      case Op::Extract: {
        int a = visit(e->k[0]);
        if (e->aux == 0 && a >= 0 && e->k[0]->size <= 8) {
          if (e->k[0]->size != ps || !at(a).ptr) numeric(a);
          int r = fresh(z);
          link(r, a);
          return r;
        }
        return fresh(z);
      }
      case Op::Bswap: { int a = visit(e->k[0]); vote(a, &N::us, 1); int r = fresh(z); n[(size_t)r].us = 1; return r; }
      case Op::FNeg: case Op::FAbs: case Op::FSqrt: { vote(visit(e->k[0]), &N::fl); int r = fresh(z); n[(size_t)r].fl = 1; return r; }
      case Op::I2F: { int a = visit(e->k[0]); vote(a, &N::sg, 2), numeric(a); int r = fresh(z); n[(size_t)r].fl = 1; return r; }
      case Op::U2F: { int a = visit(e->k[0]); vote(a, &N::us, 2), numeric(a); int r = fresh(z); n[(size_t)r].fl = 1; return r; }
      case Op::F2I: { vote(visit(e->k[0]), &N::fl); int r = fresh(z); n[(size_t)r].sg = 1, n[(size_t)r].num = 1; return r; }
      case Op::F2F: { vote(visit(e->k[0]), &N::fl); int r = fresh(z); n[(size_t)r].fl = 1; return r; }
      case Op::Add: case Op::Sub: {
        if (z == ps) {
          Ref r;
          {  // "p - q - 8": iki işaretçinin farkı sayıdır
            std::vector<std::pair<E, i64>> tm;
            i64 c = 0;
            flattenAddr(e, 1, tm, c);
            for (auto& w : tm)
              if (w.second == -1 && isPointer(w.first, visit(w.first))) {
                for (auto& q : tm) visit(q.first);
                int q = fresh(z);
                n[(size_t)q].sg = 1, n[(size_t)q].num = 1;
                return q;
              }
          }
          if (e->is(Op::Sub)) {  // işaretçi farkı
            int a = visit(e->k[0]), b = visit(e->k[1]);
            const bool pa = isPointer(e->k[0], a), pb = isPointer(e->k[1], b);
            if (pa && pb) {
              int q = fresh(z);
              n[(size_t)q].sg = 1, n[(size_t)q].num = 1;
              return q;
            }
            if (!pa) return arith(z, {a, b});
          }
          if (refer(e, false, r)) {
            if (r.idx.empty()) return inside(r.obj, r.off);
            if (virtualBase(e, r)) {
              auto [it, fr] = baseObj.try_emplace(ofind(r.obj), -1);
              if (fr) it->second = newObj();
              return inside(it->second, 0);
            }
            i64 s = 0;
            for (auto& x : r.idx) s = std::gcd(s, x.second);
            s = s < 0 ? -s : s;
            const bool neg = std::any_of(r.idx.begin(), r.idx.end(), [](auto& x) { return x.second < 0; });
            if (s && r.off % s == 0) {
              if (!neg) oat(r.obj).steps.insert(s);
              return inside(r.obj, 0);
            }
            int q = fresh(z);
            n[(size_t)q].ptr = true;
            return q;
          }
          if (e->is(Op::Add)) {
            // refer terimleri zaten gezdi; yalnız işaret bağı kur
            auto id = [&](E x) { return x->is(Op::Var) ? varNode[(size_t)x->var] : -1; };
            return arith(z, {id(e->k[0]), id(e->k[1])});
          }
          return arith(z, {});
        }
        int a = visit(e->k[0]), b = visit(e->k[1]);
        numeric(a), numeric(b);
        return arith(z, {a, b});
      }
      case Op::And: case Op::Or: case Op::Xor: case Op::Mul: {
        int a = visit(e->k[0]), b = visit(e->k[1]);
        if (e->is(Op::Mul)) numeric(a), numeric(b);
        if (z >= 16) return fresh(z);
        return arith(z, {a, b});
      }
      case Op::MulHU: case Op::UDiv: case Op::UMod: {
        int a = visit(e->k[0]), b = visit(e->k[1]);
        vote(a, &N::us, 3), numeric(a), numeric(b);
        if (!e->k[1]->isC()) vote(b, &N::us, 3);
        int r = arith(z, {});
        n[(size_t)r].us = 1;
        return r;
      }
      case Op::MulHS: case Op::SDiv: case Op::SMod: {
        int a = visit(e->k[0]), b = visit(e->k[1]);
        vote(a, &N::sg, 3), vote(b, &N::sg, 3), numeric(a), numeric(b);
        int r = arith(z, {});
        n[(size_t)r].sg = 1;
        return r;
      }
      case Op::Shl: { int a = visit(e->k[0]); visit(e->k[1]); numeric(a); return arith(z, {a}); }
      case Op::Shr: { int a = visit(e->k[0]); visit(e->k[1]); vote(a, &N::us, 3), numeric(a); int r = arith(z, {}); n[(size_t)r].us = 1; return r; }
      case Op::Sar: { int a = visit(e->k[0]); visit(e->k[1]); vote(a, &N::sg, 3), numeric(a); int r = arith(z, {}); n[(size_t)r].sg = 1; return r; }
      case Op::Rol: case Op::Ror: { int a = visit(e->k[0]); visit(e->k[1]); vote(a, &N::us, 2), numeric(a); int r = arith(z, {}); n[(size_t)r].us = 1; return r; }
      case Op::Concat: { visit(e->k[0]); vote(visit(e->k[1]), &N::us, 1); int r = arith(z, {}); return r; }
      case Op::Eq: case Op::Ne: {
        if (e->k[1]->isC() && !f.exact) magic(e->k[0], e->k[1]->val);
        int a = visit(e->k[0]), b = visit(e->k[1]);
        if (a >= 0 && b >= 0) {
          if (at(a).ptr || at(b).ptr) unify(a, b);
          else link(a, b);
        }
        if (e->k[1]->isC() && a >= 0) {
          const u64 v = e->k[1]->val;
          if (e->k[0]->size == 1 && (v == '/' || v == '\\' || v == '.' || v == ' ' || v == '"' || v == ':' || v == '%' || v == '-' || (v >= 'A' && v <= 'z'))) vote(a, &N::ch);
          if (v && e->k[0]->size == ps && !f.I.contains(v)) numeric(a);
        }
        return boolean();
      }
      case Op::ULt: case Op::ULe: {
        int a = visit(e->k[0]), b = visit(e->k[1]);
        if (a >= 0 && b >= 0 && (at(a).ptr || at(b).ptr)) unify(a, b);
        else vote(a, &N::us, 3), vote(b, &N::us, 3);
        if (e->k[1]->isC() && !f.I.contains(e->k[1]->val)) numeric(a);
        return boolean();
      }
      case Op::SLt: case Op::SLe: {
        int a = visit(e->k[0]), b = visit(e->k[1]);
        vote(a, &N::sg, 3), vote(b, &N::sg, 3), numeric(a), numeric(b);
        return boolean();
      }
      case Op::FEq: case Op::FNe: case Op::FLt: case Op::FLe: vote(visit(e->k[0]), &N::fl), vote(visit(e->k[1]), &N::fl); return boolean();
      case Op::LAnd: case Op::LOr: visit(e->k[0]), visit(e->k[1]); return boolean();
      case Op::FAdd: case Op::FSub: case Op::FMul: case Op::FDiv: { vote(visit(e->k[0]), &N::fl), vote(visit(e->k[1]), &N::fl); int r = fresh(z); n[(size_t)r].fl = 1; return r; }
      case Op::Select: {
        visit(e->k[0]);
        int a = visit(e->k[1]), b = visit(e->k[2]);
        if (a >= 0 && b >= 0) unify(a, b);
        return a >= 0 ? a : b;
      }
      case Op::Insert: visit(e->k[0]), visit(e->k[1]); return fresh(z);
      case Op::Call: return call(e);
      case Op::Intrin: return intrin(e);
      case Op::Result: {
        const CallInfo& c = *e->call;
        const int r = fresh(z);
        if (e->aux >= c.sig.more.size()) return r;
        const ResultInfo& q = c.sig.more[e->aux];
        if (q.isFloat) n[(size_t)r].fl = 1;
        if (!q.code.empty()) apply(r, q.code, q.type);
        if (c.func && c.func == f.F.va && e->aux < moreNode.size()) unify(moreNode[e->aux], r);
        return r;
      }
      case Op::Tuple: {
        const int r = visit(e->k[0]);
        for (u32 i = 1; i < e->n; i++)
          if (const int a = visit(e->k[i]); i <= moreNode.size()) unify(moreNode[i - 1], a);
        return r;
      }
      default:
        for (u32 i = 0; i < e->n; i++) visit(e->k[i]);
        return fresh(z ? z : 1);
    }
  }
  bool isPointer(E e, int nd) { return nd >= 0 && (at(nd).ptr || (e->is(Op::Var) && pass > 0 && ptrVar[(size_t)e->var])); }

  int call(E e) {
    const CallInfo& c = *e->call;
    const u32 base = c.indirect;
    const bool self = c.func && c.func == f.F.va;
    if (base) {
      int q = visit(e->k[0]);
      if (q >= 0 && at(q).size == ps) {
        at(q).ptr = true;
        if (at(q).api < 0) at(q).api = (int)apis.size(), apis.push_back({"pf", "", 1});
      }
    }
    for (u32 i = base; i < e->n; i++) {
      int a = visit(e->k[i]);
      if (i - base < c.sig.params.size()) {
        const ParamInfo& p = c.sig.params[i - base];
        const bool en = findEnum(p.type) != nullptr;  // enum'un adı değişkene sıçramaz
        if (!p.code.empty()) apply(a, p.code, en ? "" : p.type);
        else if (p.isFloat) vote(a, &N::fl);
        if (p.array && a >= 0 && p.code.size() > 1 && p.code[0] == 'p')
          if (const int z = ApiParam::sizeOfCode(p.code.substr(1), f.x64); z > 0) oat(objOf(a)).steps.insert(z);
        if (self && i - base < f.paramVars.size() && a >= 0) unify(varNode[(size_t)f.paramVars[i - base]], a);
      }
    }
    if (!e->size) return -1;
    int r = fresh(e->size);
    if (self && retNode >= 0) unify(retNode, r);
    if (c.sig.retFloat) n[(size_t)r].fl = 1;
    if (!c.sig.retCode.empty()) apply(r, c.sig.retCode, c.sig.retType);
    else if (f.F.go && c.func && e->size == ps) {
      bool map = false;
      if (const int k = go::typeArg(f.P, c.func, map); k >= 0 && base + (u32)k < e->n && e->k[base + (u32)k]->isC())
        if (auto [code, type] = go::pointerTo(f.P, e->k[base + (u32)k]->val, map); !code.empty()) apply(r, code, type);
    }
    return r;
  }
  int intrin(E e) {
    const std::string_view nm = e->name;
    std::vector<int> a;
    for (u32 i = 0; i < e->n; i++) a.push_back(visit(e->k[i]));
    auto ptr = [&](size_t i, int size) {
      if (i < a.size() && a[i] >= 0 && at(a[i]).size == ps) {
        int ob = objOf(a[i]);
        if (size) return field(ob, 0, size);
      }
      return -1;
    };
    int r = fresh(e->size ? e->size : 1);
    if ((nm.starts_with("__readgs") || nm.starts_with("__readfs")) && e->n && e->k[0]->isC() && nm.starts_with("__readgs") == f.x64) {
      usesTeb = true;
      if (const ApiStruct* teb = findStruct("TEB")) sdkAccess(teb, (i64)e->k[0]->val, e->size, r, 0);  // yapı bilgisi yüklenmemiş olabilir
      if (e->size == ps && e->k[0]->val == (f.x64 ? 0x30u : 0x18u)) apply(r, "pz", "TEB*");
      return r;
    }
    if (nm.starts_with("_Interlocked") || nm.starts_with("_interlocked")) {
      int q = ptr(0, nm.starts_with("_interlockedbit") ? (nm.ends_with("64") ? 8 : 4) : e->size);
      vote(q, &N::sg, 1);
      if (!nm.starts_with("_interlockedbit")) unify(q, r);
      for (size_t i = 1; i < a.size(); i++) unify(q, a[i]);
      return r;
    }
    if (nm == "memcpy" || nm == "memset" || nm == "memcmp" || nm == "memmove") {
      ptr(0, 0);
      if (nm != "memset") ptr(1, 0);
      return r;
    }
    if (nm.starts_with("__stos")) return ptr(0, 0), r;
    if (nm == "__end") return a[0];
    if (nm == "__lit" || nm == "__wlit") {
      const int ob = objOf(r);
      oat(ob).arr = true;
      vote(field(ob, 0, nm[2] == 'w' ? 2 : 1), nm[2] == 'w' ? &N::wc : &N::ch, 2);
      return r;
    }
    if (nm == "strlen" || nm == "wcslen" || nm == "strcpy" || nm == "wcscpy" || nm == "strcmp" || nm == "wcscmp") {
      const bool w = nm[0] == 'w';
      for (int x : a)
        if (x >= 0 && at(x).size == ps) {
          const int ob = objOf(x);
          oat(ob).arr = true;
          vote(field(ob, 0, w ? 2 : 1), w ? &N::wc : &N::ch, 2);
        }
      (nm.ends_with("cmp") ? n[(size_t)r].sg : n[(size_t)r].us) = 1, n[(size_t)r].num = 1;
      return r;
    }
    if (nm.starts_with("__str_") || nm.starts_with("__wstr_")) {  // std::string
      const bool w = nm[2] == 'w';
      if (a[0] >= 0 && at(a[0]).size == ps) {
        O& x = oat(objOf(a[0]));
        if (x.api.empty()) x.api = w ? "std::wstring" : "std::string";
      }
      if (e->size == ps) {
        const int ob = objOf(r);
        oat(ob).arr = true;
        vote(field(ob, 0, w ? 2 : 1), w ? &N::wc : &N::ch, 2);
      }
      return r;
    }
    if (nm == "__scan_byte" || nm == "__scan_byte_back") {
      if (!a.empty() && a[0] >= 0) oat(objOf(a[0])).arr = true;
      return r;
    }
    if (nm.starts_with("_mm")) {
      const size_t us = nm.rfind('_');
      std::string_view suf = nm.substr(us + 1);
      n[(size_t)r].vs = suf == "ps" || suf == "ss", n[(size_t)r].vd = suf == "pd" || suf == "sd", n[(size_t)r].vi = !n[(size_t)r].vs && !n[(size_t)r].vd;
      if (e->size < 16) n[(size_t)r].num = 1;
      for (int x : a)
        if (x >= 0 && at(x).size >= 16) {
          const bool cvt = nm.find("cvt") != nm.npos;
          const bool ps_ = cvt ? nm.find("ps_") != nm.npos : suf == "ps", pd_ = cvt ? nm.find("pd_") != nm.npos : suf == "pd";
          vote(x, ps_ ? &N::vs : pd_ ? &N::vd : &N::vi);
        }
      return r;
    }
    if (e->size == 8 || e->size == 4) {
      static const std::unordered_set<std::string_view> fn = {"floorf", "ceilf", "truncf", "rintf", "fmaf", "__load80"};
      if (nm == "__dtoul") {
        vote(a[0], &N::fl);
        n[(size_t)r].us = 1, n[(size_t)r].num = 1;
        return r;
      }
      if (fn.count(nm) || mathIntrin(nm)) {
        for (size_t i = 0; i < a.size(); i++)
          if (nm != "__load80" && !(nm == "ldexp" && i == 1)) vote(a[i], &N::fl);
        n[(size_t)r].fl = 1;
        return r;
      }
      if (nm == "llrint" || nm == "llrintf") {
        if (!a.empty()) vote(a[0], &N::fl);
        n[(size_t)r].sg = 1;
        return r;
      }
      if (nm.starts_with("__read") && e->size == ps) return r;
      if (nm != "__va_start" && nm != "__asm_out") n[(size_t)r].us = 1, n[(size_t)r].num = 1;
      if (nm == "__va_start") n[(size_t)r].ptr = true;
    }
    return r;
  }

  // ---------------------------------------------------------------- sınıf nesneleri
  // Nesneye sanal tablo yazan (satır içi) kurucular nesnenin sınıfını ele verir
  std::vector<int> varCls, regCls;
  bool derives(int a, int b) const {  // a, b'den mi türüyor?
    const auto& v = f.C->classes[(size_t)a].ancestors;
    return std::find(v.begin(), v.end(), f.C->classes[(size_t)b].name) != v.end();
  }
  void findClasses() {
    varCls.assign(f.vars.size(), -1), regCls.assign(f.frame.size(), -1);
    if (!f.C) return;
    for (auto& b : f.bl)
      for (Stmt* s : b.st) {
        if (s->dead || s->k != Stmt::Store || !s->e->isC() || s->e->size != ps) continue;
        const int c = f.C->byVTable(s->e->val);
        if (c < 0) continue;
        i64 at = -1;
        for (auto& v : f.C->classes[(size_t)c].vtables)
          if (v.va == s->e->val) at = v.offset;
        std::vector<std::pair<E, i64>> tm;
        i64 off = 0;
        flattenAddr(s->addr, 1, tm, off);
        if (tm.size() != 1 || tm[0].second != 1) continue;
        int* to = nullptr;
        if (tm[0].first->is(Op::Var) && off == at) to = &varCls[(size_t)tm[0].first->var];
        if (tm[0].first->is(Op::Stack)) {
          const int k = regionOf(tm[0].first, off);
          if (k >= 0 && (i64)tm[0].first->val + off - f.frame[(size_t)k].first == at) to = &regCls[(size_t)k];
        }
        if (to && (*to < 0 || derives(c, *to))) *to = c;
      }
  }

  // Bit deseni, elle yazılmış bir ondalık sayıya benziyor mu? (kısa onluk gösterim)
  static bool looksReal(u64 v, int size) {
    if (std::popcount(v) < 3) return false;
    char b[64];
    std::to_chars_result r{};
    double d;
    if (size == 8) {
      memcpy(&d, &v, 8);
      if (!(std::abs(d) > 1e-9 && std::abs(d) < 1e15)) return false;
      r = std::to_chars(b, b + sizeof b, d, std::chars_format::scientific);
    } else {
      float g;
      const u32 w = (u32)v;
      memcpy(&g, &w, 4);
      if (!(std::abs(g) > 1e-6f && std::abs(g) < 1e9f)) return false;
      r = std::to_chars(b, b + sizeof b, g, std::chars_format::scientific);
    }
    const std::string_view s(b, (size_t)(r.ptr - b));
    const size_t digits = s.find('e') - (s[0] == '-') - (s.find('.') != s.npos);
    return digits <= (size == 8 ? 7u : 4u);
  }

  // ---------------------------------------------------------------- toplama
  void collect() {
    n.clear(), o.clear(), globObj.clear(), baseObj.clear(), links.clear(), apis.clear();
    varNode.assign(f.vars.size(), -1), regObj.clear();
    n.reserve(f.vars.size() * 3 + 64);
    for (size_t v = 0; v < f.vars.size(); v++) varNode[v] = fresh(f.vars[v].size);
    for (size_t i = 0; i < f.frame.size(); i++) regObj.push_back(newObj());
    retNode = f.sig.retSize ? fresh(f.sig.retSize) : -1;
    if (f.sig.retFloat && retNode >= 0) n[(size_t)retNode].fl = 1;
    if (!f.sig.retCode.empty() && (f.sig.known || f.sig.retSize == 16)) apply(retNode, f.sig.retCode, f.sig.retType, declared(f.sig.retCode));
    moreNode.clear();
    for (auto& r : f.sig.more) {
      const int q = fresh(r.size);
      if (r.isFloat) n[(size_t)q].fl = 1;
      if (!r.code.empty() && f.sig.known) apply(q, r.code, r.type);
      moreNode.push_back(q);
    }
    for (size_t i = 0; i < f.paramVars.size() && i < f.sig.params.size(); i++) {
      const ParamInfo& p = f.sig.params[i];
      const int v = varNode[(size_t)f.paramVars[i]];
      if (p.isFloat) n[(size_t)v].fl++;
      if (!p.code.empty()) apply(v, p.code, p.type, declared(p.code));
    }
    if (f.C && !f.paramVars.empty() && !f.sig.params.empty() && (f.C->stackThis(f.F.va) ? f.sig.params[0].kind == ParamInfo::Stack && f.sig.params[0].where == 4 : f.sig.params[0].kind == ParamInfo::Gpr && f.sig.params[0].where == 1)) {
      const int c = f.C->thisOf(f.F.va);
      if (c >= 0 && f.vars[(size_t)f.paramVars[0]].size == ps) oat(objOf(varNode[(size_t)f.paramVars[0]])).cls = c;
    }
    for (size_t v = 0; v < varCls.size(); v++)
      if (varCls[v] >= 0 && f.vars[v].size == ps) oat(objOf(varNode[v])).cls = varCls[v];
    for (size_t i = 0; i < regCls.size(); i++)
      if (regCls[i] >= 0) oat(regObj[i]).cls = regCls[i];
    for (auto& b : f.bl) {
      for (Stmt* s : b.st) {
        if (s->dead) continue;
        if (s->k == Stmt::Set) {
          int a = visit(s->e);
          if (s->dst >= 0 && f.vars[(size_t)s->dst].own && s->e->size == ps) {  // yeni nesnenin adresi
            objOf(varNode[(size_t)s->dst]);
            continue;
          }
          if (s->dst >= 0) {
            const int d = varNode[(size_t)s->dst];
            // p = p + k : dizi üzerinde adım
            bool step = false;
            if (s->e->is(Op::Add) && s->e->k[0]->is(Op::Var) && s->e->k[1]->isC() && s->e->size == ps && at(d).ptr) {
              const i64 k = signExt(s->e->k[1]->val, ps);
              const int q = varNode[(size_t)s->e->k[0]->var];
              if (s->e->k[0]->var == s->dst || (at(q).obj >= 0 && at(d).obj >= 0 && ofind(at(q).obj) == ofind(at(d).obj))) {
                oat(objOf(d)).steps.insert(k < 0 ? -k : k);
                step = true;
              } else if (pass > 0 && at(q).obj >= 0) {
                for (i64 g : oat(at(q).obj).steps)
                  if (g && k % g == 0) step = true;
                for (Ix& g : oat(at(q).obj).ix)
                  if (g.scale && k % g.scale == 0) step = true;
                if (step) unify(d, q);
              }
            }
            if (s->e->isC() && s->e->size == ps && s->e->val && a < 0) numeric(d);
            if (!step && a >= 0) unify(d, a);
          }
          if (s->dst2 >= 0) vote(varNode[(size_t)s->dst2], &N::fl);
        } else if (s->k == Stmt::Store) {
          int a = visit(s->e);
          int m = access(s->addr, s->e->size);
          if (a >= 0) unify(m, a);
          if (const u64 g[2] = {s->e->val, s->e->hi}; s->e->size == 16 && s->e->isC() && !guidName((const u8*)g).empty()) at(m).gd = true;  // *pclsid = CLSID_...
          if (s->e->isC() && s->e->size == 1 && s->e->val >= 'A' && s->e->val <= 'z') vote(m, &N::ch);
          if (s->e->isC() && s->e->val && s->e->size >= 4 && s->e->size <= 8) vote(m, &N::flw, looksReal(s->e->val, s->e->size) ? 1 : -4);
        } else {
          visit(s->e);
        }
      }
      if (b.cond) {
        int a = visit(b.cond);
        if (b.term == Term::Ret) unify(retNode, a);
        else if (b.term == Term::Switch) numeric(a);
      }
    }
    userTypes();
  }

  // ---------------------------------------------------------------- kullanıcının verdiği tipler
  // Önce ipucu olarak düğümlere işlenir ki alanlara ve kopyalara yayılsın; çözüm bitince olduğu gibi yazılır (force)
  void userTypes() {
    typedLocals();
    // Bildirilen dizinin içini gösterenler de aynı elemanı gösterir
    std::vector<int> work;
    for (size_t i = 0; i < o.size(); i++)
      if (o[i].up == (int)i && !o[i].elem.empty()) work.push_back((int)i);
    while (!work.empty()) {
      const int i = ofind(work.back());
      work.pop_back();
      const O x = o[(size_t)i];
      const int z = ApiParam::sizeOfCode(x.elem, f.x64);
      for (auto& [off, k] : x.sub) {
        if (!z || off % z || ofind(k) == ofind(i) || !oat(k).elem.empty()) continue;
        oat(k).elem = x.elem, oat(k).elemName = x.elemName;
        work.push_back(k);
        unify(field(k, 0, z), field(i, 0, z));
      }
    }
  }
  // Kullanıcının bildirimine kesin uyulur. Süslü C++ adındaki ham bayt göstergesi ise her şeyi gösteriyor olabilir
  bool declared(const std::string& code) const { return f.sig.user || (f.sig.exact && code != "pu1" && code != "pi1" && code != "pc1"); }
  void typedLocals() {
    if (f.ov->locals.empty() && f.ov->globals.empty()) return;
    for (size_t v = 0; v < f.key.size(); v++)
      if (const auto* l = userLocal(f, (int)v); l && l->type.ok && !l->type.t.count && f.vars[v].size) apply(varNode[v], l->type.t.code, l->type.t.name, true);
    for (size_t i = 0; i < f.frame.size(); i++)
      if (const auto* l = userRegion(f, i); l && l->type.ok) object(regObj[i], l->type.t);
    for (auto& [va, ob] : globObj)
      if (auto it = f.ov->globals.find(va); it != f.ov->globals.end() && it->second.ok) object(ob, it->second.t);
  }
  void object(int ob, const UserTypes::Type& t) {
    if (t.code[0] == 'z') {
      if (findStruct(t.name)) oat(ob).api = structName(t.name), oat(ob).cls = -1;
      return;
    }
    const int z = ApiParam::sizeOfCode(t.code, f.x64);
    if (!z) return;
    if (t.count) oat(ob).arr = true;
    apply(field(ob, 0, z), t.code, t.name);
  }
  // -1: çözücünün bulduğu kalsın (alanları bilinmeyen sınıf işaretçisi gibi)
  int userType(const std::string& code, const std::string& name, u32 size) {
    if (isVector(code, name)) return T.fromCode(code, name);
    if (code[0] == 'z') return findStruct(name) ? sdkStruct(structName(name)) : T.arrayOf(U1, std::max(size, 1u));
    if (code == "pz") return findStruct(name) ? T.ptrTo(sdkStruct(structName(name))) : -1;
    if (code.starts_with("pp") && !name.empty() && name.back() == '*') {
      const int e = userType(code.substr(1), name.substr(0, name.size() - 1), (u32)ps);
      return e < 0 ? -1 : T.ptrTo(e);
    }
    return T.fromCode(code, name);
  }
  int userType(const UserTypes::Type& t) {
    const int e = userType(t.code, t.name, t.count ? t.size / t.count : t.size);
    return e >= 0 && t.count ? T.arrayOf(e, t.count) : e;
  }
  // Kullanıcının ya da süslü C++ adının bildirdiği sayı tipleri oylamaya bakılmadan yazılır
  void certain() {
    if (!f.sig.user && !f.sig.exact) return;
    auto plain = [&](const std::string& c, const std::string& type, int size) { return ((c.size() == 2 && strchr("iucbwf", c[0])) || isVector(c, type)) && ApiParam::sizeOfCode(c, f.x64) == size; };
    // "int* p", "LPDWORD p": adı da bildirildiği gibi
    auto pointer = [&](const std::string& c, int size) { return c.size() > 2 && c[0] == 'p' && c != "pz" && size == ps && declared(c); };
    for (size_t i = 0; i < f.paramVars.size() && i < f.sig.params.size(); i++)
      if (const ParamInfo& p = f.sig.params[i]; plain(p.code, p.type, f.vars[(size_t)f.paramVars[i]].size)) T.var[(size_t)f.paramVars[i]] = T.fromCode(p.code, p.type);
      else if (pointer(p.code, f.vars[(size_t)f.paramVars[i]].size))
        if (const int e = userType(p.code, p.type, (u32)ps); e >= 0) T.var[(size_t)f.paramVars[i]] = e;
    if (T.ret != VoidT && plain(f.sig.retCode, f.sig.retType, T.sizeOf(T.ret))) T.ret = T.fromCode(f.sig.retCode, f.sig.retType);
    else if (T.ret != VoidT && pointer(f.sig.retCode, T.sizeOf(T.ret)))
      if (const int e = userType(f.sig.retCode, f.sig.retType, (u32)ps); e >= 0) T.ret = e;
  }
  void force() {
    if (f.ov->locals.empty()) return;
    for (size_t v = 0; v < f.key.size(); v++)
      if (const auto* l = userLocal(f, (int)v); l && l->type.ok && !l->type.t.count && f.vars[v].size == l->type.t.size)
        if (const int e = userType(l->type.t); e >= 0 && T.t[(size_t)e].k != CType::Struct) T.var[v] = e;
    for (size_t i = 0; i < f.frame.size(); i++)
      if (const auto* l = userRegion(f, i); l && l->type.ok && f.frame[i].second - f.frame[i].first >= (i64)l->type.t.size)
        if (const int e = userType(l->type.t); e >= 0) T.frame[i] = e;
  }
  void spread() {
    for (int i = 0; i < 4; i++)
      for (auto& [a, b] : links) {
        N &x = at(a), &y = at(b);
        auto sign = [](const N& q) { return q.sg + q.us ? (q.sg >= q.us ? 1 : -1) : q.weak > 0 ? 1 : q.weak < 0 ? -1 : 0; };
        const int p = sign(x), q = sign(y);
        if (!p && q) x.weak += q;
        else if (p && !q) y.weak += p;
        if (x.ch && !y.ch && y.size == 1) y.ch = 1;
        if (y.ch && !x.ch && x.size == 1) x.ch = 1;
        if (x.wc && !y.wc && y.size == 2) y.wc = 1;
        if (y.wc && !x.wc && x.size == 2) x.wc = 1;
      }
  }

  // ---------------------------------------------------------------- Windows yapıları
  // Yüklü modül listeleri: listedeki her bağ, LDR_DATA_TABLE_ENTRY içindeki aynı adlı bağı gösterir
  std::string linkOf(const std::string& st, const std::string& field) const {
    if (f.exact || !(st == "PEB_LDR_DATA" || st.starts_with("LDR_DATA_TABLE_ENTRY"))) return "";
    for (const char* p : {"InLoadOrder", "InMemoryOrder", "InInitializationOrder"})
      if (field.starts_with(p)) return std::string("LDR_DATA_TABLE_ENTRY") + (p[2] == 'L' ? "" : std::string("@") + p + "Links");
    return "";
  }
  // "s" yapısının off uzaklığındaki erişimin düğümüne alanın tipi verilir
  void sdkAccess(const ApiStruct* s, i64 off, int size, int node, int depth) {
    const int w = f.x64 ? 0 : 1;
    for (const ApiField& q : s->f) {
      const i64 a = q.off[w], z = q.size[w];
      if (off < a || off >= a + z) continue;
      if (q.code == "z") {
        if (const std::string l = linkOf(s->name, q.name); !l.empty()) return apply(node, "pz", l + "*");
        const ApiStruct* k = findStruct(q.type);
        if (k && k->size[w] && depth < 6) sdkAccess(k, (off - a) % k->size[w], size, node, depth + 1);
        return;
      }
      if (q.array ? ApiParam::sizeOfCode(q.code, f.x64) == size && (off - a) % size == 0 : off == a && z == size) {
        apply(node, q.code, q.type);
        return;
      }
    }
  }
  // Yapının içini gösteren işaretçi
  void sdkInside(const ApiStruct* s, i64 off, int obj, int depth) {
    const int w = f.x64 ? 0 : 1;
    for (const ApiField& q : s->f) {
      const i64 a = q.off[w], z = q.size[w];
      if (off < a || off >= a + z) continue;
      O& x = oat(obj);
      if (q.code == "z") {
        const ApiStruct* k = findStruct(q.type);
        if (!k || !k->size[w]) return;
        const i64 in = (off - a) % k->size[w];
        const std::string l = linkOf(s->name, q.name);
        if (!in && x.api.empty() && x.cls < 0) x.api = l.empty() ? q.type : l;
        else if (in && depth < 6) sdkInside(k, in, obj, depth + 1);
      } else if (q.array && off == a) {
        const int e = ApiParam::sizeOfCode(q.code, f.x64);
        x.arr |= e <= 2;
        if (e) apply(field(obj, 0, e), q.code, q.type);
      } else if (off == a) {
        apply(field(obj, 0, (int)z), q.code, q.type);
      }
      return;
    }
  }
  void sdkFields() {
    const int w = f.x64 ? 0 : 1;
    // Olağandan uzun tutulan yığın nesnesi, yapının genişletilmiş biçimidir (STARTUPINFOEX, OSVERSIONINFOEX)
    for (size_t i = 0; i < f.frame.size(); i++) {
      O& x = oat(regObj[i]);
      if (x.api.empty() || x.cls >= 0) continue;
      const ApiStruct* k = findStructSized(x.api, f.frame[i].second - f.frame[i].first, f.x64);
      if (k && k != findStruct(x.api)) x.api = k->name;
    }
    std::map<int, size_t> seen;  // nesne -> bakılan erişim sayısı
    for (int round = 0; round < 6; round++) {
      bool ch = false;
      for (size_t i = 0; i < o.size(); i++) {
        if (o[i].up != (int)i || o[i].api.empty() || o[i].cls >= 0) continue;
        const ApiStruct* s = findStruct(o[i].api);
        if (!s) continue;
        // connect() / bind() genel "sockaddr" alır; asıl yapı alanlardan anlaşılır
        if (s->name == "SOCKADDR") {
          auto has = [&](i64 off, int size) {
            auto it = o[i].f.find(off);
            return it != o[i].f.end() && std::any_of(it->second.begin(), it->second.end(), [&](const Fl& q) { return q.size == size; });
          };
          const char* to = has(24, 4) || has(8, 16) ? "SOCKADDR_IN6" : has(2, 2) || has(4, 4) || o[i].sub.count(4) ? "SOCKADDR_IN" : nullptr;
          if (to) o[i].api = to, s = findStruct(to);
          if (!s) continue;
        }
        size_t cnt = o[i].ix.size() + o[i].sub.size();
        for (auto& [off, g] : o[i].f) cnt += g.size();
        if (auto [it, fr] = seen.try_emplace((int)i, cnt); !fr) {
          if (it->second == cnt) continue;
          it->second = cnt;
        }
        ch = true;
        const O x = o[i];
        const i64 z = s->size[w];
        for (auto& [off, g] : x.f)
          for (const Fl& q : g)
            if (off >= 0 || !z) sdkAccess(s, z && !x.steps.empty() ? off % z : off, q.size, q.node, 0);
        for (const Ix& q : x.ix)
          if (q.off >= 0) sdkAccess(s, z ? q.off % z : q.off, q.size, q.node, 0);
        for (auto& [off, k] : x.sub)
          if (off >= 0) sdkInside(s, z && !x.steps.empty() ? off % z : off, k, 0);
      }
      if (!ch) break;
    }
  }
  bool usesTeb = false;
  std::map<std::string, int> sdk;  // ad -> tip
  int sdkField(const std::string& code, const std::string& type, int size) {
    int e;
    if (code == "z") {
      const ApiStruct* k = findStruct(type);
      e = k ? sdkStruct(type) : T.arrayOf(U1, (u32)std::max(size, 1));
    } else if (code == "pz") {
      e = findStruct(type) ? T.ptrTo(sdkStruct(structName(type))) : (int)VoidP;
    } else {
      e = T.fromCode(code, type);
    }
    return e;
  }
  int sdkStruct(const std::string& name) {
    if (auto it = sdk.find(name); it != sdk.end()) return it->second;
    const ApiStruct* s = findStruct(name);
    const int w = f.x64 ? 0 : 1;
    StructDef sd;
    sd.name = name, sd.known = sd.sdk = true, sd.size = s->size[w];
    CType c;
    c.k = CType::Struct, c.st = (int)T.structs.size(), c.size = (int)s->size[w];
    T.structs.push_back(sd);
    const int id = add(c);
    sdk[name] = id;
    std::vector<SField> fs;
    for (const ApiField& q : s->f) {
      SField r;
      r.off = q.off[w], r.size = (int)q.size[w], r.name = q.name;
      r.type = sdkField(q.code, q.type, r.size);
      if (q.array) r.type = T.arrayOf(r.type, (u32)std::max(1, r.size / std::max(1, T.sizeOf(r.type))));
      fs.push_back(std::move(r));
    }
    std::stable_sort(fs.begin(), fs.end(), [](auto& a, auto& b) { return a.off < b.off; });
    T.structs[(size_t)c.st].f = std::move(fs);
    return id;
  }

  // Türemiş sınıf nesnesinin başındaki alanlar taban sınıfın alanlarıdır
  void baseFields() {
    if (!f.C) return;
    for (size_t i = 0; i < o.size(); i++) {
      if (o[i].up != (int)i || o[i].cls < 0) continue;
      for (size_t j = 0; j < o.size(); j++) {
        if (i == j || o[j].up != (int)j || o[j].cls < 0 || o[j].cls == o[i].cls) continue;
        const ClassInfo &d = f.C->classes[(size_t)o[i].cls], &b = f.C->classes[(size_t)o[j].cls];
        if (d.bases.empty() || d.bases[0].offset != 0) continue;
        bool first = false;
        for (const ClassInfo* c = &d; c && !c->bases.empty() && !c->bases[0].offset && !first;) {
          first = c->bases[0].name == b.name;
          const int k = f.C->byName(c->bases[0].name);
          c = k < 0 ? nullptr : &f.C->classes[(size_t)k];
        }
        if (!first) continue;
        const auto df = o[i].f, bf = o[j].f;
        for (auto& [off, v] : df) {
          auto it = bf.find(off);
          if (it == bf.end() || off < ps) continue;
          for (const Fl& x : v)
            for (const Fl& y : it->second)
              if (x.size == y.size && !at(x.node).ptr && !at(y.node).ptr) unify(x.node, y.node);
        }
      }
    }
  }

  // ---------------------------------------------------------------- C tipleri
  int add(CType c) {
    T.t.push_back(std::move(c));
    return (int)T.t.size() - 1;
  }
  static bool textual(const std::string& code) { return code == "pc1" || code == "pw2" || code == "pv" || code == "pf"; }
  int typeOf(int a) {
    a = find(a);
    if (n[(size_t)a].type >= 0) return n[(size_t)a].type;
    const N x = n[(size_t)a];
    int r = -1;
    if (x.gd && x.size == 16 && findStruct("GUID")) {
      r = sdkStruct("GUID");
    } else if (x.size >= 16) {
      r = T.vecType(x.size, x.vs > x.vi && x.vs >= x.vd ? 's' : x.vd > x.vi ? 'd' : 'i');
    } else if ((x.fl || (x.flw > 0 && !x.sg && !x.us && !x.num && x.api < 0)) && !x.ptr && (x.size == 4 || x.size == 8)) {
      r = x.size == 4 ? F4 : F8;
    } else if (x.ptr && x.size == ps) {
      const Api* api = x.api >= 0 ? &apis[(size_t)x.api] : nullptr;
      if (api && api->code[0] == 'h' && x.obj >= 0) {  // tutamacın içine erişilmez; aynı yer başka iş için de kullanılmış
        const O& y = oat(x.obj);
        if (y.cls >= 0 || !y.f.empty() || !y.ix.empty() || !y.sub.empty()) api = nullptr;
      }
      if (api && (api->code == "h" || (api->prio == 4 && api->code[0] == 'p'))) {
        r = T.fromCode(api->code, api->name);
      } else if (api && api->code == "pf" && x.obj < 0) {
        r = FuncP;
      } else {
        CType c;
        c.k = CType::Ptr, c.size = ps, c.to = VoidT;
        r = add(c);
        n[(size_t)a].type = r;  // kendini gösteren yapılar için önce kaydedilir
        if (x.obj >= 0) {
          int to = pointee(x.obj);
          for (int k = to, g = 0; g < 32; g++) {  // araya yapı girmeden kendini gösteren işaretçi: void*
            if (k == r) { to = VoidT; break; }
            const CType& q = T.t[(size_t)k];
            if (q.k != CType::Ptr && q.k != CType::Array) break;
            k = q.to;
          }
          T.t[(size_t)r].to = to;
        }
        if (api && api->prio >= 3 && api->code == "pz" && !api->name.empty() && T.t[(size_t)T.t[(size_t)r].to].k == CType::Struct && api->name.find("const") == api->name.npos && api->name.rfind("LPC", 0) != 0 && !findStruct(api->name)) T.t[(size_t)r].name = api->name;
        return r;
      }
    } else {
      const bool sg = x.sg + x.us ? x.sg >= x.us : x.weak ? x.weak > 0 : x.size >= 4;
      if (x.size == 1) r = x.bo > x.ch + x.sg && !x.us ? BoolT : x.ch ? CharT : x.sg > x.us ? I1 : U1;
      else if (x.size == 2) r = x.wc ? WCharT : x.sg > x.us ? I2 : U2;
      else r = T.intType(x.size, !sg);
      if (x.api >= 0 && apis[(size_t)x.api].prio >= 2 && !textual(apis[(size_t)x.api].code)) {
        const Api& p = apis[(size_t)x.api];
        if (p.code[0] == 'h') r = T.fromCode(p.code, p.name);
        else if (p.code[0] != 'p' && p.code[0] != 'z' && ApiParam::sizeOfCode(p.code, f.x64) == x.size) r = T.fromCode(p.code, p.name);
      }
    }
    n[(size_t)a].type = r;
    return r;
  }

  // Yazmaçta duran 16 bayt her zaman vektördür
  int valueType(int a) {
    const int r = typeOf(a);
    return T.t[(size_t)r].k == CType::Struct && T.t[(size_t)r].size == 16 ? (int)V16 : r;
  }

  struct Acc {
    i64 off, scale;
    int size, node, uses;
    int type = -1;  // hazır tip (iç nesne)
  };
  void gather(int ob, i64 base, std::vector<Acc>& v, int depth) {
    ob = ofind(ob);
    const O x = o[(size_t)ob];
    for (auto& [off, g] : x.f)
      for (const Fl& q : g) v.push_back({base + off, 0, q.size, q.node, q.uses});
    for (const Ix& q : x.ix) v.push_back({base + q.off, q.scale, q.size, q.node, q.uses});
    if (depth > 3) return;
    for (auto& [off, s] : x.sub) {
      const int q = ofind(s);
      if (q == ob) continue;
      const O& y = o[(size_t)q];
      if (!y.api.empty() || !y.steps.empty() || y.arr) {
        if (y.busy) continue;
        const bool row = !y.steps.empty() || y.arr;  // pointee nesne listesini büyütebilir: y'ye sonra bakılmaz
        const int ty = pointee(q), z = T.sizeOf(ty);
        if (z > 0) v.push_back({base + off, row ? z : 0, z, -1, 2, ty});
      } else {
        gather(q, base + off, v, depth + 1);
      }
    }
  }
  static i64 mod(i64 a, i64 m) { return (a % m + m) % m; }

  // Aynı sınıfın bir fonksiyondaki bütün nesneleri tek yapıdır: alanları bir arada bildirilir
  void mergeSame() {
    std::map<std::tuple<int, int, std::string>, int> first;
    for (size_t i = 0; i < o.size(); i++) {
      if (o[i].up != (int)i) continue;
      const O& x = o[i];
      std::tuple<int, int, std::string> key{-1, 0, ""};
      if (x.vtCls >= 0) key = {x.vtCls, x.vtNo + 1, ""};
      else if (x.cls >= 0) key = {x.cls, 0, ""};
      else if (!x.api.empty() && x.api.find('@') == x.api.npos && x.api != "std::string" && x.api != "std::wstring" && !findStruct(x.api)) key = {-1, 0, x.api};
      else continue;
      const auto [it, fr] = first.try_emplace(key, (int)i);
      if (fr) continue;
      const int a = fresh(ps), b = fresh(ps);
      n[(size_t)a].ptr = n[(size_t)b].ptr = true, n[(size_t)a].obj = ofind(it->second), n[(size_t)b].obj = (int)i;
      unify(a, b);
    }
  }
  // Dizinin aynı yerine düşen erişimleri tipler sorulmadan önce birleştirir; yoksa sonuç değişkenlerin sorulma sırasına kalır
  void settle(int ob) {
    if (ofind(ob) != ob) return;
    const O x = o[(size_t)ob];
    if (x.cls >= 0 || x.vtCls >= 0 || !x.api.empty()) return;
    i64 st = 0;
    for (i64 s : x.steps) st = std::gcd(st, s);
    std::map<i64, i64> low;
    for (const Ix& q : x.ix) {
      auto [it, fr] = low.try_emplace(q.scale, q.off);
      if (!fr) it->second = std::min(it->second, q.off);
    }
    for (auto& [s, m] : low)
      if (m < s) st = std::gcd(st, s);
    std::map<std::pair<i64, int>, int> first;
    auto see = [&](i64 off, i64 scale, int size, int node) {
      if (st > 0 ? size > st || scale % st : !x.arr || size > 2 || scale) return;
      const auto [it, fr] = first.try_emplace({st > 0 ? mod(off, st) : 0, size}, node);
      if (!fr) unify(it->second, node);
    };
    for (auto& [off, g] : x.f)
      for (const Fl& q : g) see(off, 0, q.size, q.node);
    for (const Ix& q : x.ix) see(q.off, q.scale, q.size, q.node);
  }

  int makeStruct(int ob, std::vector<Acc>& v, i64 size) {
    if (const O& x = o[(size_t)ob]; x.cls < 0 && x.vtCls < 0 && !x.api.empty() && findStruct(x.api)) return o[(size_t)ob].type = sdkStruct(x.api);
    StructDef sd;
    // Başvuru yalnız burada: aşağıdaki objOf ve typeOf nesne listesini büyütünce kaydın yeri değişir
    if (const O& x = o[(size_t)ob]; x.vtCls >= 0 && f.C) sd.name = f.C->classes[(size_t)x.vtCls].name + (x.vtNo ? std::format("_vtbl{}", x.vtNo + 1) : "_vtbl"), sd.known = true;
    else if (x.cls >= 0 && f.C) sd.name = f.C->classes[(size_t)x.cls].name, sd.known = true;
    else if (!x.api.empty()) sd.name = x.api, sd.known = true;
    CType c;
    c.k = CType::Struct, c.st = (int)T.structs.size(), c.size = (int)size;
    if (sd.name.empty()) sd.name = std::format("S{}", ++structNo);
    T.structs.push_back(sd);
    const int id = add(c);
    o[(size_t)ob].type = id;
    // Aynı yere erişimleri birleştir
    std::vector<Acc> w;
    for (Acc& a : v) {
      if (a.off < 0 && !size) continue;
      bool hit = false;
      for (Acc& b : w)
        if (b.off == a.off && b.size == a.size && (b.scale > 0) == (a.scale > 0)) {
          b.uses += a.uses, hit = true;
          if (a.node >= 0 && b.node >= 0) unify(b.node, a.node);
        }
      if (!hit) w.push_back(a);
    }
    auto rank = [&](const Acc& a) { return a.type >= 0 || a.size < 16 ? 1 : at(a.node).gd ? 0 : 2; };
    std::stable_sort(w.begin(), w.end(), [&](const Acc& a, const Acc& b) {
      const int va = rank(a), vb = rank(b);
      return va != vb ? va < vb : a.uses != b.uses ? a.uses > b.uses : a.size > b.size;
    });
    std::vector<Acc> keep;
    for (Acc& a : w) {
      bool clash = false;
      for (Acc& b : keep) clash |= a.off < b.off + b.size && b.off < a.off + a.size;
      if (!clash) keep.push_back(a);
    }
    std::sort(keep.begin(), keep.end(), [](auto& a, auto& b) { return a.off < b.off; });
    std::vector<SField> fs;
    if (const int cls = o[(size_t)ob].cls; cls >= 0 && f.C) {  // sanal tablo işaretçileri
      const auto& vts = f.C->classes[(size_t)cls].vtables;
      for (const Acc& a : keep)
        for (size_t k = 0; k < vts.size(); k++)
          if (a.off == (i64)vts[k].offset && a.size == ps && a.node >= 0 && !a.scale) {
            O& vo = oat(objOf(a.node));
            if (vo.vtCls < 0) vo.vtCls = cls, vo.vtNo = (int)k;
          }
    }
    const int vtCls = o[(size_t)ob].vtCls, vtNo = o[(size_t)ob].vtNo;
    for (size_t i = 0; i < keep.size(); i++) {
      const Acc& a = keep[i];
      if (a.type < 0 && a.size >= 16 && a.off % 16 && !at(a.node).gd) continue;  // toplu kopyanın hizasız parçası: gerçek bir alan değil
      SField q;
      q.off = a.off, q.size = a.size;
      q.type = a.type >= 0 ? a.type : typeOf(a.node);
      if (a.scale > 0) {  // iç dizi: sonraki alana kadar uzanır
        const i64 end = i + 1 < keep.size() ? keep[i + 1].off : size ? size : a.off + a.size;
        const u32 cnt = (u32)std::max<i64>(1, (end - a.off) / std::max<i64>(a.size, 1));
        q.type = T.arrayOf(q.type, cnt);
        q.size = (int)cnt * a.size;
      }
      q.name = std::format("field_{:X}", q.off);
      if (vtCls >= 0 && f.C && q.off % ps == 0 && q.size == ps) {
        const auto& vt = f.C->classes[(size_t)vtCls].vtables[(size_t)vtNo];
        const size_t k = (size_t)(q.off / ps);
        q.name = std::format("vf{}", k);
        q.cls = vtCls, q.table = vtNo, q.slot = (int)k;
        if (k < vt.methods.size()) {
          std::string nm = f.P.symbol(vt.methods[k]);
          if (const size_t cc = nm.rfind("::"); cc != nm.npos) nm = nm.substr(cc + 2);
          bool good = !nm.empty() && !isdigit((unsigned char)nm[0]);
          for (char ch : nm) good &= isalnum((unsigned char)ch) || ch == '_';
          good &= nm.find("purecall") == nm.npos;  // saf sanal giriş: metodun adı değil
          if (good && nm.rfind("sub_", 0) != 0) q.name = nm;
          else if (nm.find("deleting destructor") != nm.npos || nm.rfind("~", 0) == 0) q.name = "destructor";
          // Aynı gövdeyi paylaşan metotlar birleştirilmiş olabilir: alan adları yinelenmez
          if (std::any_of(fs.begin(), fs.end(), [&](const SField& w) { return w.name == q.name; })) q.name += std::format("_{}", k);
        }
        if (q.type >= 0 && T.t[(size_t)q.type].k != CType::Ptr) q.type = FuncP;
      }
      fs.push_back(std::move(q));
    }
    if (const std::string& api = o[(size_t)ob].api; api == "std::string" || api == "std::wstring") {
      fs.clear();
      const bool wide = api[5] == 'w';
      fs.push_back({0, ps, wide ? (int)WCharP : (int)CharP, "_Ptr"});
      fs.push_back({0, 16, T.arrayOf(wide ? WCharT : CharT, wide ? 8 : 16), "_Buf"});
      fs.push_back({16, ps, T.intType(ps, true), "_Mysize"});
      fs.push_back({16 + ps, ps, T.intType(ps, true), "_Myres"});
      size = 16 + 2 * ps;
      T.t[(size_t)id].size = (int)size;
    }
    if (const int cls = o[(size_t)ob].cls; cls >= 0 && f.C) {
      for (auto& vt : f.C->classes[(size_t)cls].vtables)
        for (SField& q : fs)
          if (q.off == (i64)vt.offset && q.size == ps) q.name = vt.offset ? std::format("vtbl_{:X}", vt.offset) : "vtbl";
    }
    StructDef& d = T.structs[(size_t)T.t[(size_t)id].st];
    d.f = std::move(fs);
    d.size = size;
    if (!size && !d.f.empty()) d.size = 0;
    return id;
  }
  int structNo = 0;

  // İşaretçinin gösterdiği eleman tipi
  int pointee(int ob) {
    ob = ofind(ob);
    if (o[(size_t)ob].type >= 0) return o[(size_t)ob].type;
    if (o[(size_t)ob].busy) return VoidT;
    o[(size_t)ob].busy = true;
    const int r = pointee2(ob);
    ob = ofind(ob);
    o[(size_t)ob].busy = false;
    if (o[(size_t)ob].type < 0) o[(size_t)ob].type = r;
    return o[(size_t)ob].type;
  }
  int pointee2(int ob) {
    std::vector<Acc> v;
    gather(ob, 0, v, 0);
    ob = ofind(ob);
    const O x = o[(size_t)ob];
    if (x.vtCls >= 0) return makeStruct(ob, v, 0);
    if (!x.elem.empty())
      if (const int z = ApiParam::sizeOfCode(x.elem, f.x64), e = userType(x.elem, x.elemName, (u32)std::max(z, 1)); z && e >= 0) {
        int first = -1;
        for (const Acc& a : v)
          if (a.type < 0 && a.node >= 0 && a.size == z && !mod(a.off, z)) first < 0 ? void(first = a.node) : void(unify(first, a.node));
        return e;
      }
    if (!x.api.empty()) return makeStruct(ob, v, 0);
    // Adım: dizi mi?
    i64 st = 0;
    bool byIndex = false;
    for (i64 s : x.steps) st = std::gcd(st, s);
    std::map<i64, i64> low;  // kat -> en küçük uzaklık
    for (const Acc& a : v)
      if (a.scale > 0 && a.type < 0) {
        auto [it, fr] = low.try_emplace(a.scale, a.off);
        if (!fr) it->second = std::min(it->second, a.off);
      }
    const bool plain = std::any_of(v.begin(), v.end(), [](const Acc& a) { return a.scale == 0 && a.off != 0; });
    for (auto& [s, m] : low)
      if (m < s && !(plain && x.cls >= 0)) st = std::gcd(st, s), byIndex = true;
    if (x.cls >= 0) {  // aynı sınıfın nesnelerinden dizi: p[i].alan. Üyesi olan dizilerden boyuyla ayrılır
      const i64 z = f.C ? (i64)f.C->classes[(size_t)x.cls].size : 0;
      i64 s = 0;
      bool ok = true;
      for (i64 q : x.steps) s = std::gcd(s, q);
      for (auto& [q, m] : low) s = std::gcd(s, q), ok &= m < q;
      const bool self = !f.paramVars.empty() && !f.sig.params.empty() && f.sig.params[0].name == "this" && n[(size_t)find(varNode[(size_t)f.paramVars[0]])].obj >= 0 && ofind(n[(size_t)find(varNode[(size_t)f.paramVars[0]])].obj) == ob;
      ok &= z ? s && s % z == 0 : s >= 16 && !self;
      st = !ok ? 0 : z ? z : s, byIndex = ok && !low.empty();
    }
    if (st > 0) {
      std::vector<Acc> w;
      for (Acc a : v) {
        if (a.size > st) continue;  // vektörlü erişim eleman tipini belirlemez
        if (a.scale > 0 && a.scale % st == 0) a.scale = 0;
        a.off = mod(a.off, st);
        bool hit = false;
        for (Acc& b : w)
          if (b.off == a.off && b.size == a.size && b.scale == a.scale) {
            if (a.node >= 0 && b.node >= 0) unify(a.node, b.node);
            b.uses += a.uses, hit = true;
          }
        if (!hit) w.push_back(a);
      }
      if (w.empty()) {
        for (const Acc& a : v)
          if (a.size > st) return a.type >= 0 ? a.type : a.size >= 16 ? (st <= 8 ? T.intType((int)st, true) : (int)V16) : U1;
        return x.arr ? CharT : VoidT;
      }
      if (w.size() == 1 && w[0].off == 0 && w[0].size == st && !w[0].scale) return w[0].type >= 0 ? w[0].type : typeOf(w[0].node);
      // Açılmış döngü: adım 16, içinde 4 baytlık dört erişim
      bool uni = !byIndex;
      for (const Acc& a : w) uni &= a.type < 0 && a.size == w[0].size && a.off % a.size == 0 && !a.scale && st % a.size == 0;
      if (uni && (w.size() > 1 || st % w[0].size == 0) && (i64)w.size() * w[0].size == st) {
        for (size_t i = 1; i < w.size(); i++) unify(w[0].node, w[i].node);
        return typeOf(w[0].node);
      }
      // Küçük elemanlı dizi: aynı bayt boyunda, tek yerden okunan karakter / bayt erişimleri
      bool bytes = true;
      for (const Acc& a : w) bytes &= a.type < 0 && a.size == 1 && !a.scale;
      if (bytes && st <= 8 && !byIndex) {
        for (size_t i = 1; i < w.size(); i++) unify(w[0].node, w[i].node);
        return typeOf(w[0].node);
      }
      return makeStruct(ob, w, st);
    }
    if (v.empty()) return x.cls >= 0 ? makeStruct(ob, v, 0) : x.arr ? (int)CharT : (int)VoidT;
    if (x.cls >= 0) return makeStruct(ob, v, 0);
    bool zero = true, one = true, two = true;
    for (const Acc& a : v) {
      zero &= a.off == 0 && !a.scale && a.type < 0;
      one &= a.size == 1 && a.type < 0;
      two &= a.size == 2 && a.type < 0;
    }
    if (two) {
      bool wide = x.arr;
      for (const Acc& a : v) wide |= at(a.node).wc > 0;
      two = wide || zero;
    }
    if (one || two) {
      for (size_t i = 1; i < v.size(); i++) unify(v[0].node, v[i].node);
      return typeOf(v[0].node);
    }
    if (zero) {  // aynı yerden farklı boylarda okuma: en çok kullanılan
      const Acc* b = &v[0];
      for (const Acc& a : v)
        if ((a.size < 16) != (b->size < 16) ? a.size < 16 : a.uses > b->uses || (a.uses == b->uses && a.size > b->size)) b = &a;
      return typeOf(b->node);
    }
    for (const Acc& a : v)  // alanları ayrı ayrı da okunan GUID
      if (a.type < 0 && !a.off && a.size == 16 && !a.scale && at(a.node).gd && std::all_of(v.begin(), v.end(), [](const Acc& q) { return q.off >= 0 && q.off + q.size <= 16 && !q.scale; })) return typeOf(a.node);
    return makeStruct(ob, v, 0);
  }

  // Yığın nesnesi
  int regionType(size_t i) {
    const i64 len = f.frame[i].second - f.frame[i].first;
    if (f.wholeFrame && f.frame[i].first < 0) return T.arrayOf(U1, (u32)len);
    const int ob = ofind(regObj[i]);
    const int e = pointee(ob);
    const O& x = oat(ob);
    const CType c = T.t[(size_t)e];
    if (c.k == CType::Struct && T.structs[(size_t)c.st].sdk) {
      if (c.size == len || c.size <= 0) return e;
      if (len > c.size && len % c.size == 0) return T.arrayOf(e, (u32)(len / c.size));
      return f.exact ? T.arrayOf(U1, (u32)len) : e;
    }
    if (c.k == CType::Struct && x.steps.empty() && x.ix.empty()) {
      StructDef& d = T.structs[(size_t)c.st];
      if (!d.known || d.size <= 0) {
        T.t[(size_t)e].size = (int)len, d.size = len;
      }
      if (T.t[(size_t)e].size == len || d.known) return e;
    }
    if (e == VoidT || c.size <= 0) return len == 8 ? (int)I8 : len == 4 ? (int)I4 : len == 2 ? (int)U2 : len == 1 ? (int)U1 : T.arrayOf(U1, (u32)len);
    if (c.size == len) return e;
    bool onlyZero = !x.arr && x.steps.empty() && x.ix.empty() && x.sub.empty();
    for (auto& [off, g] : x.f) onlyZero &= off == 0;
    if (onlyZero && len <= 16) return e;
    return T.arrayOf(e, (u32)std::max<i64>(1, len / c.size));
  }

  void run() {
    findClasses();
    ptrVar.assign(f.vars.size(), 0);
    for (pass = 0; pass < 3; pass++) {
      collect();
      std::vector<u8> nw(f.vars.size(), 0);
      for (size_t v = 0; v < f.vars.size(); v++) nw[v] = at(varNode[v]).ptr;
      const bool stable = nw == ptrVar;
      ptrVar = std::move(nw);
      if (stable && pass) break;
    }
    sdkFields();
    baseFields();
    spread();
    // Aynı adımla gezilen komşu genel adresler tek dizinin alanlarıdır (g[i].a, g[i].b)
    for (auto it = globObj.begin(); it != globObj.end(); ++it) {
      const O& x = oat(it->second);
      i64 s = 0;
      for (const Ix& q : x.ix) s = std::max(s, q.scale);
      if (s <= 8) continue;
      for (auto k = std::next(it); k != globObj.end() && k->first < it->first + (u64)s;) {
        const O y = oat(k->second);
        const bool same = !y.ix.empty() && std::all_of(y.ix.begin(), y.ix.end(), [&](const Ix& q) { return q.scale == s; }) && y.f.empty();
        if (!same) { ++k; continue; }
        const i64 d = (i64)(k->first - it->first);
        for (const Ix& q : y.ix) oat(it->second).ix.push_back({q.scale, q.off + d, q.size, q.node, q.uses});
        merged[k->first] = it->first;
        k = globObj.erase(k);
      }
    }
    if (usesTeb && findStruct("TEB") && findStruct("PEB")) T.teb = sdkStruct("TEB"), T.peb = sdkStruct("PEB");
    mergeSame();
    for (size_t i = 0; i < o.size(); i++) settle((int)i);
    T.var.assign(f.vars.size(), 0);
    for (size_t v = 0; v < f.vars.size(); v++)
      if (f.vars[v].size) T.var[v] = valueType(varNode[v]);
    T.ret = retNode >= 0 ? valueType(retNode) : (int)VoidT;
    for (int q : moreNode) T.more.push_back(typeOf(q));
    for (size_t i = 0; i < f.frame.size(); i++) T.frame.push_back(regionType(i));
    certain();
    force();
  }
  std::map<u64, u64> merged;
  std::map<u64, int> globType;

  // ---------------------------------------------------------------- programın geri kalanı için
  void codeFor(int node, std::string& code, std::string& type) {
    if (node < 0 || !code.empty()) return;
    const N x = at(node);
    if (x.size == 16 && (x.vs || x.vd || x.vi)) { code = "z16", type = T.text(typeOf(node)); return; }
    if (x.ptr && x.size == ps) {
      if (x.obj >= 0) {
        const O& ob = oat(x.obj);
        if (ob.cls >= 0 && f.C) { code = "pz", type = f.C->classes[(size_t)ob.cls].name + "*"; return; }
        if (!ob.api.empty()) { code = "pz", type = ob.api + "*"; return; }
      }
      if (x.api >= 0 && apis[(size_t)x.api].prio >= 2) { code = apis[(size_t)x.api].code, type = apis[(size_t)x.api].name; return; }
      const int k = typeOf(node);
      code = T.codeOf(k);
      if (code == "pu1") code = "pv";  // ham bayt erişimi tip bilgisi sayılmaz
      if (code == "pv" && T.t[(size_t)k].k == CType::Ptr && T.text(k).starts_with("__m128")) type = T.text(k);  // yalnız gösterirken ve değer yazarken bakılır
      return;
    }
    if (x.fl && (x.size == 4 || x.size == 8)) code = x.size == 4 ? "f4" : "f8";
    else if (x.api >= 0 && apis[(size_t)x.api].prio >= 2 && !textual(apis[(size_t)x.api].code)) code = apis[(size_t)x.api].code, type = apis[(size_t)x.api].name;
    else if ((x.size == 1 && x.ch) || (x.size == 2 && x.wc)) code = x.size == 1 ? "c1" : "w2";
  }
  // Parametredeki adres çağrıdan sonra da kalıyor mu? (belleğe yazılıyor, döndürülüyor ya da saklayan birine veriliyor)
  void retained(Signature& g) {
    std::vector<int> par(f.vars.size(), -1);
    for (size_t i = 0; i < f.paramVars.size() && i < g.params.size(); i++) {
      g.params[i].keeps = false;
      if (g.params[i].size == ps && !g.params[i].isFloat) par[(size_t)f.paramVars[i]] = (int)i;
    }
    // Parametreden türeyen işaretçiler
    std::vector<std::set<int>> from(f.vars.size());
    for (size_t v = 0; v < par.size(); v++)
      if (par[v] >= 0) from[v].insert(par[v]);
    std::function<void(E, std::set<int>&)> value = [&](E e, std::set<int>& s) {
      switch (e->op) {
        case Op::Var: s.insert(from[(size_t)e->var].begin(), from[(size_t)e->var].end()); return;
        case Op::Load: case Op::Call: case Op::Eq: case Op::Ne: case Op::ULt: case Op::ULe: case Op::SLt: case Op::SLe: return;
        case Op::Sub: value(e->k[0], s); return;
        default:
          for (u32 i = 0; i < e->n; i++) value(e->k[i], s);
      }
    };
    for (bool ch = true; ch;) {
      ch = false;
      for (auto& b : f.bl)
        for (Stmt* s : b.st)
          if (!s->dead && s->dst >= 0 && s->e->size == ps) {
            auto& to = from[(size_t)s->dst];
            const size_t n0 = to.size();
            value(s->e, to);
            ch |= to.size() != n0;
          }
    }
    auto keep = [&](E e) {
      std::set<int> s;
      value(e, s);
      for (int i : s) g.params[(size_t)i].keeps = true;
    };
    auto calls = [&](E top) {
      walk(top, [&](E e) {
        if (!e->is(Op::Call)) return;
        const CallInfo& c = *e->call;
        for (u32 i = c.indirect; i < e->n; i++) {
          const size_t k = i - c.indirect;
          if (e->k[i]->size == ps && (k >= c.sig.params.size() || c.sig.params[k].keeps)) keep(e->k[i]);
        }
      });
    };
    for (auto& b : f.bl) {
      for (Stmt* s : b.st) {
        if (s->dead) continue;
        calls(s->e), calls(s->addr);
        if (s->k == Stmt::Store && s->e->size == ps) keep(s->e);
      }
      calls(b.cond);
      if (b.term == Term::Ret && b.cond && b.cond->is(Op::Tuple)) {
        for (u32 i = 0; i < b.cond->n; i++)
          if (b.cond->k[i]->size == ps) keep(b.cond->k[i]);
      } else if (b.term == Term::Ret && b.cond && b.cond->size == ps) {
        keep(b.cond);
      }
    }
  }
  // İşaretçi parametresinin gösterdiği yerden en çok kaç bayt okunup yazılıyor? Saklanıyorsa / hesaba giriyorsa -1
  void extents(Signature& g) {
    std::unordered_map<int, int> idx;
    std::vector<i64> ext(g.params.size(), 0);
    for (size_t i = 0; i < f.paramVars.size() && i < g.params.size(); i++)
      if (g.params[i].size == ps && !g.params[i].isFloat) idx[f.paramVars[i]] = (int)i;
    if (idx.empty()) return;
    auto bad = [&](int v) {
      if (auto it = idx.find(v); it != idx.end()) ext[(size_t)it->second] = -1;
    };
    auto use = [&](int v, i64 end) {
      if (auto it = idx.find(v); it != idx.end())
        if (i64& x = ext[(size_t)it->second]; x >= 0) x = end > 0 && end < 1 << 20 ? std::max(x, end) : -1;
    };
    std::function<void(E)> scan;
    auto address = [&](E a, i64 size) {  // size -1: sınırı bilinmeyen kullanım
      std::vector<std::pair<E, i64>> tm;
      i64 c = 0;
      flattenAddr(a, 1, tm, c);
      if (ps == 4) c = (i32)c;
      if (tm.size() == 1 && tm[0].second == 1 && tm[0].first->is(Op::Var) && c >= 0) {
        size < 0 ? bad(tm[0].first->var) : use(tm[0].first->var, c + size);
        return;
      }
      scan(a);
    };
    scan = [&](E e) {
      if (!e) return;
      switch (e->op) {
        case Op::Var: bad(e->var); return;
        case Op::Load: address(e->k[0], e->size); return;
        case Op::Eq: case Op::Ne:
          if (e->k[1]->isC(0) && e->k[0]->is(Op::Var)) return;
          break;
        case Op::Call:
          for (u32 i = 0; i < e->n; i++) {
            const size_t k = i - e->call->indirect;
            if (i >= (e->call->indirect ? 1u : 0u) && k < e->call->sig.params.size() && e->k[i]->size == ps) {
              const i32 x = e->call->sig.params[k].extent;
              address(e->k[i], x > 0 ? x : -1);
            } else {
              scan(e->k[i]);
            }
          }
          return;
        default: break;
      }
      for (u32 i = 0; i < e->n; i++) scan(e->k[i]);
    };
    for (auto& b : f.bl) {
      for (Stmt* s : b.st) {
        if (s->dead) continue;
        scan(s->e);
        if (s->k == Stmt::Store) address(s->addr, s->e->size);
        if (s->dst >= 0) bad(s->dst);
      }
      scan(b.cond);
    }
    for (size_t i = 0; i < ext.size(); i++) g.params[i].extent = (i32)ext[i];
  }
  void learn(Learned& l) {
    l.sig = f.sig;
    if (!l.sig.known) {
      for (size_t i = 0; i < f.paramVars.size() && i < l.sig.params.size(); i++) {
        ParamInfo& p = l.sig.params[i];
        const int v = varNode[(size_t)f.paramVars[i]];
        if (p.code == "pv" || (p.size == 16 && p.type.starts_with("__m"))) p.code.clear(), p.type.clear();  // önceki turda daha azı biliniyor olabilir
        codeFor(v, p.code, p.type);
        if (const N& x = at(v); x.ptr && x.obj >= 0) {
          const O& ob = oat(x.obj);
          p.array = !ob.steps.empty() || !ob.ix.empty();
        }
      }
      extents(l.sig);
      retained(l.sig);
      if (l.sig.retSize == 16 && l.sig.retType.starts_with("__m")) l.sig.retCode.clear();
      if (l.sig.retSize) codeFor(retNode, l.sig.retCode, l.sig.retType);
      for (size_t i = 0; i < l.sig.more.size() && i < moreNode.size(); i++) codeFor(moreNode[i], l.sig.more[i].code, l.sig.more[i].type);
    }
    auto callback = [&](u64 va, const std::string& type) {
      if (const int k = f.P.functionIndex(va); k >= 0 && !type.empty()) l.callbacks.push_back({va, type});
    };
    for (auto& b : f.bl)
      for (Stmt* s : b.st)
        if (!s->dead && s->k == Stmt::Store && s->e->isC() && s->e->size == ps && f.P.functionIndex(s->e->val) >= 0) {
          const N& x = at(access(s->addr, ps));
          if (x.api >= 0 && apis[(size_t)x.api].code == "pf") callback(s->e->val, apis[(size_t)x.api].name);
        }
    auto look = [&](E top) {
      walk(top, [&](E e) {
        if (!e->is(Op::Call)) return;
        const CallInfo& c = *e->call;
        for (u32 i = c.indirect; i < e->n && i - c.indirect < c.sig.params.size(); i++)
          if (const ParamInfo& p = c.sig.params[i - c.indirect]; p.code == "pf" && e->k[i]->isC()) callback(e->k[i]->val, p.type);
        if (c.table) l.tables.push_back({c.at, c.table, c.step});
        if (!f.C) return;
        if (c.indirect && e->k[0]->is(Op::Load) && e->k[0]->size == ps) {
          Ref r;
          if (refer(e->k[0]->k[0], true, r) && r.idx.empty() && r.off >= 0 && r.off % ps == 0)
            if (const O& vt = oat(r.obj); vt.vtCls >= 0) l.virt.push_back({c.at, vt.vtCls, vt.vtNo, (int)(r.off / ps)});
        }
        if (c.func)
          for (u32 i = 0; i < e->n && i < c.sig.params.size(); i++) {
            if (e->k[i]->size != ps || (e->k[i]->isC() && e->k[i]->val == 0)) continue;
            const int q = visit(e->k[i]);
            const int ob = q >= 0 && at(q).obj >= 0 ? at(q).obj : -1;
            if (q >= 0 && at(q).ptr && ob >= 0 && oat(ob).cls >= 0) {
              l.args.push_back({c.func, (int)i, oat(ob).cls});
            } else if (e->k[i]->is(Op::Stack) || (e->k[i]->isC() && f.P.stringAt(e->k[i]->val)) ||
                       (q >= 0 && at(q).api >= 0 && apis[(size_t)at(q).api].code != "pv") ||
                       (ob >= 0 && (!oat(ob).api.empty() || !oat(ob).f.empty() || !oat(ob).ix.empty() || !oat(ob).steps.empty())) ||
                       (q >= 0 && !at(q).ptr && ob < 0 && !e->k[i]->is(Op::Var))) {
              l.args.push_back({c.func, (int)i, -1});
            }
          }
      });
    };
    for (auto& b : f.bl) {
      for (Stmt* s : b.st)
        if (!s->dead) look(s->e), look(s->addr);
      look(b.cond);
    }
  }
};

u64 Types::globalBase(u64 va) const {
  if (u64 b = va; f.ov->globalAt(va, &b)) return b;
  auto it = im->merged.find(va);
  return it == im->merged.end() ? va : it->second;
}

Types::Types(Func& fn) : f(fn) {
  const int ps = fn.ps;
  t.resize(Count);
  auto in = [&](int i, int size, u8 sg) { t[(size_t)i].k = CType::Int, t[(size_t)i].size = size, t[(size_t)i].sg = sg; };
  t[VoidT].k = CType::Void;
  in(I1, 1, CType::Signed), in(I2, 2, CType::Signed), in(I4, 4, CType::Signed), in(I8, 8, CType::Signed);
  in(U1, 1, CType::Unsigned), in(U2, 2, CType::Unsigned), in(U4, 4, CType::Unsigned), in(U8, 8, CType::Unsigned);
  in(CharT, 1, CType::Char), in(WCharT, 2, CType::WChar), in(BoolT, 1, CType::Bool);
  t[F4].k = t[F8].k = CType::Float, t[F4].size = 4, t[F8].size = 8;
  for (int i = V16; i <= V32D; i++) t[(size_t)i].k = CType::Vec, t[(size_t)i].size = i < V32 ? 16 : 32, t[(size_t)i].sg = (u8)((i - V16) % 3);
  for (int i : {VoidP, CharP, WCharP, FuncP}) t[(size_t)i].k = CType::Ptr, t[(size_t)i].size = ps;
  t[VoidP].to = VoidT, t[CharP].to = CharT, t[WCharP].to = WCharT, t[FuncP].to = FuncT;
  t[FuncT].k = CType::Func;
  im = std::make_unique<Impl>(*this);
}
Types::~Types() = default;

void Types::solve() { im->run(); }
void Types::learn(Learned& l) { im->learn(l); }

int Types::ptrTo(int e) {
  if (e == VoidT) return VoidP;
  if (e == CharT) return CharP;
  if (e == WCharT) return WCharP;
  for (size_t i = Count; i < t.size(); i++)
    if (t[i].k == CType::Ptr && t[i].to == e && t[i].name.empty()) return (int)i;
  CType c;
  c.k = CType::Ptr, c.size = f.ps, c.to = e;
  t.push_back(c);
  return (int)t.size() - 1;
}
int Types::arrayOf(int e, u32 n) {
  for (size_t i = Count; i < t.size(); i++)
    if (t[i].k == CType::Array && t[i].to == e && t[i].count == n) return (int)i;
  CType c;
  c.k = CType::Array, c.to = e, c.count = n, c.size = (int)(n * (u32)sizeOf(e));
  t.push_back(c);
  return (int)t.size() - 1;
}

int Types::fromCode(const std::string& code, const std::string& name) {
  if (code.empty()) return I4;
  int r = VoidT;
  switch (code[0]) {
    case 'v': return VoidT;
    case 'c': return CharT;
    case 'w': return WCharT;
    case 'f': return code == "f4" ? F4 : F8;
    case 'i': case 'u': r = intType(ApiParam::sizeOfCode(code, f.x64), code[0] == 'u'); break;
    case 'b': r = code == "b1" ? BoolT : I4; break;
    case 'h': r = VoidP; break;
    case 'p': {
      if (code == "pf") { r = FuncP; break; }
      if (code == "pv") return VoidP;
      if (code == "pc1") return CharP;
      if (code == "pw2") return WCharP;
      if (const size_t m = name.find("__m128"); code == "pz16" && m != name.npos) return ptrTo(fromCode("z16", name.substr(m, name.find_first_of(" *", m) - m)));
      r = code[1] == 'z' ? (int)VoidP : ptrTo(fromCode(code.substr(1), ""));
      break;
    }
    default: {
      if (isVector(code, name)) return vecType(16, name.ends_with('d') ? 'd' : name.ends_with('i') ? 'i' : 's');
      CType c;
      c.k = CType::Struct, c.size = ApiParam::sizeOfCode(code, f.x64), c.st = (int)structs.size();
      StructDef d;
      d.name = name, d.size = c.size, d.known = true;
      structs.push_back(d);
      t.push_back(c);
      return (int)t.size() - 1;
    }
  }
  std::string base = name;  // "unsigned short*" de kendi adımızla yazılır
  while (!base.empty() && (base.back() == '*' || base.back() == ' ')) base.pop_back();
  static const std::unordered_set<std::string> plain = {"int", "unsigned int", "unsigned", "long", "short", "signed", "__int64", "unsigned __int64", "long long", "unsigned long long", "unsigned long", "unsigned short", "unsigned char", "char", "INT", "bool", "long double", "signed char", "short int", "long int", "wchar_t", "char8_t", "char16_t", "char32_t"};
  if (name.empty() || plain.count(base) || name.find("const") != name.npos || text(r) == name) return r;  // "double" zaten böyle yazılıyor
  for (size_t i = Count; i < t.size(); i++)
    if (t[i].name == name && t[i].size == sizeOf(r)) return (int)i;
  CType c = t[(size_t)r];
  c.name = name;
  t.push_back(c);
  return (int)t.size() - 1;
}

std::string Types::codeOf(int ty) const {
  const CType& c = t[(size_t)ty];
  switch (c.k) {
    case CType::Void: return "v";
    case CType::Int:
      if (c.sg == CType::Char) return "c1";
      if (c.sg == CType::WChar) return "w2";
      if (c.sg == CType::Bool) return "b1";
      return (c.sg == CType::Unsigned ? "u" : "i") + std::to_string(c.size);
    case CType::Float: return c.size == 4 ? "f4" : "f8";
    case CType::Ptr: {
      if (c.to == FuncT) return "pf";
      const CType& e = t[(size_t)c.to];
      if (e.k == CType::Int || e.k == CType::Float) return "p" + codeOf(c.to);
      return "pv";
    }
    default: return "";
  }
}

bool Types::same(int a, int b, int depth) const {
  if (a == b) return true;
  const CType &x = t[(size_t)a], &y = t[(size_t)b];
  if (x.k != y.k || (x.size != y.size && x.k != CType::Struct)) return false;
  switch (x.k) {
    case CType::Ptr: return depth > 3 || same(x.to, y.to, depth + 1);
    case CType::Struct: {
      auto link = [&](const CType& q) { const std::string& s = structs[(size_t)q.st].name; return s == "LIST_ENTRY" || s.find('@') != s.npos; };
      return x.st == y.st || (link(x) && link(y));
    }
    case CType::Array: return same(x.to, y.to, depth + 1);
    case CType::Int: return x.sg == y.sg;
    case CType::Vec: return x.sg == y.sg;
    default: return true;
  }
}

int Types::globalType(u64 va) {
  if (auto it = im->globType.find(va); it != im->globType.end()) return it->second;
  int r = -1;
  if (auto u = f.ov->globals.find(va); u != f.ov->globals.end() && u->second.ok) r = im->userType(u->second.t);
  if (auto it = im->globObj.find(va); r < 0 && it != im->globObj.end()) {
    const int e = im->pointee(it->second);
    const auto& x = im->oat(it->second);
    if (e != VoidT) r = (!x.steps.empty() || !x.ix.empty() || x.arr) && sizeOf(e) > 0 ? arrayOf(e, 0) : e;
  }
  return im->globType[va] = r;
}
int Types::region(i64 off) const { return im->regionAt(off); }
int Types::regionOf(E s, i64 c) const { return im->regionOf(s, c); }

AddrParts Types::split(E a) const {
  AddrParts r;
  std::vector<std::pair<E, i64>> tm;
  i64 c = 0;
  flattenAddr(a, 1, tm, c);
  if (f.ps == 4) c = (i32)c;
  const u64 uc = f.ps == 4 ? (u32)c : (u64)c;
  int st = -1;
  for (size_t i = 0; i < tm.size(); i++)
    if (tm[i].first->is(Op::Stack) && tm[i].second == 1) st = (int)i;
  if (st >= 0) {
    r.kind = AddrParts::Stack;
    r.off = (i64)tm[(size_t)st].first->val + c;
    r.reg = regionOf(tm[(size_t)st].first, c);
    tm.erase(tm.begin() + st);
    r.idx = std::move(tm);
    return r;
  }
  if (f.I.contains(uc) && uc >= f.I.base + 0x1000) {
    r.kind = AddrParts::Global, r.off = (i64)uc;
    r.idx = std::move(tm);
    return r;
  }
  int best = -1, score = -1000;
  for (size_t i = 0; i < tm.size(); i++) {
    E e = tm[i].first;
    if (tm[i].second != 1 || e->size != f.ps) continue;
    int s = e->is(Op::Var) ? (isPtr(var[(size_t)e->var]) ? 50 : f.vars[(size_t)e->var].kind == VK::Param ? 12 : 10) : e->is(Op::Load) ? 11 : e->is(Op::Call) ? 12 : e->is(Op::ZExt) || e->is(Op::SExt) ? -50 : e->is(Op::Intrin) ? 6 : -10;
    if (s > score) score = s, best = (int)i;
  }
  if (best < 0) return r;
  r.kind = AddrParts::Ptr;
  r.base = tm[(size_t)best].first, r.off = c;
  tm.erase(tm.begin() + best);
  r.idx = std::move(tm);
  return r;
}

std::string sanitize(const std::string& s) {
  std::string o;
  for (char c : s) o += isalnum((unsigned char)c) || c == '_' ? c : '_';
  if (o.empty() || isdigit((unsigned char)o[0])) o = "_" + o;
  return o;
}

std::string Types::text(int ty, const std::string& name) const {
  const CType& c = t[(size_t)ty];
  auto with = [&](const std::string& s) { return name.empty() ? s : s + (name[0] == '*' ? "" : " ") + name; };
  if (const size_t k = c.name.find("(*)"); k != c.name.npos && !name.empty()) return c.name.substr(0, k + 2) + name + c.name.substr(k + 2);  // int (*ad)(HWND)
  if (!c.name.empty()) {
    if (!cnames || c.name.find_first_of(":<`") == c.name.npos) return with(c.name);
    std::string_view s = c.name;  // "const std::bad_exception*"
    const bool fixed = s.starts_with("const ");
    if (fixed) s.remove_prefix(6);
    const size_t n = s.find_last_not_of("* &") + 1;
    const std::string plain = sanitize(std::string(s.substr(0, n)));
    int in = ty;
    while (t[(size_t)in].k == CType::Ptr) in = t[(size_t)in].to;
    opaque.emplace(plain, t[(size_t)in].k != CType::Int ? "" : t[(size_t)in].size == 1 ? "uint8_t" : t[(size_t)in].size == 2 ? "uint16_t" : t[(size_t)in].size == 8 ? "int64_t" : "int");
    return with((fixed ? "const " : "") + plain + std::string(std::count(s.begin() + (std::ptrdiff_t)n, s.end(), '*'), '*'));
  }
  switch (c.k) {
    case CType::Void: return with("void");
    case CType::Int:
      switch (c.sg) {
        case CType::Char: return with("char");
        case CType::WChar: return with("wchar_t");
        case CType::Bool: return with("bool");
        case CType::Unsigned: return with(c.size == 1 ? "uint8_t" : c.size == 2 ? "uint16_t" : c.size == 4 ? "uint32_t" : "uint64_t");
        default: return with(c.size == 1 ? "int8_t" : c.size == 2 ? "int16_t" : c.size == 4 ? "int" : "int64_t");
      }
    case CType::Float: return with(c.size == 4 ? "float" : "double");
    case CType::Vec: return with(std::string(c.size == 32 ? "__m256" : "__m128") + (c.sg == 1 ? "" : c.sg == 2 ? "d" : "i"));
    case CType::Struct: {
      const std::string& s = structs[(size_t)c.st].name;
      if (s.find('@') != s.npos) return with("LIST_ENTRY");
      if (!cnames) return with(s);
      const std::string plain = sanitize(s);
      opaque.emplace(plain, "");
      return with(plain);
    }
    case CType::Func: return with("void");
    case CType::Ptr:
      if (c.to == FuncT) return "void (*" + name + ")()";
      if (t[(size_t)c.to].k == CType::Array) return text(t[(size_t)c.to].to, "(*" + name + ")") + std::format("[{}]", t[(size_t)c.to].count);
      for (int q = c.to; t[(size_t)q].k == CType::Ptr && t[(size_t)q].name.empty(); q = t[(size_t)q].to)
        if (t[(size_t)q].to == FuncT) return text(c.to, "*" + name);  // void (**tablo)()
      return text(c.to) + "*" + (name.empty() ? "" : " " + name);
    case CType::Array: return text(c.to, name) + (c.count ? std::format("[{}]", c.count) : "[]");
  }
  return with("int");
}

}  // namespace nester::ir
