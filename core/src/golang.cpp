#include "golang.h"

#include <mutex>

namespace nester::go {
using namespace x86;

namespace {
using Type = BuildInfo::GoType;

Helper byName(std::string_view n) {
  if (!n.starts_with("runtime.")) return Helper::None;
  n.remove_prefix(8);
  if (n.starts_with("morestack")) return Helper::GoStack;
  if (n.starts_with("gcWriteBarrier") || n == "wbZero" || n == "wbMove") return Helper::GoBarrier;
  for (const char* s : {"panicIndex", "panicSlice", "goPanicIndex", "goPanicSlice", "panicBounds", "panicunsafe"})
    if (n.starts_with(s)) return Helper::GoCheck;
  if (n == "panicdivide" || n == "panicshift" || n == "panicwrap" || n == "panicoverflow") return Helper::GoCheck;
  if (n == "duffzero") return Helper::GoZero;
  if (n == "duffcopy") return Helper::GoCopy;
  return Helper::None;
}

// Tip kayıtlarından Windows yapılarıyla aynı biçimde yapılar. Metin, dilim ve arayüz alanları parçalarına ayrılır.
class Types final : public DebugInfo {
 public:
  Types(std::shared_ptr<const BuildInfo> b, bool x64) : B(std::move(b)), ps(x64 ? 8 : 4) {
    std::unordered_map<std::string_view, const Type*> first;
    for (auto& t : B->goTypes) {
      const bool parts = t.kind == 20 || t.kind == 23 || t.kind == 24;  // arayüz, dilim, metin: göstericisi parçalarına götürür
      if ((t.kind != 25 || t.fields.empty() || !t.size) && !parts) continue;
      auto [it, fresh] = first.try_emplace(t.name, &t);
      std::string n = t.name;
      // Adı "struct { ... }" olanlar ve başka paketteki aynı adlılar adresiyle ayrılır
      if (n.starts_with("struct {")) n = std::format("struct_{:X}", t.va);
      else if (!fresh) n += std::format("_{:X}", t.va);
      names[t.va] = n, byName_[n] = &t;
      // Fonksiyon adlarında paketin tam yolu yazar: "github.com/x/y.T"
      if (const size_t dot = t.name.rfind('.', t.name.find('[')); !t.package.empty() && dot != t.name.npos) byPath[t.package + t.name.substr(dot)] = t.va;
    }
  }
  std::string path(const std::string& full) const {
    auto it = byPath.find(full);
    if (it != byPath.end()) return name(it->second);
    auto q = byName_.find(full);
    return q == byName_.end() ? "" : q->first;
  }
  std::string name(u64 va) const {
    auto it = names.find(va);
    return it == names.end() ? "" : it->second;
  }
  const ApiStruct* structure(std::string_view n) const override {
    auto it = byName_.find(std::string(n));
    if (it == byName_.end()) return nullptr;
    std::lock_guard lk(m);
    auto& slot = made[it->second];
    if (!slot) {
      slot = std::make_unique<ApiStruct>();
      slot->name = it->first;
      slot->size[0] = slot->size[1] = it->second->size;
      visits_ = 20000;
      add(*slot, *it->second, 0, "", 0);
    }
    return slot.get();
  }
  // Tek yazmaca sığan tipin kodu ve adı
  std::pair<std::string, std::string> code(u64 va, int depth = 0) const {
    const Type* t = B->goType(va);
    if (!t) return {"pv", ""};
    switch (t->kind) {
      case 1: return {"b1", "bool"};
      case 2: return {ps == 8 ? "i8" : "i4", ""};
      case 3: return {"i1", ""};
      case 4: return {"i2", ""};
      case 5: return {"i4", ""};
      case 6: return {"i8", ""};
      case 7: case 12: return {ps == 8 ? "u8" : "u4", ""};
      case 8: return {"u1", ""};
      case 9: return {"u2", ""};
      case 10: return {"u4", ""};
      case 11: return {"u8", ""};
      case 13: return {"f4", ""};
      case 14: return {"f8", ""};
      case 22: return pointer(t->elem, depth);
      default: return {"pv", ""};
    }
  }
  // Bu tipi gösteren göstericinin kodu ve adı
  std::pair<std::string, std::string> pointer(u64 va, int depth = 0) const {
    const Type* e = B->goType(va);
    if (!e) return {"pv", ""};
    if (e->kind == 25 || e->kind == 20 || e->kind == 23 || e->kind == 24) {
      const std::string n = name(e->va);
      return n.empty() ? std::pair<std::string, std::string>{"pv", ""} : std::pair<std::string, std::string>{"pz", n + "*"};
    }
    if (e->kind == 22 || e->kind == 21 || e->kind == 18 || e->kind == 19) return {"ppv", ""};
    if (depth < 2 && e->kind >= 1 && e->kind <= 14) return {"p" + code(e->va, depth + 1).first, ""};
    return {"pv", ""};
  }

