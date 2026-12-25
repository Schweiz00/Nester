#include "nester/map.h"

#include <atomic>
#include <mutex>

#include "ir.h"

namespace nester {
using namespace x86;

const char* edgeKindName(EdgeKind k) {
  static const char* const n[] = {"çağırır", "oraya atlar", "sanal metot çağrısı", "tablodan çağrı", "parametre olarak verir", "adresini alır", "sanal tablosunda", "hata olursa"};
  return n[(size_t)k];
}
const char* funcKindName(FuncKind k) {
  static const char* const n[] = {"fonksiyon", "boş fonksiyon", "atlama", "sarmalayıcı", "sabit döndürür", "alan okur", "alan yazar", "kurucu", "yıkıcı", "sanal metot", "başlangıç kodu", "kitaplık"};
  return n[(size_t)k];
}

namespace {

// ---- API cümleleri ----
struct Task {
  u8 weight = 1;
  std::string text;
};
struct TaskDb {
  std::unordered_map<std::string, Task> m;
  TaskDb() {
    std::vector<u8> raw;
    std::string err;
    if (!readFile(moduleDir() + L"\\data\\gorevler.txt", raw, err)) return;
    std::string_view s((const char*)raw.data(), raw.size());
    while (!s.empty()) {
      const size_t e = std::min(s.find('\n'), s.size());
      std::string_view l = s.substr(0, e);
      s.remove_prefix(std::min(e + 1, s.size()));
      while (!l.empty() && (l.back() == '\r' || l.back() == ' ')) l.remove_suffix(1);
      if (l.empty() || l[0] == '#') continue;
      const size_t a = l.find('|'), b = l.find('|', a + 1);
      if (b == l.npos) continue;
      Task t;
      t.weight = (u8)std::clamp(l[a + 1] - '0', 0, 3);
      t.text = l.substr(b + 1);
      std::string_view n = l.substr(0, a);
      while (!n.empty()) {
        const size_t c = std::min(n.find(','), n.size());
        m.try_emplace(std::string(n.substr(0, c)), t);
        n.remove_prefix(std::min(c + 1, n.size()));
      }
    }
  }
  const Task* find(std::string_view n) const {
    for (std::string_view pre : {"__imp_", "_o_"})
      if (n.starts_with(pre)) n.remove_prefix(pre.size());
    auto get = [&](std::string_view q) -> const Task* {
      auto it = m.find(std::string(q));
      return it == m.end() ? nullptr : &it->second;
    };
    if (const Task* t = get(n)) return t;
    if (n.starts_with("Zw"))
      if (const Task* t = get("Nt" + std::string(n.substr(2)))) return t;
    if (n.size() > 3 && (n.back() == 'A' || n.back() == 'W')) return get(n.substr(0, n.size() - 1));
    return nullptr;
  }
};
const TaskDb& tasks() {
  static const TaskDb db;
  return db;
}

std::string clip(std::string s, size_t max) {
  if (s.size() <= max) return s;
  size_t k = max;
  while (k && ((u8)s[k] & 0xC0) == 0x80) k--;
  return s.substr(0, k) + "…";
}

// Argümanın cümlede görünecek hali; anlamlı bir değer değilse boş
std::string argText(const Program& p, const CallUse::Arg& a) {
  std::string_view t = a.text;
  if (t.starts_with('L')) t.remove_prefix(1);
  if (t.size() > 2 && t.front() == '"' && t.back() == '"') {
    std::string s;
    t = t.substr(1, t.size() - 2);
    for (size_t i = 0; i < t.size(); i++) {
      if (t[i] == '\\' && i + 1 < t.size()) {
        const char c = t[++i];
        if (c == 'n' || c == 'r' || c == 't') {  // satır sonu cümlede gereksiz
          if (!s.empty() && i + 1 < t.size() && s.back() != ' ') s += ' ';
          continue;
        }
        s += c;
      } else {
        s += t[i];
      }
    }
    while (!s.empty() && s.back() == ' ') s.pop_back();
    return s.empty() ? "" : "“" + clip(s, 80) + "”";
  }
  if (a.known && a.value > 0xFFFF)
    if (const int f = p.functionIndex(a.value); f >= 0) return p.functionName(p.funcs[(size_t)f]);
  if (a.text.empty() || a.text == "NULL" || a.text == "TRUE" || a.text == "FALSE") return "";
  if (a.text.size() >= 3 && a.text.front() == '\'' && a.text.back() == '\'') return a.text;
  if (std::isdigit((u8)a.text[0]) && a.known && a.text.find_first_not_of("0123456789xXabcdefABCDEF") == a.text.npos) return a.text;
  // HKEY_CURRENT_USER, GENERIC_READ | GENERIC_WRITE ...
  bool letter = false;
  for (char c : a.text) {
    if (c >= 'A' && c <= 'Z') letter = true;
    else if (!std::isdigit((u8)c) && c != '_' && c != ' ' && c != '|') return "";
  }
  return letter ? a.text : "";
}

struct Template {
  const Program& p;
  const CallUse& u;
  bool loud = false;

  std::string run(std::string_view t) {
    std::string r;
    for (size_t i = 0; i < t.size(); i++) {
      if (t[i] == '^') { loud = true; continue; }
      if (t[i] != '{') { r += t[i]; continue; }
      int d = 0;
      size_t e = i;
      for (; e < t.size(); e++) {
        if (t[e] == '{') d++;
        else if (t[e] == '}' && !--d) break;
      }
      r += cond(t.substr(i + 1, e - i - 1));
      i = e;
    }
    return r;
  }
  std::string cond(std::string_view t) {
    size_t k = 0;
    size_t n = 0;
    while (k < t.size() && std::isdigit((u8)t[k])) n = n * 10 + (size_t)(t[k++] - '0');
    const bool ch = k < t.size() && t[k] == 'c';
    k += ch;
    if (k >= t.size()) return "";
    const CallUse::Arg* a = n < u.args.size() ? &u.args[n] : nullptr;
    bool yes = false;
    std::string val;
    if (t[k] == '?') {
      const size_t c = t.find(':', k);
      if (c == t.npos) return "";
      std::string_view pats = t.substr(k + 1, c - k - 1);
      if (a) {
        while (!pats.empty()) {
          const size_t s = std::min(pats.find('/'), pats.size());
          const std::string_view q = pats.substr(0, s);
          if (!q.empty()) {
            if (std::isdigit((u8)q[0]) || q[0] == '-') yes |= a->text == q;
            else yes |= a->text.find(q) != a->text.npos || (q[0] == '\\' && a->text.find("\\" + std::string(q)) != a->text.npos);
          }
          pats.remove_prefix(std::min(s + 1, pats.size()));
        }
      }
      k = c;
    } else if (a) {
      val = argText(p, *a);
      if (ch && a->known && a->value > 32 && a->value < 127) val = std::string("'") + (char)a->value + "'";
      yes = !val.empty();
    }
    t.remove_prefix(k + 1);
    int d = 0;
    size_t bar = t.size();
    for (size_t i = 0; i < t.size(); i++) {
      if (t[i] == '{') d++;
      else if (t[i] == '}') d--;
      else if (t[i] == '|' && !d) { bar = i; break; }
    }
    const std::string_view part = yes ? t.substr(0, bar) : bar < t.size() ? t.substr(bar + 1) : std::string_view();
    std::string r = run(part);
    if (!val.empty())
      if (const size_t q = r.find('@'); q != r.npos) r.replace(q, 1, val);
    return r;
  }
};

std::string upperFirst(std::string s) {
  // Cümle bir adla başlıyorsa (sub_1400, isParcacigi) olduğu gibi kalır
  for (size_t i = 0; i < s.size() && s[i] != ' ' && s[i] != ','; i++)
    if (std::isdigit((u8)s[i]) || s[i] == '_' || s[i] == ':' || s[i] == '$' || (i && s[i] >= 'A' && s[i] <= 'Z')) return s;
  static const std::pair<const char*, const char*> tr[] = {{"i", "İ"}, {"ı", "I"}, {"ç", "Ç"}, {"ş", "Ş"}, {"ö", "Ö"}, {"ü", "Ü"}, {"ğ", "Ğ"}};
  for (auto& [a, b] : tr)
    if (s.starts_with(a)) return b + s.substr(strlen(a));
  if (!s.empty() && s[0] >= 'a' && s[0] <= 'z') s[0] = (char)(s[0] - 32);
  return s;
}
std::string joinAnd(const std::vector<std::string>& v) {
  std::string s;
  for (size_t i = 0; i < v.size(); i++) s += (i ? i + 1 == v.size() ? " ve " : ", " : "") + v[i];
  return s;
}

// Fonksiyonun gövdesindeki biçim: döngüler, xor'lar, yazmalar
struct Shape {
  bool xorStore = false;  // döngüde xor'layıp belleğe yazıyor
  bool mix = false;       // döngüde yazmadan karıştırıyor (özet, sağlama)
  bool digits = false;    // '0' çıkarıp 10 ile çarpıyor
};
Shape shapeOf(const Program& p, const Function& f, const FlowInfo& fi) {
  Shape r;
  struct L {
    bool xorR = false, xorM = false, store = false, load8 = false, rot = false, mul = false, shift = false, call = false, digit = false, ten = false, table = false;
    u32 insns = 0;
  };
  std::map<int, L> loops;
  for (size_t i = 0; i < f.blocks.size(); i++) {
    if (fi.loopHead[i] < 0) continue;
    L& l = loops[fi.loopHead[i]];
    Insn in;
    for (u64 a = f.blocks[i].start; a < f.blocks[i].end && p.decode(a, in); a = in.next()) {
      l.insns++;
      const Operand &d = in.op[0], &s = in.op[1];
      const bool mem = d.isMem() && (d.acc & AccW);
      switch (in.mn) {
        case I_xor:
          if (d.isMem()) l.xorM = true;
          else if (!(s.isReg() && s.reg == d.reg) && !(s.isImm() && (s.imm == -1 || s.imm == 1))) l.xorR = true;
          break;
        case I_pxor: case I_xorps: case I_vpxord: case I_vpxorq:
          if (!(s.isReg() && s.reg == d.reg)) l.xorR = true;
          break;
        case I_rol: case I_ror: case I_rorx: l.rot = true; break;
        case I_imul: case I_mul: l.mul = true; break;
        case I_shl: case I_shr: case I_sar: l.shift = true; break;
        case I_call: l.call = true; break;
        case I_lea:
          if (s.isMem() && s.index && s.scale == 4 && s.base == s.index) l.ten = true;
          if (s.disp == -48) l.digit = true;
          break;
        case I_sub:
          if (s.isImm() && s.imm == 48) l.digit = true;
          break;
        case I_add:
          if (s.isImm() && s.imm == -48) l.digit = true;
          break;
        case I_movzx: case I_movsx:
          if (s.isMem() && s.size == 1) l.load8 = true;
          break;
        default: break;
      }
      for (const Operand& o : in.op)
        if (o.isMem() && o.index && o.scale >= 4) l.table = true;
      if (mem && in.mn != I_cmp && in.mn != I_test && !(d.base.cls == RC::Gpr && (d.base.idx == RSP || d.base.idx == RBP) && !d.index)) l.store = true;
    }
  }
  for (auto& [h, l] : loops) {
    if (l.call || l.insns > 400) continue;
    if (l.xorM || (l.xorR && l.store)) r.xorStore = true;
    else if (!l.store && (l.xorR || l.rot) && (l.rot || l.mul || l.shift || l.table)) r.mix = true;
    else if (l.digit && l.load8) r.digits = true;
    else if (!l.store && l.load8 && l.mul && !l.ten) r.mix = true;
  }
  return r;
}
}  // namespace

Step describeCall(const Program& p, const CallUse& u) {
  Step s;
  s.at = u.at;
  s.api = u.name;
  s.tag = apiTag(u.name);
  const Task* t = tasks().find(u.name);
  if (!t) return s;
  Template e{p, u};
  s.text = e.run(t->text);
  s.weight = e.loud ? 3 : t->weight;
  // Boş kalan yerlerden doğan çift boşluklar
  std::string c;
  for (char ch : s.text)
    if (ch != ' ' || (!c.empty() && c.back() != ' ')) c += ch;
  while (!c.empty() && c.back() == ' ') c.pop_back();
  s.text = std::move(c);
  return s;
}

namespace {
struct MapBuilder {
  const Program& P;
  const Signatures& S;
  const ClassMap* C;
  FunctionMap& M;
  std::vector<Shape> shape;
  std::vector<std::string> single;  // gövde tek deyimse o deyim
  std::vector<u32> stmts;           // deyim sayısı
  std::vector<std::vector<MapEdge>> found;