 private:
  void put(ApiStruct& s, std::string c, std::string type, std::string n, i64 off, u32 size, bool array = false) const {
    ApiField q;
    q.code = std::move(c), q.type = std::move(type), q.name = std::move(n), q.array = array;
    q.off[0] = q.off[1] = (i32)off, q.size[0] = q.size[1] = size;
    s.f.push_back(std::move(q));
  }
  void add(ApiStruct& s, const Type& t, i64 base, const std::string& pre, int depth) const {
    if (t.kind != 25) return one(s, &t, base, "", depth);
    for (auto& f : t.fields) one(s, B->goType(f.type), base + f.off, pre + (f.name == "_" ? std::format("bos_{:X}", base + f.off) : f.name), depth);
  }
  // Tek alan; adsızsa (metnin, dilimin kendisi) yalnız parçaların adı yazılır
  void one(ApiStruct& s, const Type* q, i64 at, const std::string& n, int depth) const {
    if (!q || !q->size || s.f.size() > 400 || visits_ <= 0) return;
    visits_--;
    auto part = [&](const char* p) { return n.empty() ? std::string(p) : n + "." + p; };
    switch (q->kind) {
      case 25:
        if (depth < 5) add(s, *q, at, n.empty() ? n : n + ".", depth + 1);
        break;
      case 24: put(s, "pc1", "", part("ptr"), at, ps), put(s, "in", "", part("len"), at + ps, ps); break;
      case 23: {
        auto [c, ty] = pointer(q->elem);
        put(s, c, ty, part("ptr"), at, ps), put(s, "in", "", part("len"), at + ps, ps), put(s, "in", "", part("cap"), at + 2 * ps, ps);
        break;
      }
      case 20: put(s, "pv", "", part("tab"), at, ps), put(s, "pv", "", part("data"), at + ps, ps); break;
      case 15: put(s, "f4", "", part("re"), at, 4), put(s, "f4", "", part("im"), at + 4, 4); break;
      case 16: put(s, "f8", "", part("re"), at, 8), put(s, "f8", "", part("im"), at + 8, 8); break;
      case 17: {
        const Type* e = B->goType(q->elem);
        if (e && ((e->kind >= 1 && e->kind <= 14) || e->kind == 22)) put(s, e->kind == 22 ? "pv" : code(e->va).first, "", n, at, q->size, true);
        else put(s, "u1", "", n, at, q->size, true);
        break;
      }
      default: {
        auto [c, ty] = code(q->va);
        put(s, c, ty, n, at, q->size);
      }
    }
  }
  std::shared_ptr<const BuildInfo> B;
  const u32 ps;
  std::unordered_map<u64, std::string> names;
  std::unordered_map<std::string, u64> byPath;
  std::unordered_map<std::string, const Type*> byName_;
  mutable std::mutex m;
  mutable int visits_ = 0;  // hiç yer tutmayan alanlar iç içe geçince adım sayısı üstel büyür
  mutable std::unordered_map<const Type*, std::unique_ptr<ApiStruct>> made;
};

struct Slot {
  int reg = 0;
  u8 size = 8;
  bool flt = false;
  std::string code, type, name;
};
struct Regs {
  int i = 0, f = 0;
  int steps = 0;  // yazmaç tüketmeyen boş alanlar iç içe geçince adım sayısı üstel büyür
};

// Tipi yazmaçlara dağıtır; sığmazsa değerin tamamı yığında geçer (false)
bool place(const BuildInfo& B, const Types* T, u64 va, Regs& r, std::vector<Slot>& out, const std::string& name, int depth = 0) {
  const Type* t = B.goType(va);
  if (!t || depth > 8 || ++r.steps > 1000) return false;
  auto num = [&](std::string code, std::string type, u8 size, const std::string& n) {
    if (r.i >= 9) return false;
    out.push_back({kInt[r.i++], size, false, std::move(code), std::move(type), n});
    return true;
  };
  auto flt = [&](u8 size, const std::string& n) {
    if (r.f >= kFloats) return false;
    out.push_back({16 + r.f++, size, true, size == 4 ? "f4" : "f8", "", n});
    return true;
  };
  switch (t->kind) {
    case 13: case 14: return flt((u8)t->size, name);
    case 15: case 16: return flt((u8)(t->size / 2), name + "_re") && flt((u8)(t->size / 2), name + "_im");
    case 17:
      if (!t->count) return true;
      return t->count == 1 && place(B, T, t->elem, r, out, name, depth + 1);
    case 20: return num("pv", "", 8, name + "_tab") && num("pv", "", 8, name);
    case 23: {
      auto [c, ty] = T ? T->pointer(t->elem) : std::pair<std::string, std::string>{"pv", ""};
      return num(c, ty, 8, name) && num("in", "", 8, name + "_len") && num("in", "", 8, name + "_cap");
    }
    case 24: return num("pc1", "", 8, name) && num("in", "", 8, name + "_len");
    case 25:
      for (auto& f : t->fields)
        if (!place(B, T, f.type, r, out, name + "_" + f.name, depth + 1)) return false;
      return true;
    default: {
      auto [c, ty] = T ? T->code(va) : std::pair<std::string, std::string>{"pv", ""};
      return num(c, ty, (u8)std::clamp<u32>(t->size, 1, 8), name);
    }
  }
}

std::string shortType(const BuildInfo& B, u64 va) {
  const Type* t = B.goType(va);
  return t ? t->name : "?";
}
}  // namespace

bool pieces(const Program& p, u64 func, std::vector<Piece>& out, bool& all) {
  out.clear(), all = true;
  const BuildInfo::Symbol* s = p.build->symbol(func);
  if (!s || !s->func || !s->argInfo) return false;
  const Image& I = *p.img;
  int depth = 0, no = 0;
  size_t first = 0;
  bool plain = true;  // iç içe olmayan bileşik değer
  for (u64 at = s->argInfo, end = at + 200; at < end;) {
    u8 b = 0, z = 0;
    if (!I.read(at++, b)) return false;
    if (b == 0xFF) break;
    if (b == 0xFE) {
      if (!depth++) first = out.size(), no++, plain = true;
      else plain = false;
    } else if (b == 0xFD) {
      if (!--depth)
        for (size_t i = first; i < out.size() && plain; i++) out[i].part = (u8)(i - first), out[i].parts = (u8)(out.size() - first);
    } else if (b == 0xFC || b == 0xFB) {
      all = plain = false;
      if (b == 0xFB && !depth) no++;
    } else {
      if (!I.read(at++, z)) return false;
      if (!depth) no++;
      out.push_back({b, z, (u8)std::min(no, 255), 0, 0});
    }
  }
  // Tür parametreli fonksiyonların ilk parametresi kayda yazılmaz: metotta alıcı, fonksiyonda tür sözlüğü.
  // Metotların sözlüğü alıcıdan sonra gelir
  const size_t open = s->name.find('['), close = s->name.rfind(']');
  const i32 gap = out.empty() ? s->args : out[0].off;
  if (open != s->name.npos && close != s->name.npos && gap > 0 && gap <= 72) {
    const bool method = close + 1 < s->name.size() && s->name.compare(close + 1, 5, ".func") != 0, shape = s->name.compare(open, 10, "[go.shape.") == 0;
    if (method && shape && !out.empty()) out[0].dict = true;
    for (auto& q : out) q.no++;
    const int words = (gap + 7) / 8;
    for (int k = 0; k < words; k++) out.insert(out.begin() + k, Piece{8 * k, 8, 1, (u8)(words > 1 ? k : 0), (u8)(words > 1 ? words : 0), !method && shape});
  }
  return true;
}

std::string receiverOf(const Program& p, u64 func) {
  const BuildInfo::Symbol* s = p.build->symbol(func);
  if (!s || !p.debug || s->assembly) return "";
  const std::string& n = s->name;
  const size_t a = n.find(".(*"), e = a == n.npos ? a : n.find(").", a);
  if (e == n.npos || n.find(".func", e) != n.npos || n.find('[') < e) return "";
  const std::string t = static_cast<const Types*>(p.debug.get())->path(n.substr(0, a + 1) + n.substr(a + 3, e - a - 3));
  return t.empty() ? "" : t + "*";
}

int typeArg(const Program& p, u64 func, bool& map) {
  map = false;
  const BuildInfo::Symbol* s = p.build->symbol(func);
  if (!s || !s->name.starts_with("runtime.")) return -1;
  const std::string_view n = std::string_view(s->name).substr(8);
  if (n == "newobject" || n == "newarray" || n == "makeslice" || n == "makeslice64" || n == "makeslicecopy" || n == "convT") return 0;
  if (n.starts_with("mallocgc")) return 1;
  if (n == "growslice") return 4;
  if (n.starts_with("mapaccess") || n.starts_with("mapassign")) return map = true, 0;
  return -1;
}
std::pair<std::string, std::string> pointerTo(const Program& p, u64 type, bool map) {
  const Type* t = p.debug ? p.build->goType(type) : nullptr;
  if (!t || (map && t->kind != 21)) return {};
  return static_cast<const Types*>(p.debug.get())->pointer(map ? t->elem : type);
}

Helper helperOf(const Program& p, u64 func) {
  if (p.build->lang != BuildInfo::Go) return Helper::None;
  const BuildInfo::Symbol* s = p.build->inside(func);
  return s && s->va != func ? byName(s->name) : Helper::None;
}

u32 duffBytes(const Program& p, u64 func) {
  Insn in;
  u32 n = 0;
  int g = 0;
  for (u64 a = func; g < 1200 && p.decode(a, in) && in.flow == Flow::Next; a = in.next(), g++)
    if (in.nops == 2 && in.op[0].isMem() && in.op[1].isXmm() && in.op[0].base.cls == RC::Gpr && in.op[0].base.idx == RDI) n += in.op[0].size;
  return n;
}

std::vector<u8> paths(const Program& P, const Function& f) {
  const size_t n = f.blocks.size();
  std::vector<u8> r(n, Normal);
  if (!f.go || n < 2) return r;
  enum { NoTest, Taken, Next };  // hiç alınmayan yol
  std::vector<u8> test(n, NoTest), cond(n, 0), kind(n, Normal);
  for (size_t i = 0; i < n; i++) {
    Insn in;
    bool call = false, link = false;  // link: r12 = g'nin panik kaydı
    int flag = 0;
    for (u64 a = f.blocks[i].start; a < f.blocks[i].end && P.decode(a, in); a = in.next()) {
      if (in.flow == Flow::Call) {
        if (!call)
          if (const Function* g = P.functionAt(in.target())) {
            if (g->helper == (u8)Helper::GoStack) kind[i] = Hidden;
            else if (g->helper == (u8)Helper::GoCheck) kind[i] = Check;
          }
        call = true, flag = 0, link = false;
        continue;
      }
      if (in.flow == Flow::CondJump) {
        cond[i] = 1;
        if (flag && in.mn == I_jcc && (in.cc == 4 || in.cc == 5)) test[i] = (u8)(in.cc == 5 ? Taken : Next);
        break;
      }
      const RegSet w = regEffects(in, true).write;
      if (in.mn == I_cmp && in.op[0].absMem() && in.op[0].size == 4 && in.op[1].isImm() && !in.op[1].imm && P.goBarrier && (u64)in.op[0].imm == P.goBarrier) flag = 1;
      else if (in.mn == I_test && link && in.op[0].isGpr() && in.op[0].reg.idx == 12 && in.op[1].isGpr() && in.op[1].reg.idx == 12) flag = 1;
      else if (w & kFlagsBit) flag = 0;
      if (in.mn == I_mov && in.op[0].isGpr() && in.op[0].reg.idx == 12 && in.op[1].isMem() && in.op[1].base.cls == RC::Gpr && in.op[1].base.idx == kG && !in.op[1].index && in.op[1].disp == 0x20) link = true;
      else if (w & gprBit(12)) link = false;
    }
  }
  for (size_t k = 1; k < n; k++) {
    const auto& pred = f.blocks[k].pred;
    if (pred.empty()) continue;
    bool dead = true, all = true;
    for (u32 p : pred) {
      const auto& s = f.blocks[p].succ;
      dead &= s.size() == 2 && s[0] != s[1] && ((test[p] == Taken && s[0] == k) || (test[p] == Next && s[1] == k));
      all &= cond[p] != 0 && s.size() == 2;
    }
    if (dead) r[k] = Hidden;
    else if (kind[k] && all) r[k] = kind[k];
  }
  return r;
}

bool spills(const Program& P, const Function& f, const std::vector<u8>& paths, std::vector<Spill>& out) {
  out.clear();
  for (size_t k = 1; k < f.blocks.size(); k++) {
    if (paths[k] != Hidden) continue;
    Insn in;
    std::vector<Spill> v;
    for (u64 a = f.blocks[k].start; a < f.blocks[k].end && P.decode(a, in); a = in.next()) {
      if (in.flow == Flow::Call) {
        const Function* g = P.functionAt(in.target());
        if (!g || g->helper != (u8)Helper::GoStack) break;
        std::sort(v.begin(), v.end(), [](auto& x, auto& y) { return x.at < y.at; });
        out = std::move(v);
        return true;
      }
      const Operand &d = in.op[0], &s = in.op[1];
      if (in.nops == 2 && d.isMem() && d.base.cls == RC::Gpr && d.base.idx == RSP && !d.index && d.disp >= 8 && (s.isGpr() || s.isXmm()))
        v.push_back({(i32)d.disp, (u8)(s.isXmm() ? 16 + s.reg.idx : s.reg.idx), (u8)std::min<int>(d.size, 16)});
    }
  }
  return false;
}

void mark(Program& p) {
  const BuildInfo& B = *p.build;
  if (B.lang != BuildInfo::Go) return;
  const bool regs = p.img->x64 && B.goMinor >= 17;
  for (Function& f : p.funcs) {
    const BuildInfo::Symbol* s = B.symbol(f.va);
    if (!s || !s->func) s = B.inside(f.va);
    if (!s) continue;
    f.go = regs;
    if (regs) f.helper = (u8)byName(s->name);
  }
  // Yazma engelinin bayrağı: "cmp dword ptr [bayrak], 0 / jne" ardından runtime.gcWriteBarrier çağrısı
  if (regs) {
    std::unordered_map<u64, int> votes;
    for (const Function& f : p.funcs) {
      if (!f.go) continue;
      for (auto& b : f.blocks) {
        if (b.succ.size() != 2) continue;
        Insn in, last, prev;
        for (u64 a = b.start; a < b.end && p.decode(a, in); a = in.next()) prev = last, last = in;
        if (last.flow != Flow::CondJump || prev.mn != I_cmp || !prev.op[0].absMem() || prev.op[0].size != 4 || !prev.op[1].isImm() || prev.op[1].imm) continue;
        for (u32 k : b.succ)
          for (u64 a = f.blocks[k].start; a < f.blocks[k].end && p.decode(a, in); a = in.next())
            if (in.flow == Flow::Call) {
              const Function* g = p.functionAt(in.target());
              if (g && g->helper == (u8)Helper::GoBarrier) votes[(u64)prev.op[0].imm]++;
              break;
            }
      }
      if (votes.size() == 1 && votes.begin()->second > 200) break;
    }
    int best = 0;
    for (auto& [va, n] : votes)
      if (n > best) best = n, p.goBarrier = va;
    if (p.goBarrier) p.setAutoName(p.goBarrier, "runtime.writeBarrier");
  }
  size_t room = 64u << 20;  // hepsi aynı uzun adlı tipi gösterebilir
  for (auto& t : B.goTables) {
    const std::string n = "itab:" + shortType(B, t.type) + "," + shortType(B, t.iface);
    if (n.size() > room) break;
    room -= n.size(), p.setAutoName(t.va, n);
  }
  if (!B.goTypes.empty()) p.debug = std::make_shared<Types>(p.build, p.img->x64);
  for (auto& f : p.funcs)
    if (const std::string s = f.library ? "" : prototype(p, f.va); !s.empty() && s.size() <= room) {
      room -= s.size();
      const std::string old = p.note(f.va);
      p.setNote(f.va, old.empty() ? s : old + "; " + s);
    }
}

std::string prototype(const Program& p, u64 func) {
  const BuildInfo& B = *p.build;
  const BuildInfo::GoMethod* m = B.goMethod(func);
  const Type* t = m ? B.goType(m->type) : nullptr;
  if (!t) return "";
  auto list = [&](const std::vector<u64>& v, bool dots) {
    std::string s;
    for (size_t i = 0; i < v.size(); i++) {
      if (s.size() > 4000) return s + ", ...";
      std::string n = shortType(B, v[i]);
      if (dots && i + 1 == v.size() && n.starts_with("[]")) n = "..." + n.substr(2);
      s += (i ? ", " : "") + n;
    }
    return s;
  };
  std::string s = std::format("func ({}) {}({})", shortType(B, m->recv), m->name, list(t->in, t->variadic));
  if (t->out.size() == 1) s += " " + list(t->out, false);
  else if (!t->out.empty()) s += " (" + list(t->out, false) + ")";
  return s;
}

bool methodSignature(const Program& p, u64 func, Signature& g) {
  const BuildInfo& B = *p.build;
  const BuildInfo::GoMethod* m = B.goMethod(func);
  const Type* t = m ? B.goType(m->type) : nullptr;
  if (!t || !p.debug) return false;
  const Types* T = static_cast<const Types*>(p.debug.get());
  Regs r;
  std::vector<Slot> in;
  if (m->word) {  // arayüzdeki sözcük: işaretçi ya da işaretçi boyunda değer
    const Type* v = B.goType(m->recv);
    auto [c, ty] = v && v->kind == 22 ? T->code(m->recv) : std::pair<std::string, std::string>{"pv", ""};
    if (v && v->kind == 25 && !T->name(v->va).empty()) c = "pz", ty = T->name(v->va) + "*";
    in.push_back({kInt[r.i++], 8, false, c, ty, "this"});
  } else if (!place(B, T, m->recv, r, in, "this")) {
    return false;
  }
  for (size_t i = 0; i < t->in.size(); i++)
    if (!place(B, T, t->in[i], r, in, std::format("a{}", i + 1))) return false;  // bir kısmı yığında: koddan bulunur
  Regs q;
  std::vector<Slot> out;
  for (u64 x : t->out)
    if (!place(B, T, x, q, out, "")) return false;
  g = {};
  g.conv = 'g', g.known = true;
  for (auto& s : in) {
    ParamInfo x;
    x.kind = s.flt ? ParamInfo::Xmm : ParamInfo::Gpr;
    x.where = s.flt ? s.reg - 16 : s.reg;
    x.size = s.size, x.isFloat = s.flt, x.code = s.code, x.type = s.type, x.name = s.name;
    g.params.push_back(std::move(x));
  }
  for (size_t i = 0; i < out.size(); i++) {
    const Slot& s = out[i];
    if (!i) g.retSize = s.size, g.retFloat = s.flt, g.retCode = s.code, g.retType = s.type;
    else g.more.push_back({s.flt, (u8)(s.flt ? s.reg - 16 : s.reg), s.size, s.code, s.type});
  }
  return true;
}

}  // namespace nester::go