  std::string nameOf(u32 i) const { return P.functionName(P.funcs[i]); }

  // Bir fonksiyonu C'ye çevirip çağrılarını, metinlerini ve biçimini okur
  void study(size_t i) {
    const Function& f = P.funcs[i];
    FuncInfo& r = M.info[i];
    const FlowInfo fi = flowInfo(f);
    r.loops = (u32)fi.loops;
    for (auto& b : f.blocks) r.branches += b.succ.size() > 1;
    if (fi.loops) shape[i] = shapeOf(P, f, fi);
    r.xorLoop = shape[i].xorStore, r.hashLoop = shape[i].mix;
    // Sanal ve tablo çağrıları
    if (f.indirectCall || !f.switches.empty()) {
      Insn in;
      for (auto& b : f.blocks)
        for (u64 a = b.start; a < b.end && P.decode(a, in); a = in.next()) {
          if (in.flow != Flow::Call && in.flow != Flow::Jump) continue;
          for (u64 t : S.targetsAt(a))
            if (const int k = P.functionIndex(t); k >= 0) found[i].push_back({(u32)i, (u32)k, C && C->ownerOf(t) >= 0 ? EdgeKind::Virtual : EdgeKind::Table, 1, a, {}});
        }
    }
    if (f.thunk) return;
    // Toplu çözümde sanal fonksiyon açılışı bekletmesin; kod sayfası gerekince tam süreyle yeniden çözer
    struct Budget {
      explicit Budget(bool on) { ir::devirtSeconds = on ? 15 : 0; }
      ~Budget() { ir::devirtSeconds = 0; }
    } budget(f.virt);
    Decompiled d = decompile(P, S, C, f);
    r.calls = std::move(d.calls);
    r.builtStrings = std::move(d.builtStrings);
    // Gövde: imzadan sonraki bildirimler atlanır
    size_t k = 0;
    while (k < d.lines.size() && !(d.lines[k].va == f.va && d.lines[k].text.ends_with(" {") && d.lines[k].text.find('(') != std::string::npos)) k++;
    if (k == d.lines.size()) return;
    r.proto = d.lines[k].text.substr(0, d.lines[k].text.size() - 2);
    size_t b = k + 1;
    for (size_t q = b; q < d.lines.size(); q++)
      if (d.lines[q].text.empty()) { b = q + 1; break; }
    for (; b < d.lines.size(); b++) {
      const CodeLine& l = d.lines[b];
      const size_t s = l.text.find_first_not_of(' ');
      if (s == std::string::npos || l.text.substr(s) == "}" || (!l.tokens.empty() && l.tokens[0].kind == Tok::Comment)) continue;
      r.lines++;
      if (l.text.back() == ';' && l.text.substr(s) != "return;") {
        if (!stmts[i]++) single[i] = l.text.substr(s);
      }
    }
  }

  void refsToStrings() {
    for (auto& x : P.xrefs) {
      if (x.kind == XrefKind::Pointer || x.kind == XrefKind::Call || x.kind == XrefKind::Jump) continue;
      const StringItem* s = P.stringAt(x.to);
      if (!s) continue;
      const int f = P.functionContaining(x.from);
      if (f < 0) continue;
      auto& v = M.info[(size_t)f].strings;
      const u32 k = (u32)(s - P.strings.data());
      if (std::find(v.begin(), v.end(), k) == v.end()) v.push_back(k);
    }
  }

  void edges() {
    // Doğrudan çağrılar ve alınan adresler
    for (auto& x : P.xrefs) {
      if (x.kind == XrefKind::Pointer || x.kind == XrefKind::Read || x.kind == XrefKind::Write) continue;
      const int t = P.functionIndex(x.to);
      if (t < 0) continue;
      const int f = P.functionContaining(x.from);
      if (f < 0 || (f == t && x.kind != XrefKind::Call)) continue;
      found[(size_t)f].push_back({(u32)f, (u32)t, x.kind == XrefKind::Call ? EdgeKind::Call : x.kind == XrefKind::Jump ? EdgeKind::Tail : EdgeKind::Address, 1, x.from, {}});
    }
    // İstisna blokları
    for (auto& b : P.eh) {
      if (b.inside) continue;
      const int f = P.functionIndex(b.func), k = P.functionIndex(b.handler);
      if (f >= 0 && k >= 0 && f != k) found[(size_t)f].push_back({(u32)f, (u32)k, EdgeKind::Handler, 1, b.begin ? b.begin : b.func, ehKindName(b.kind)});
    }
    // Sanal tablolar: kurucu tabloyu nesneye yazar, metotlar oradan çağrılabilir
    if (C)
      for (auto& c : C->classes)
        for (auto& t : c.vtables)
          for (auto& x : P.xrefsTo(t.va)) {
            const int f = P.functionContaining(x.from);
            if (f < 0) continue;
            for (u64 m : t.methods)
              if (const int k = P.functionIndex(m); k >= 0 && k != f) found[(size_t)f].push_back({(u32)f, (u32)k, EdgeKind::Slot, 1, x.from, c.name});
          }
    parallelFor(found.size(), [&](size_t i) {
      auto& v = found[i];
      // Baştan ve sondan iki adresle verilen fonksiyon tablosu: _initterm(ilk, son)
      for (auto& c : M.info[i].calls)
        if (c.args.size() == 2 && c.args[0].known && c.args[1].known && c.args[0].value < c.args[1].value && c.args[1].value - c.args[0].value <= 0x10000 && P.img->contains(c.args[0].value) && !P.img->isCode(c.args[0].value)) {
          const u64 z = (u64)P.img->ptrSize();
          std::vector<u32> t;
          bool ok = c.args[0].value % z == 0;
          for (u64 a = c.args[0].value; ok && a < c.args[1].value; a += z) {
            u64 q = 0;
            if (!P.img->readPtr(a, q)) ok = false;
            else if (q) {
              const int k = P.functionIndex(q);
              if (k < 0) ok = false;
              else t.push_back((u32)k);
            }
          }
          if (ok)
            for (u32 k : t) v.push_back({(u32)i, k, EdgeKind::Callback, 1, c.at, c.name.empty() ? P.label(c.func) : c.name});
        }
      // Parametre olarak verilen fonksiyonlar
      for (auto& c : M.info[i].calls)
        for (auto& a : c.args) {
          if (!a.known || a.value < P.img->base) continue;
          const int k = P.functionIndex(a.value);
          if (k < 0) continue;
          v.push_back({(u32)i, (u32)k, EdgeKind::Callback, 1, c.at, c.name.empty() ? P.label(c.func) : c.name});
        }
      // Aynı hedefe giden aynı türden kenarlar birleşir; ne için alındığı bilinen adres "adresini alır" diye ayrıca yazılmaz
      std::set<u32> given;
      for (auto& e : v)
        if (e.kind == EdgeKind::Callback) given.insert(e.to);
      std::erase_if(v, [&](const MapEdge& e) { return e.kind == EdgeKind::Address && given.count(e.to); });
      std::stable_sort(v.begin(), v.end(), [](const MapEdge& a, const MapEdge& b) { return std::tie(a.to, a.kind, a.at) < std::tie(b.to, b.kind, b.at); });
      std::vector<MapEdge> u;
      for (auto& e : v) {
        if (!u.empty() && u.back().to == e.to && u.back().kind == e.kind) u.back().count++;
        else u.push_back(e);
      }
      std::stable_sort(u.begin(), u.end(), [](const MapEdge& a, const MapEdge& b) { return a.at < b.at; });
      v = std::move(u);
    });
    for (auto& v : found)
      for (auto& e : v) M.edges.push_back(std::move(e));
  }

  void roots() {
    std::set<u32> seen;
    auto add = [&](u64 va, const std::string& why) {
      const int k = P.functionIndex(va);
      if (k >= 0 && seen.insert((u32)k).second) M.roots.push_back({(u32)k, why});
    };
    if (P.mainVa) add(P.mainVa, "programın ana fonksiyonu");
    for (u64 t : P.img->tlsCallbacks) add(t, "TLS geri çağrısı (programdan önce çalışır)");
    for (auto& e : P.img->exports)
      if (e.va) add(e.va, "dışa aktarılan fonksiyon");
    if (P.img->entry()) add(P.img->entry(), "giriş noktası");
  }

  // Başlangıç noktalarından uzaklık. Giriş kodu en sona kalır: yalnız oradan ulaşılanlar derleyicinin başlangıç kodudur.
  void reach() {
    std::vector<u32> q;
    const int entry = P.img->entry() ? P.functionIndex(P.img->entry()) : -1;
    bool other = false;
    auto flood = [&](bool startup) {
      for (size_t i = 0; i < q.size(); i++)
        for (auto& e : M.out(q[i])) {
          FuncInfo& t = M.info[e.to];
          if (t.depth >= 0) continue;
          t.depth = M.info[q[i]].depth + 1, t.via = (i32)(&e - M.edges.data());
          if (startup && t.kind == FuncKind::Normal) t.kind = FuncKind::Startup;
          q.push_back(e.to);
        }
    };
    for (auto& r : M.roots)
      if ((int)r.func != entry || r.func == (u32)P.functionIndex(P.mainVa)) M.info[r.func].depth = 0, q.push_back(r.func), other = true;
    flood(false);
    if (entry >= 0 && M.info[(size_t)entry].depth < 0) {
      q = {(u32)entry};
      M.info[(size_t)entry].depth = 0;
      if (other && P.mainVa) M.info[(size_t)entry].kind = FuncKind::Startup;
      flood(other && P.mainVa);
    }
  }

  void kinds() {
    parallelFor(P.funcs.size(), [&](size_t i) {
      const Function& f = P.funcs[i];
      FuncInfo& r = M.info[i];
      if (f.thunk) { r.kind = FuncKind::Thunk; return; }
      if (f.va != P.mainVa && (f.helper || f.library || findApi(P.symbol(f.va)))) { r.kind = FuncKind::Library; return; }  // WinMain'in imzası veritabanında var
      if (C)
        if (const int c = C->ownerOf(f.va); c >= 0) {
          const ClassInfo& k = C->classes[(size_t)c];
          if (std::find(k.ctors.begin(), k.ctors.end(), f.va) != k.ctors.end()) { r.kind = FuncKind::Ctor; return; }
          if (std::find(k.dtors.begin(), k.dtors.end(), f.va) != k.dtors.end()) { r.kind = FuncKind::Dtor; return; }
          r.kind = FuncKind::Virtual;
        }
      if (r.kind == FuncKind::Startup || r.proto.empty()) return;
      const std::string& s = single[i];
      if (!stmts[i] && !r.lines) { r.kind = FuncKind::Empty; return; }
      if (r.kind != FuncKind::Normal || r.branches || r.loops || r.lines != 1 || stmts[i] != 1) return;
      if (!r.calls.empty()) {
        if (r.calls.size() == 1) r.kind = FuncKind::Wrapper;
        return;
      }
      if (s.starts_with("return ")) {
        const std::string v = s.substr(7, s.size() - 8);
        const bool constant = !v.empty() && (std::isdigit((u8)v[0]) || v[0] == '-' || v[0] == '"' || v == "TRUE" || v == "FALSE" || v == "NULL" || v == "true" || v == "false") && v.find_first_of("([ ") == v.npos;
        if (constant) r.kind = FuncKind::Constant;
        else if (v.find("->") != v.npos || v[0] == '*') {
          if (v.find_first_of("+*/%<>&|^?", 1) == v.npos || v.find("->") != v.npos) r.kind = v.find(" ") == v.npos ? FuncKind::Getter : r.kind;
        }
      } else if (const size_t e = s.find(" = "); e != s.npos && s.find("->") < e) {
        r.kind = FuncKind::Setter;
      }
    });
  }

  void steps() {
    parallelFor(P.funcs.size(), [&](size_t i) {
      FuncInfo& r = M.info[i];
      std::map<std::string, int> tagCount;
      for (auto& c : r.calls) {
        if (c.name.empty()) continue;
        Step s = describeCall(P, c);
        if (s.tag) tagCount[s.tag->id]++;
        if (s.text.empty()) continue;
        if (!r.steps.empty() && r.steps.back().text == s.text) continue;
        r.steps.push_back(std::move(s));
      }
      // C çıktısında görünmeyen kullanımlar da konulara katılır
      for (u32 a : P.funcs[i].apis)
        if (const ApiTag* t = apiTag(P.img->imports[a].name)) tagCount.try_emplace(t->id, 1);
      std::vector<std::pair<int, const ApiTag*>> v;
      auto quiet = [](const char* id) { return !strcmp(id, "bellek") || !strcmp(id, "istisna") || !strcmp(id, "metin") || !strcmp(id, "esitleme") || !strcmp(id, "matematik"); };
      std::set<const ApiTag*> seen;
      auto put = [&](const ApiTag* t) {
        if (t && seen.insert(t).second) v.push_back({tagCount[t->id] + (quiet(t->id) ? 0 : 1000), t});
      };
      for (auto& c : r.calls)
        if (!c.name.empty()) put(apiTag(c.name));
      for (u32 a : P.funcs[i].apis) put(apiTag(P.img->imports[a].name));
      std::stable_sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.first > b.first; });
      for (auto& [n, t] : v) r.tags.push_back(t);
    });
  }

  // Çağrılan fonksiyonların konuları yukarı taşınır
  void deep() {
    std::vector<const ApiTag*> all;
    std::unordered_map<const ApiTag*, u32> bit;
    for (auto& r : M.info)
      for (const ApiTag* t : r.tags)
        if (bit.try_emplace(t, (u32)all.size()).second) all.push_back(t);
    const size_t n = M.info.size();
    std::vector<u64> own(n, 0), sum(n, 0);
    std::vector<u32> work;
    std::vector<u8> in(n, 0);
    for (size_t i = 0; i < n; i++) {
      for (const ApiTag* t : M.info[i].tags) own[i] |= 1ull << bit[t];
      sum[i] = own[i];
      if (own[i]) work.push_back((u32)i), in[i] = 1;
    }
    while (!work.empty()) {
      const u32 f = work.back();
      work.pop_back(), in[f] = 0;
      for (u32 k : M.in(f)) {
        const MapEdge& e = M.edges[k];
        if (e.kind == EdgeKind::Address || e.kind == EdgeKind::Slot) continue;
        if ((sum[e.from] | sum[f]) == sum[e.from]) continue;
        sum[e.from] |= sum[f];
        if (!in[e.from]) in[e.from] = 1, work.push_back(e.from);
      }
    }
    for (size_t i = 0; i < n; i++)
      for (size_t b = 0; b < all.size(); b++)
        if ((sum[i] & ~own[i]) >> b & 1) M.info[i].deepTags.push_back(all[b]);
  }

  std::string calledNames(u32 i, size_t max) const {
    std::vector<std::string> v;
    size_t more = 0;
    for (auto& e : M.out(i)) {
      if (e.kind != EdgeKind::Call && e.kind != EdgeKind::Tail && e.kind != EdgeKind::Callback) continue;
      const FuncKind k = M.info[e.to].kind;
      if (e.to == i || k == FuncKind::Library || k == FuncKind::Thunk || k == FuncKind::Empty || k == FuncKind::Startup) continue;
      const std::string n = nameOf(e.to);
      if (std::find(v.begin(), v.end(), n) != v.end()) continue;
      if (v.size() < max) v.push_back(n);
      else more++;
    }
    std::string s = joinAnd(v);
    if (more) s += std::format(" ile {} fonksiyonu daha", more);
    return s;
  }

  void roles() {
    parallelFor(P.funcs.size(), [&](size_t i) {
      const Function& f = P.funcs[i];
      FuncInfo& r = M.info[i];
      const std::string sym = P.symbol(f.va);
      std::string cls;
      if (C)
        if (const int c = C->ownerOf(f.va); c >= 0) cls = C->classes[(size_t)c].name;
      if (r.kind == FuncKind::Thunk) {
        r.role = "Yalnızca " + (f.thunkImport >= 0 ? P.img->imports[(size_t)f.thunkImport].name : f.thunkTarget ? P.label(f.thunkTarget) : std::string("başka bir yere")) + (f.thunkImport >= 0 || f.thunkTarget ? " fonksiyonuna atlar" : " atlar");
        return;
      }
      if (r.kind == FuncKind::Library) {
        CallUse u;
        u.name = sym;
        const Step s = describeCall(P, u);
        r.role = "Kitaplık fonksiyonu" + (s.text.empty() ? "" : ": " + s.text);
        return;
      }
      if (r.kind == FuncKind::Empty) { r.role = "Hiçbir şey yapmaz"; return; }
      if (r.kind == FuncKind::Constant) { r.role = "Hep aynı değeri döndürür: " + clip(single[i].substr(7, single[i].size() - 8), 60); return; }
      if (r.kind == FuncKind::Getter) { r.role = "Bir alanın değerini döndürür: " + clip(single[i].substr(7, single[i].size() - 8), 60); return; }
      if (r.kind == FuncKind::Setter) { r.role = "Bir alanı değiştirir: " + clip(single[i].substr(0, single[i].size() - 1), 60); return; }

      std::string lead;
      if (r.kind == FuncKind::Ctor) lead = cls + " nesnesini hazırlar";
      else if (r.kind == FuncKind::Dtor) lead = cls + " nesnesini temizler";
      // En önemli adımlar
      std::vector<const Step*> pick;
      auto take = [&](u8 lo, u8 hi, size_t max) {
        for (int w = hi; w >= lo; w--)
          for (auto& s : r.steps) {
            if (s.weight != w || pick.size() >= max) continue;
            if (std::none_of(pick.begin(), pick.end(), [&](const Step* q) { return q->text == s.text; })) pick.push_back(&s);
          }
      };
      take(2, 3, 4);
      if (pick.size() < 3) take(1, 1, 3);
      const bool minor = pick.empty();
      std::sort(pick.begin(), pick.end(), [](const Step* a, const Step* b) { return a->at < b->at; });
      std::vector<std::string> say;
      for (const Step* s : pick) say.push_back(s->text);
      const Shape& h = shape[i];
      std::string t = joinAnd(say);
      if (h.xorStore) t += (t.empty() ? "" : "; ") + std::string("bir döngüde veriyi XOR ile kodlar ya da çözer"), r.guess = true;
      else if (h.mix && minor) t += (t.empty() ? "" : "; ") + std::string("veriden bir özet (karma) değer hesaplar"), r.guess = true;
      else if (h.digits && minor) t = "metindeki rakamları sayıya çevirir", r.guess = true;
      if (t.empty()) {
        if (r.kind == FuncKind::Wrapper && !r.calls.empty()) {
          const CallUse& c = r.calls[0];
          t = "yalnızca " + (c.name.empty() ? c.func ? P.label(c.func) : std::string("verilen fonksiyonu") : c.name) + " çağırır";
        } else if (const std::string n = calledNames((u32)i, 3); !n.empty()) {
          t = n + (n.find(" fonksiyonu daha") != n.npos ? " çağırır" : n.find(" ve ") == n.npos && n.find(" ile ") == n.npos ? " fonksiyonunu çağırır" : " fonksiyonlarını çağırır");
        } else {
          say.clear();
          take(0, 0, 2);
          for (const Step* s : pick) say.push_back(s->text);
          t = joinAnd(say);
        }
        if (t.empty()) {
          if (r.loops) t = "bir döngüyle bellekteki veriyi işler", r.guess = true;
          else if (!P.funcs[i].switches.empty()) t = "gelen değere göre dallanır", r.guess = true;
          else if (!r.lines && r.proto.empty()) t = "";
          else t = "küçük bir hesap yapar", r.guess = true;
        }
      }
      if (minor || pick.size() < 2) {
        std::vector<std::string> d;
        for (const ApiTag* q : r.deepTags) {
          const std::string_view id = q->id;
          if (id == "bellek" || id == "istisna" || id == "metin" || id == "esitleme" || id == "matematik" || id == "modul" || id == "konsol" || id == "surec" || id == "kullanici") continue;
          if (d.size() < 4) d.push_back(q->title);
        }
        if (!d.empty() && r.kind != FuncKind::Startup) t += " (alt fonksiyonlarıyla: " + joinAnd(d) + ")";
      }
      r.role = upperFirst(lead.empty() ? t : t.empty() ? lead : lead + "; " + t);
      if (r.kind == FuncKind::Startup) r.role = "Derleyicinin başlangıç kodu" + (r.role.empty() ? "" : ": " + t);
    });
  }

  void score() {
    parallelFor(P.funcs.size(), [&](size_t i) {
      FuncInfo& r = M.info[i];
      float s = 0;
      std::set<std::string> seen;
      for (auto& x : r.steps)
        if (seen.insert(x.api).second) s += (float)(x.weight * x.weight) * (x.weight >= 2 ? 2.0f : 1.0f);
      s += std::min(10.0f, 0.8f * (float)r.strings.size());
      s += (shape[i].xorStore ? 14.0f : 0) + (shape[i].mix ? 5.0f : 0);
      s += std::min(8.0f, std::log2((float)P.funcs[i].insns + 1));
      s += std::min(6.0f, 2 * std::log2((float)M.in((u32)i).size() + 1));
      s += (float)std::min<size_t>(r.builtStrings.size(), 4) * 3;
      if (r.kind == FuncKind::Startup) s *= 0.15f;
      else if (r.kind == FuncKind::Library || r.kind == FuncKind::Thunk) s *= 0.05f;
      else if (r.kind == FuncKind::Empty || r.kind == FuncKind::Constant || r.kind == FuncKind::Getter || r.kind == FuncKind::Setter) s *= 0.2f;
      for (auto& q : M.roots)
        if (q.func == i && r.kind != FuncKind::Startup) s += &q == &M.roots[0] ? 20.0f : 4.0f;
      r.score = s;
    });
  }
};
}  // namespace

std::unique_ptr<FunctionMap> FunctionMap::build(const Program& p, const Signatures& s, const ClassMap* c, const Program::Progress& progress, const std::atomic<bool>* cancel) {
  auto m = std::make_unique<FunctionMap>();
  const size_t n = p.funcs.size();
  m->info.resize(n);
  MapBuilder b{p, s, c, *m, {}, {}, {}, {}};
  b.shape.resize(n), b.single.resize(n), b.stmts.assign(n, 0), b.found.resize(n);
  std::atomic<size_t> done{0};
  std::mutex mx;
  std::vector<float> took(timing() ? n : 0);
  parallelFor(n, [&](size_t i) {
    if (cancel && *cancel) return;
    const auto t0 = std::chrono::steady_clock::now();
    b.study(i);
    if (!took.empty()) took[i] = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - t0).count();
    if (const size_t k = ++done; progress && k % 256 == 0) {
      std::scoped_lock lk(mx);
      progress((float)k / (float)n, std::format("Fonksiyonlar okunuyor: {} / {}", k, n));
    }
  });
  if (!took.empty()) timeReport("okuma", took, [&](size_t i) { return std::format("{:X} ({} blok)", p.funcs[i].va, p.funcs[i].blocks.size()); });
  if (cancel && *cancel) return nullptr;
  b.refsToStrings();
  b.edges();
  m->outAt_.assign(n + 1, 0), m->inAt_.assign(n + 1, 0), m->in_.resize(m->edges.size());
  for (auto& e : m->edges) m->outAt_[e.from + 1]++, m->inAt_[e.to + 1]++;
  for (size_t i = 0; i < n; i++) m->outAt_[i + 1] += m->outAt_[i], m->inAt_[i + 1] += m->inAt_[i];
  auto at = m->inAt_;
  for (size_t i = 0; i < m->edges.size(); i++) m->in_[at[m->edges[i].to]++] = (u32)i;
  b.roots();
  b.reach();
  b.kinds();
  b.steps();
  b.deep();
  b.roles();
  b.score();
  return m;
}

std::span<const MapEdge> FunctionMap::out(u32 f) const { return {edges.data() + outAt_[f], edges.data() + outAt_[f + 1]}; }
std::span<const u32> FunctionMap::in(u32 f) const { return {in_.data() + inAt_[f], in_.data() + inAt_[f + 1]}; }

std::vector<u32> FunctionMap::path(u32 from, u32 to) const {
  std::vector<i32> via(info.size(), -1);
  std::vector<u8> seen(info.size(), 0);
  std::vector<u32> q{from}, r;
  seen[from] = 1;
  for (size_t i = 0; i < q.size() && !seen[to]; i++)
    for (auto& e : out(q[i]))
      if (!seen[e.to]) seen[e.to] = 1, via[e.to] = (i32)(&e - edges.data()), q.push_back(e.to);
  for (u32 f = to; via[f] >= 0 && f != from; f = edges[(size_t)via[f]].from) r.push_back((u32)via[f]);
  std::reverse(r.begin(), r.end());
  return r;
}
std::vector<u32> FunctionMap::pathTo(u32 f) const {
  std::vector<u32> r;
  while (info[f].via >= 0) r.push_back((u32)info[f].via), f = edges[(size_t)info[f].via].from;
  std::reverse(r.begin(), r.end());
  return r;
}
std::vector<std::pair<u32, u64>> FunctionMap::usersOf(const std::string& api) const {
  auto low = [](std::string s) {
    for (char& c : s) c = (char)std::tolower((u8)c);
    return s;
  };
  const std::string want = low(api);
  std::vector<std::pair<u32, u64>> r;
  for (size_t i = 0; i < info.size(); i++)
    for (auto& c : info[i].calls)
      if (!c.name.empty() && low(c.name).find(want) != std::string::npos) r.push_back({(u32)i, c.at});
  return r;
}
std::vector<u32> FunctionMap::ranking() const {
  std::vector<u32> r(info.size());
  for (size_t i = 0; i < r.size(); i++) r[i] = (u32)i;
  std::stable_sort(r.begin(), r.end(), [&](u32 a, u32 b) { return info[a].score > info[b].score; });
  return r;
}

CallGraph callGraph(const Program& p, const FunctionMap& m, u32 center, const CallGraphOptions& o) {
  CallGraph r;
  std::unordered_map<u32, int> at;
  std::unordered_map<std::string, int> apiAt;
  auto hidden = [&](u32 f) {
    const FuncKind k = m.info[f].kind;
    return !o.library && f != center && (k == FuncKind::Library || k == FuncKind::Startup || k == FuncKind::Empty);
  };
  auto width = o.width ? o.width : [](const std::string& s) {
    size_t n = 0;
    for (char c : s) n += ((u8)c & 0xC0) != 0x80;
    return (float)n * 7.2f;
  };
  auto addFunc = [&](u32 f, int dist) {
    if (auto it = at.find(f); it != at.end()) return it->second;
    if (r.nodes.size() >= o.maxNodes) return -1;
    CallGraph::Node n;
    n.func = (i32)f, n.dist = dist;
    n.title = clip(p.functionName(p.funcs[f]), 48);
    n.note = clip(m.info[f].role, 56);
    r.nodes.push_back(std::move(n));
    at[f] = (int)r.nodes.size() - 1;
    return (int)r.nodes.size() - 1;
  };
  std::set<std::tuple<int, int, int>> have;
  auto link = [&](int a, int b, EdgeKind k) {
    if (!have.insert({a, b, (int)k}).second) return;
    GEdge e;
    e.from = a, e.to = b, e.kind = (int)k;
    r.g.edges.push_back(e);
  };
  addFunc(center, 0);
  // Aşağı: çağırdıkları
  std::vector<std::pair<u32, int>> q{{center, 0}};
  std::set<u32> done;
  for (size_t i = 0; i < q.size(); i++) {
    const auto [f, d] = q[i];
    if (!done.insert(f).second) continue;
    const int me = at[f];
    size_t kids = 0;
    for (auto& e : m.out(f)) kids += !hidden(e.to) && e.kind != EdgeKind::Slot;
    if (d >= o.down) {
      r.nodes[(size_t)me].more = kids > 0;
      continue;
    }
    for (auto& e : m.out(f)) {
      if (e.kind == EdgeKind::Slot || hidden(e.to)) continue;
      u32 t = e.to;
      if (p.funcs[t].thunk && p.funcs[t].thunkTarget)  // atlama düğümü araya girmesin
        if (const int k = p.functionIndex(p.funcs[t].thunkTarget); k >= 0) t = (u32)k;
      if (p.funcs[t].thunk && p.funcs[t].thunkImport >= 0) continue;  // API olarak eklenir
      const int b = addFunc(t, d + 1);
      if (b < 0) { r.nodes[(size_t)me].more = true; continue; }
      link(me, b, e.kind);
      q.push_back({t, d + 1});
    }
    if (o.apis) {
      std::set<std::string> mine;
      for (auto& c : m.info[f].calls) {
        if (c.import < 0 || c.name.empty() || !mine.insert(c.name).second) continue;
        const Step s = describeCall(p, c);
        if (!s.weight && !o.library) continue;
        auto it = apiAt.find(c.name);
        if (it == apiAt.end()) {
          if (r.nodes.size() >= o.maxNodes) { r.nodes[(size_t)me].more = true; continue; }
          CallGraph::Node n;
          n.api = n.title = c.name, n.dist = d + 1;
          if (s.tag) n.note = s.tag->title;
          r.nodes.push_back(std::move(n));
          it = apiAt.emplace(c.name, (int)r.nodes.size() - 1).first;
        }
        link(me, it->second, EdgeKind::Call);
      }
    }
  }
  // Yukarı: onu çağıranlar
  std::vector<std::pair<u32, int>> up{{center, 0}};
  std::set<u32> seen;
  for (size_t i = 0; i < up.size(); i++) {
    const auto [f, d] = up[i];
    if (!seen.insert(f).second) continue;
    const int me = at[f];
    if (d >= o.up) {
      r.nodes[(size_t)me].more |= !m.in(f).empty();
      continue;
    }
    for (u32 k : m.in(f)) {
      const MapEdge& e = m.edges[k];
      if (e.kind == EdgeKind::Slot) continue;
      const bool isNew = !at.count(e.from);
      const int b = addFunc(e.from, -(d + 1));
      if (b < 0) { r.nodes[(size_t)me].more = true; continue; }
      link(b, me, e.kind);
      if (isNew) up.push_back({e.from, d + 1});
    }
  }
  for (auto& n : r.nodes) {
    GNode g;
    g.w = std::max(width(n.title), width(n.note)) + 22;
    g.h = (n.note.empty() ? 1.0f : 2.0f) * o.lineH + 12;
    r.g.nodes.push_back(g);
  }
  LayoutOptions lo;
  lo.horizontal = true;
  lo.gapX = 12, lo.gapY = 22, lo.track = 7;
  layoutGraph(r.g, lo);
  return r;
}

std::string callGraphSvg(const Program& p, const FunctionMap& m, u32 center, const CallGraphOptions& o) {
  const CallGraph r = callGraph(p, m, center, o);
  auto esc = [](const std::string& s) {
    std::string t;
    for (char c : s) {
      if (c == '&') t += "&amp;";
      else if (c == '<') t += "&lt;";
      else if (c == '>') t += "&gt;";
      else if ((u8)c >= 0x20) t += c;
    }
    return t;
  };
  std::string s = std::format("<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"{0:.0f}\" height=\"{1:.0f}\" viewBox=\"-20 -20 {0:.0f} {1:.0f}\" font-family=\"Segoe UI, sans-serif\" font-size=\"13\">\n", r.g.width + 40, r.g.height + 40);
  s += "<rect x=\"-20\" y=\"-20\" width=\"100%\" height=\"100%\" fill=\"#14171f\"/>\n";
  static const char* const color[] = {"#6b8afd", "#7f8aa3", "#b48cf2", "#d7a65f", "#46c28e", "#59627a", "#59627a", "#e5606e"};
  for (auto& e : r.g.edges) {
    const char* c = color[std::clamp(e.kind, 0, 7)];
    s += std::string("<path fill=\"none\" stroke-width=\"1.3\" stroke=\"") + c + "\"" + (e.kind >= 4 ? " stroke-dasharray=\"5 4\"" : "") + " d=\"";
    for (size_t i = 0; i < e.pts.size(); i++) s += std::format("{}{:.1f} {:.1f}", i ? " L" : "M", e.pts[i][0], e.pts[i][1]);
    s += "\"/>\n";
    if (!e.pts.empty()) s += std::format("<path fill=\"{}\" d=\"M{:.1f} {:.1f} l-7 -4 v8 z\"/>\n", c, e.pts.back()[0], e.pts.back()[1]);
  }
  for (size_t i = 0; i < r.nodes.size(); i++) {
    const GNode& g = r.g.nodes[i];
    const auto& n = r.nodes[i];
    s += std::format("<rect x=\"{:.1f}\" y=\"{:.1f}\" width=\"{:.1f}\" height=\"{:.1f}\" rx=\"6\" fill=\"{}\" stroke=\"{}\"/>\n", g.x, g.y, g.w, g.h, n.func < 0 ? "#1b2a26" : "#1d212c", !i ? "#e0b050" : n.func < 0 ? "#2f6f58" : "#3a4258");
    s += std::format("<text x=\"{:.1f}\" y=\"{:.1f}\" fill=\"#e7ebf5\">{}{}</text>\n", g.x + 11, g.y + 19, esc(n.title), n.more ? " …" : "");
    if (!n.note.empty()) s += std::format("<text x=\"{:.1f}\" y=\"{:.1f}\" fill=\"#8f98ad\" font-size=\"12\">{}</text>\n", g.x + 11, g.y + 35, esc(n.note));
  }
  return s + "</svg>\n";
}

}  // namespace nester
