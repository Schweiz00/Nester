#include "nester/classes.h"
#include "nester/toolchain.h"

#include "gcc.h"

namespace nester {
using namespace x86;

namespace {

struct Builder {
  Program& P;
  const Image& I;
  ClassMap& M;
  const int ps;
  std::unordered_map<std::string, int> idx;
  std::unordered_set<u64> colSet;  // CompleteObjectLocator adresleri
  std::unordered_map<u64, int> types;  // tip kaydı -> sınıf
  ReadLimit left;

  Builder(Program& p, ClassMap& m) : P(p), I(*p.img), M(m), ps(I.ptrSize()), left(I), gccTypes(I) {}

  // 32 bitlik kitaplıkların çoğu (Windows'unkiler dahil) sanal tabloları ve tip kayıtlarını kod bölümünde tutar
  template <class F>
  void dataSections(F f) {
    for (auto& s : I.sections)
      if (s.read() && (!s.exec() || !I.x64)) f(I.base + s.rva, std::min<u64>(I.base + s.rva + s.vsize, I.end()));
  }
  // Kod bölümündeki hücre, yer değiştirme kaydı varsa ve bir fonksiyonun başını gösteriyorsa sanal tablo girişidir
  bool entry(u64 cell, u64 f) const {
    if (!I.isCode(f)) return false;
    if (!I.isCode(cell)) return true;
    return (I.relocs.empty() || I.isRelocated(cell)) && P.functionIndex(f) >= 0;
  }

  // RTTI içindeki başvurular x64'te RVA, x86'da mutlak adrestir.
  u64 link(u64 cell) const {
    u32 v = 0;
    if (!I.read(cell, v) || !v) return 0;
    u64 a = I.x64 ? I.base + v : v;
    return I.contains(a) ? a : 0;
  }

  std::string typeName(u64 td) const {
    std::array<char, 3> h{};
    if (!I.read(td + 2 * ps, h) || std::string_view(h.data(), 3) != ".?A") return {};
    return I.readCString(td + 2 * ps, 2048);
  }

  int get(const std::string& name, bool isStruct, u64 td) {
    auto [it, fresh] = idx.try_emplace(name, (int)M.classes.size());
    if (fresh) {
      ClassInfo c;
      c.name = name;
      c.isStruct = isStruct;
      M.classes.push_back(std::move(c));
    }
    ClassInfo& c = M.classes[(size_t)it->second];
    if (td && !c.typeInfo) c.typeInfo = td, c.hasRtti = true;
    return it->second;
  }
  int getType(u64 td) {
    const auto it = types.find(td);
    if (it != types.end()) return it->second;
    const std::string raw = typeName(td);
    if (raw.empty() || !left.take(raw.size() * 8 + 256)) return -1;  // adın çözülmesi okunmasından uzun sürer
    return types[td] = get(demangleType(raw), raw.size() > 3 && raw[3] == 'U', td);
  }

  // ---- Microsoft RTTI ----
  void scanMsvc() {
    struct Col {
      u64 va;
      u32 offset;
      int cls;
    };
    std::unordered_map<u64, Col> cols;
    dataSections([&](u64 a, u64 e) {
      for (a = (a + 3) & ~3ull; a + 20 <= e; a += 4) {
        u32 h[6]{};
        if (!I.read(a, *(std::array<u32, 5>*)h)) break;
        if (I.x64) {
          if (h[0] != 1 || !I.read(a + 20, h[5]) || I.base + h[5] != a) continue;
        } else if (h[0] != 0 || !h[3] || !h[4]) {
          continue;
        }
        if (h[1] > 0x100000) continue;
        u64 td = link(a + 12), chd = link(a + 16);
        if (!td || !chd || (!types.count(td) && typeName(td).empty())) continue;
        u32 c[3]{};
        if (!I.read(chd, c) || c[0] != 0 || c[1] > 7 || !c[2] || c[2] > 4096) continue;
        int k = getType(td);
        if (k < 0) continue;
        readBases(k, chd, c[2]);
        cols[a] = {a, h[1], k};
      }
    });
    for (auto& [va, c] : cols) colSet.insert(va);
    if (cols.empty()) return;
    dataSections([&](u64 a, u64 e) {
      for (a = (a + ps - 1) & ~(u64)(ps - 1); a + 2 * ps <= e; a += ps) {
        u64 v = 0;
        if (!I.readPtr(a, v)) break;
        auto it = cols.find(v);
        if (it == cols.end()) continue;
        VTable t = readTable(a + ps, it->second.offset);
        if (!t.methods.empty()) M.classes[(size_t)it->second.cls].vtables.push_back(std::move(t));
      }
    });
  }

  void readBases(int k, u64 chd, u32 n) {
    if (!M.classes[(size_t)k].ancestors.empty() || !M.classes[(size_t)k].bases.empty()) return;
    u64 arr = link(chd + 12);
    if (!arr) return;
    u32 nextDirect = 1;
    for (u32 i = 1; i < n; i++) {
      u64 bcd = link(arr + (u64)i * 4);
      u32 d[6]{};
      if (!bcd || !I.read(bcd, d)) break;
      int b = getType(link(bcd));
      if (b < 0) break;
      std::string bn = M.classes[(size_t)b].name;
      if (!left.take(2 * (sizeof(BaseRef) + bn.size()))) break;
      ClassInfo& c = M.classes[(size_t)k];
      c.ancestors.push_back(bn);
      if (i == nextDirect) {
        c.bases.push_back({bn, (i32)d[2], (i32)d[3] != -1});
        nextDirect = i + 1 + std::min(d[1], n);
      }
    }
  }

  VTable readTable(u64 va, u32 off, bool gnu = false) {
    VTable t;
    t.va = va;
    t.offset = off;
    for (u32 i = 0; i < 4096; i++) {
      u64 cell = va + (u64)i * ps, f = 0;
      if (!I.readPtr(cell, f)) break;
      if (gnu && !f && i < 2) {  // soyut sınıfın yıkıcıları: yerleri boş bırakılır
        u64 g = 0;
        if (I.readPtr(cell + ps, g) && (I.isCode(g) || (!g && !i && I.readPtr(cell + 2 * ps, g) && I.isCode(g)))) { t.methods.push_back(0); continue; }
      }
      if (!entry(cell, f)) break;
      if (i) {
        // Sıradaki tablo başladı mı? Koddan doğrudan başvurulan hücre yeni bir tablodur.
        bool start = false;
        for (auto& x : P.xrefsTo(cell)) start = start || x.kind == XrefKind::Address;
        if (start) break;
      }
      t.methods.push_back(f);
    }
    return t;
  }

  // ---- Itanium ABI RTTI (MinGW, Clang) ----
  // Yol Ghidra'nın RTTIGccClassRecoverer'ından uyarlandı: tip kayıtları, ilk sözcükleri kitaplığın üç özel sanal
  // tablosundan birini gösterdiği için kesin bulunur; sınıfın sanal tabloları da kendi kaydını gösterir.
  struct TypeRecord {
    std::string name;
    int kind = -1;  // 0 tabansız, 1 tek taban, 2 birden çok ya da sanal taban, -1 bilinmiyor
  };
  std::map<u64, TypeRecord> records;
  bool itanium = false;
  const gcc::Tables gccTypes;

  static bool className(std::string_view s) {
    if (s.starts_with("*")) s.remove_prefix(1);
    return s.size() > 1 && (isdigit((unsigned char)s[0]) || s[0] == 'N' || s[0] == 'S' || s[0] == 'Z');
  }
  std::string recordName(u64 ti) {
    u64 at = 0;
    if (!I.readPtr(ti + ps, at) || !I.contains(at)) return "";
    const std::string n = I.readCString(at, 4096);
    if (!className(n) || !std::all_of(n.begin(), n.end(), [](char c) { return (u8)c > 32 && (u8)c < 127; }) || !left.take(n.size() * 8 + 256)) return "";
    return demangleItaniumType(n);
  }

  void findRecords() {
    static const char* const kinds[] = {"17__class_type_info", "20__si_class_type_info", "21__vmi_class_type_info"};
    std::unordered_map<u64, int> special;  // kaydın ilk sözcüğünün değeri -> tür
    for (int k = 0; k < 3; k++) {
      const std::string type = std::format("N10__cxxabiv1{}E", kinds[k]);
      for (auto& m : I.imports)
        if (m.name == "_ZTV" + type) special[m.iat + 2 * ps] = k;
      // Kitaplık programın içindeyse bu sınıfların kendi kayıtları da oradadır: ad -> kayıt -> sanal tablo
      dataSections([&](u64 a, u64 b) {
        const std::string_view all((const char*)I.at(a), (size_t)(b - a));
        for (size_t q = 0; (q = all.find(type, q)) != all.npos; q++) {
          if (q + type.size() >= all.size() || all[q + type.size()]) continue;
          for (auto& x : P.xrefsTo(a + q)) {
            if (x.kind != XrefKind::Pointer) continue;
            for (auto& y : P.xrefsTo(x.from - ps)) {
              u64 f = 0;
              if (y.kind == XrefKind::Pointer && I.readPtr(y.from + ps, f) && I.isCode(f)) special[y.from + ps] = k;
            }
          }
        }
      });
    }
    for (auto& [v, k] : special)
      for (auto& x : P.xrefsTo(v)) {
        if (x.kind != XrefKind::Pointer) continue;
        if (std::string n = recordName(x.from); !n.empty()) records[x.from] = {std::move(n), k};
      }
    if (!records.empty()) return;
    for (auto& s : P.strings) {
      if (s.wide || !className(s.text)) continue;
      std::string n;
      for (auto& x : P.xrefsTo(s.va)) {
        u64 first = 0;
        if (x.kind != XrefKind::Pointer || !I.readPtr(x.from - ps, first) || !I.contains(first) || I.isCode(first)) continue;
        if (n.empty()) n = left.take(s.text.size() * 8 + 256) ? demangleItaniumType(s.text) : "";
        if (n.empty() || !left.take(n.size() + sizeof(TypeRecord))) break;
        records[x.from - ps] = {n, -1};
      }
    }
  }

  // Taban sınıflar: ad, nesnedeki yeri, sanal mı. table: sınıfın ana sanal tablosu (sanal tabanların yeri orada yazar)
  std::vector<BaseRef> baseList(u64 ti, int kind, u64 table) {
    std::vector<BaseRef> v;
    auto name = [&](u64 b) {
      const auto it = records.find(b);
      std::string n = it != records.end() ? it->second.name : gccTypes.typeAt(b);
      return left.take(2 * (sizeof(BaseRef) + n.size())) ? n : std::string();
    };
    u64 b = 0;
    if (kind != 2 && kind != 0 && I.readPtr(ti + 2 * ps, b) && b)
      if (const std::string n = kind == 1 || records.count(b) ? name(b) : ""; !n.empty()) return v.push_back({n, 0, false}), v;
    u32 fl = 0, cnt = 0;
    if (kind == 0 || kind == 1 || !I.read(ti + 2 * ps, fl) || !I.read(ti + 2 * ps + 4, cnt) || fl > 0xFF || !cnt || cnt > 256) return v;
    for (u32 i = 0; i < cnt; i++) {
      u64 of = 0;
      const u64 c = ti + 2 * ps + 8 + (u64)i * 2 * ps;
      if (!I.readPtr(c, b) || !I.readPtr(c + ps, of)) break;
      const std::string n = name(b);
      if (n.empty()) break;
      i64 at = signExt(of, ps) >> 8;
      if (of & 1) {  // sanal taban: yeri, tablonun başından önceki bir hücrede
        u64 q = 0;
        at = table && I.readPtr(table + (u64)at, q) ? signExt(q, ps) : 0;
      }
      v.push_back({n, (i32)at, (of & 1) != 0});
    }
    return v;
  }

  void scanItanium() {
    findRecords();
    std::unordered_map<std::string, u64> made;  // vtable for X
    for (auto& e : I.exports)
      if (e.name.starts_with("_ZTV")) made[demangleItaniumType(std::string_view(e.name).substr(4))] = e.va + 2 * ps;
    std::map<u64, std::vector<VTable>> tables;
    for (auto& [ti, rec] : records) {
      struct Group {
        std::vector<VTable> t;
        bool code = false, plain = true;
      };
      std::vector<Group> groups;
      for (auto& x : P.xrefsTo(ti)) {  // adrese göre sıralı: ana tablo, ardından öteki tabanlarınki
        u64 top = 0;
        if (x.kind != XrefKind::Pointer || !I.readPtr(x.from - ps, top)) continue;
        const i64 off = signExt(top, ps);
        if (off > 0 || off < -0x1000000) continue;
        if (auto r = records.upper_bound(x.from); r != records.begin() && x.from < std::prev(r)->first + 2 * ps + 8 && x.from != std::prev(r)->first) continue;  // başka kaydın taban alanı
        VTable t = readTable(x.from + ps, (u32)-off, true);
        if (t.methods.empty()) continue;
        if (!off || groups.empty()) groups.emplace_back();
        for (auto& y : P.xrefsTo(t.va)) groups.back().code |= y.kind == XrefKind::Address;
        groups.back().t.push_back(std::move(t));
      }
      if (groups.empty()) continue;
      // Birden çoksa öbürleri türeyen sınıfın kuruluşu sırasında kullanılır; asıl tabloyu kurucu, yani kod gösterir
      size_t best = 0;
      if (groups.size() > 1) {
        const auto known = made.find(rec.name);
        for (size_t i = groups.size(); i--;)
          if (groups[i].code) best = i;
        for (size_t i = 0; i < groups.size() && known != made.end(); i++)
          if (groups[i].t[0].va == known->second) best = i;
        for (size_t i = 0; i < groups.size(); i++)
          if (i != best)
            for (auto& t : groups[i].t) P.setAutoName(t.va, std::format("{}::kurulus_vftable_{:X}", rec.name, t.va));
      }
      tables[ti] = std::move(groups[best].t);
    }
    itanium = !tables.empty();
    // Tablosu olanlar ve onların ataları
    std::unordered_map<std::string, std::vector<BaseRef>> bases;
    std::unordered_map<std::string, u64> where;
    for (auto& [ti, rec] : records) where.try_emplace(rec.name, ti);
    std::vector<std::string> todo;
    for (auto& [ti, t] : tables) {
      const std::string& n = records[ti].name;
      M.classes[(size_t)get(n, false, ti)].vtables = std::move(t);
      todo.push_back(n), where[n] = ti;
    }
    while (!todo.empty()) {
      const std::string n = std::move(todo.back());
      todo.pop_back();
      if (bases.count(n)) continue;
      const auto w = where.find(n);
      auto& b = bases[n];
      if (w == where.end()) continue;
      const auto t = idx.find(n);
      const ClassInfo* c = t == idx.end() ? nullptr : &M.classes[(size_t)t->second];
      b = baseList(w->second, records[w->second].kind, c && !c->vtables.empty() ? c->vtables[0].va : 0);
      for (auto& q : b) todo.push_back(q.name);
    }
    for (auto& [n, v] : bases) {
      const auto t = idx.find(n);
      if (t == idx.end()) continue;
      ClassInfo& c = M.classes[(size_t)t->second];
      c.bases = v;
      std::vector<std::string> up;
      for (auto& q : v) up.push_back(q.name);
      for (size_t i = 0; i < up.size() && up.size() < 500; i++) {
        if (!left.take(c.ancestors.size() + up[i].size() + 32)) break;
        if (std::find(c.ancestors.begin(), c.ancestors.end(), up[i]) != c.ancestors.end()) continue;
        c.ancestors.push_back(up[i]);
        if (auto q = bases.find(up[i]); q != bases.end())
          for (auto& r : q->second) up.push_back(r.name);
      }
    }
    for (auto& [ti, rec] : records) P.setAutoName(ti, "typeinfo for " + rec.name);
  }

  // ---- RTTI'sız sanal tablolar ----
  // Kod "lea rax, [tablo] ; mov [rcx+x], rax" yapıyorsa ve tablo fonksiyon işaretçileriyle başlıyorsa.
  void scanAnonymous() {
    std::unordered_set<u64> known;
    for (auto& c : M.classes)
      for (auto& t : c.vtables) known.insert(t.va);
    std::map<u64, u32> found;
    u64 last = 0;
    for (auto& x : P.xrefs) {
      if (x.kind != XrefKind::Address || x.to == last || known.count(x.to) || (x.to & (ps - 1))) continue;
      const Section* s = I.sectionAt(x.to);
      if (!s || s->write() || (s->exec() && (I.x64 || !I.isRelocated(x.to)))) continue;
      u64 f = 0;
      if (!I.readPtr(x.to, f) || P.functionIndex(f) < 0) continue;
      Insn a, b;
      if (!P.decode(x.from, a)) continue;
      if (a.mn == I_mov && a.op[0].isMem() && a.op[0].base && !a.op[0].index && a.op[0].base.idx != RSP && a.op[0].base.idx != RBP) {
        found[x.to] = (u32)a.op[0].disp;
        last = x.to;
        continue;
      }
      if (!a.op[0].isReg()) continue;
      u64 va = a.next();
      for (int i = 0; i < 6 && P.decode(va, b) && b.flow == Flow::Next; i++, va = b.next()) {
        if (b.mn == I_mov && b.op[0].isMem() && b.op[1].isReg() && b.op[1].reg == a.op[0].reg) {
          if (b.op[0].base && !b.op[0].index && b.op[0].base.cls == RC::Gpr && b.op[0].base.idx != RSP && b.op[0].base.idx != RBP && b.op[0].disp >= 0 &&
              b.op[0].disp < 0x10000) {
            found[x.to] = (u32)b.op[0].disp;
            last = x.to;
          }
          break;
        }
        if (b.op[0].isReg() && b.op[0].reg == a.op[0].reg) break;
      }
    }
    for (auto& [va, off] : found) {
      VTable t = readTable(va, 0);
      if (t.methods.size() < 2 || off) continue;
      int k = get(std::format("Class_{:X}", va), false, 0);
      M.classes[(size_t)k].vtables.push_back(std::move(t));
    }
  }

  // ---- kurucu / yıkıcı ----
  struct Store {
    u64 vt;
    i64 off;
  };
  // Girişteki "this" işaretçisini izleyip [this+x] = vtable yazmalarını bulur.
  void vtableStores(const Function& f, std::vector<Store>& out, bool& returnsThis) const {
    std::array<std::optional<i64>, 16> self{};   // yazmaç == this + x
    std::array<u64, 16> con{};                   // yazmaç == sabit adres
    std::map<std::pair<int, i64>, i64> spill;
    self[RCX] = 0;
    i64 sp = 0;
    returnsThis = false;
    bool any = false, all = true;
    std::vector<const Block*> order;
    for (auto& b : f.blocks) order.push_back(&b);
    std::sort(order.begin() + 1, order.end(), [](auto a, auto b) { return a->start < b->start; });
    for (const Block* b : order) {
      for (u64 a = b->start; a < b->end;) {
        Insn in;
        if (!P.decode(a, in)) return;
        a = in.next();
        const Operand &d = in.op[0], &s = in.op[1];
        auto slot = [&](const Operand& o) -> std::optional<std::pair<int, i64>> {
          if (!o.isMem() || o.index || o.base.cls != RC::Gpr) return std::nullopt;
          if (o.base.idx == RSP) return std::pair{0, o.disp + sp};
          if (o.base.idx == RBP) return std::pair{1, o.disp};
          return std::nullopt;
        };
        if (in.mn == I_push) { sp -= ps; continue; }
        if (in.mn == I_pop && d.isGpr()) { sp += ps, self[d.reg.idx].reset(), con[d.reg.idx] = 0; continue; }
        if ((in.mn == I_sub || in.mn == I_add) && d.isGpr() && d.reg.idx == RSP && s.isImm()) { sp += in.mn == I_add ? s.imm : -s.imm; continue; }
        if (in.mn == I_mov && d.isGpr() && d.size == ps) {
          std::optional<i64> v;
          u64 c = 0;
          if (s.isGpr()) v = self[s.reg.idx], c = con[s.reg.idx];
          else if (auto k = slot(s)) { if (auto it = spill.find(*k); it != spill.end()) v = it->second; }
          else if (s.isImm()) c = (u64)s.imm & maskOf(ps);
          self[d.reg.idx] = v, con[d.reg.idx] = c;
          continue;
        }
        if (in.mn == I_lea && d.isGpr() && d.size == ps) {
          std::optional<i64> v;
          if (s.base.cls == RC::Gpr && !s.index && self[s.base.idx]) v = *self[s.base.idx] + s.disp;
          self[d.reg.idx] = v;
          con[d.reg.idx] = s.absMem() ? (u64)s.imm : 0;
          continue;
        }
        if (in.mn == I_mov && d.isMem() && d.size == ps) {
          if (auto k = slot(d)) {
            if (s.isGpr() && self[s.reg.idx]) spill[*k] = *self[s.reg.idx];
            else spill.erase(*k);
            continue;
          }
          if (d.base.cls == RC::Gpr && !d.index && self[d.base.idx]) {
            u64 v = s.isGpr() ? con[s.reg.idx] : s.isImm() ? (u64)s.imm & maskOf(ps) : 0;
            if (v && M.vt_.count(v)) out.push_back({v, *self[d.base.idx] + d.disp});
          }
          continue;
        }
        if (in.flow == Flow::Ret) {
          any = true;
          all = all && self[RAX] && *self[RAX] == 0;
          continue;
        }
        RegSet w = regEffects(in, I.x64).write;
        if (in.flow == Flow::Call) w |= I.x64 ? 0x0F07 : 0x07;
        for (int g = 0; g < 16; g++)
          if ((w >> g & 1) && g != RSP) self[g].reset(), con[g] = 0;
      }
    }
    returnsThis = any && all;
  }

  void constructors() {
    for (int i = 0; i < (int)M.classes.size(); i++)
      for (auto& t : M.classes[(size_t)i].vtables) M.vt_[t.va] = i;
    std::unordered_set<u64> virt;
    for (auto& c : M.classes)
      for (auto& t : c.vtables) virt.insert(t.methods.begin(), t.methods.end());
    std::unordered_map<u64, int> first;  // metot -> tablosunda durduğu en üst sınıf
    for (int i = 0; i < (int)M.classes.size(); i++)
      for (auto& t : M.classes[(size_t)i].vtables)
        for (u64 m : t.methods)
          if (auto [it, fresh] = first.try_emplace(m, i); !fresh && M.classes[(size_t)i].ancestors.size() < M.classes[(size_t)it->second].ancestors.size()) it->second = i;
    std::unordered_set<u64> fromVirtual;
    if (itanium)
      for (u64 v : virt)
        if (const Function* f = v ? P.functionAt(v) : nullptr; f && callsDelete(*f)) fromVirtual.insert(f->callees.begin(), f->callees.end());
    std::set<u64> funcs;
    for (auto& [va, k] : M.vt_)
      for (auto& x : P.xrefsTo(va))
        if (int f = P.functionContaining(x.from); f >= 0) funcs.insert(P.funcs[(size_t)f].va);
    for (u64 fv : funcs) {
      const Function* f = P.functionAt(fv);
      std::vector<Store> st;
      bool rt = false;
      vtableStores(*f, st, rt);
      if (virt.count(fv)) rt = false;  // kurucu sanal olamaz: tabloda duruyorsa yıkıcıdır
      else if (itanium) rt = !fromVirtual.count(fv);  // bu kuralda kurucu "this" döndürmez; yıkıcının gövdesini sanal yıkıcı çağırır
      // Taban sınıfın tablosu önce yazılır; [this+0]'a son yazılan kendi tablosudur (yıkıcıda ilk yazılan).
      int own = -1;
      for (auto& s : st)
        if (s.off == 0) {
          int k = M.vt_[s.vt];
          if (rt || own < 0) own = k;
        }
      if (own < 0) continue;
      // Türeyen sınıfın boş yıkıcısı yalnız tabanın tablosunu yazar: fonksiyon hangi sınıfın tablosunda duruyorsa onundur
      if (virt.count(fv))
        if (const auto it = first.find(fv); it != first.end() && it->second != own) {
          const auto& up = M.classes[(size_t)it->second].ancestors;
          if (std::find(up.begin(), up.end(), M.classes[(size_t)own].name) != up.end()) own = it->second;
        }
      ClassInfo& c = M.classes[(size_t)own];
      (rt ? c.ctors : c.dtors).push_back(fv);
      M.owner_.try_emplace(fv, own);
    }
  }

  void owners() {
    // Bir sanal metot, onu ilk tanımlayan sınıfa aittir: tabanlar önce işlenir.
    std::vector<int> order(M.classes.size());
    for (int i = 0; i < (int)order.size(); i++) order[(size_t)i] = i;
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return M.classes[(size_t)a].ancestors.size() < M.classes[(size_t)b].ancestors.size(); });
    for (int k : order)
      for (auto& t : M.classes[(size_t)k].vtables)
        for (u64 m : t.methods)
          if (M.owner_.try_emplace(m, k).second && t.offset) M.shift_[m] = t.offset;
  }

  // ---- COM ----
  // Girişteki ecx kullanılıyor mu? "push ecx" yalnız yer ayırır.
  bool readsEcx(const Function& f) const {
    std::vector<u8> seen(f.blocks.size(), 0);
    std::vector<u32> work{0};
    seen[0] = 1;
    while (!work.empty()) {
      const Block& b = f.blocks[work.back()];
      work.pop_back();
      bool stop = false;
      Insn in;
      for (u64 a = b.start; a < b.end && !stop && P.decode(a, in); a = in.next()) {
        const bool room = in.mn == I_push && in.op[0].isReg();
        const RegEffects e = regEffects(in, false);
        if (!room && (e.read & gprBit(RCX))) return true;
        stop = (e.write & gprBit(RCX)) || in.flow == Flow::Call;
      }
      if (!stop)
        for (u32 t : b.succ)
          if (!seen[t]) seen[t] = 1, work.push_back(t);
    }
    return false;
  }
  i32 popsOf(const Function& f) const {
    for (auto& b : f.blocks) {
      Insn in, last;
      for (u64 a = b.start; a < b.end && P.decode(a, in); a = in.next()) last = in;
      if (last.flow == Flow::Ret) return last.nops ? (i32)last.op[0].imm : 0;
    }
    return -1;
  }
  // Küçük bir fonksiyonun artırdığı ya da azalttığı sayacın nesnedeki yeri; yoksa -1
  i64 counterOf(u64 va) const {
    const Function* f = P.functionAt(va);
    if (!f || f->thunk || f->blocks.empty() || f->blocks.size() > 16) return -1;
    for (auto& b : f->blocks) {
      Insn in;
      for (u64 a = b.start; a < b.end && P.decode(a, in); a = in.next()) {
        const Operand& m = in.op[0];
        if (!m.isMem() || !m.base || m.index || m.ripRel || m.disp <= 0 || m.base.idx == RSP || m.base.idx == RBP || m.size < 4) continue;
        if (in.lock ? in.mn == I_xadd || in.mn == I_inc || in.mn == I_dec || in.mn == I_add || in.mn == I_sub : in.mn == I_inc || in.mn == I_dec) return m.disp;
      }
    }
    return -1;
  }
  void com() {
    for (auto& c : M.classes)
      for (auto& t : c.vtables) {
        if (t.methods.size() < 3) continue;
        const i64 n = counterOf(t.methods[1]);
        t.com = n > 0 && counterOf(t.methods[2]) == n && counterOf(t.methods[0]) != n;
        if (I.x64) continue;
        std::vector<std::pair<u64, i32>> plain;  // ecx'e bakmayanlar ve attıkları bayt
        for (u64 m : t.methods) {
          const Function* f = P.functionAt(m);
          if (f && !f->thunk && !f->blocks.empty() && !readsEcx(*f)) plain.push_back({m, popsOf(*f)});
        }
        auto takes = [&](size_t k, i32 bytes) { return std::any_of(plain.begin(), plain.end(), [&](auto& q) { return q.first == t.methods[k] && q.second == bytes; }); };
        const bool face = takes(0, 12) && takes(1, 4) && takes(2, 4);
        t.com = face || (t.com && takes(1, 4) && takes(2, 4));
        bool counts = t.com;
        for (size_t k = 0; k < 3; k++) counts |= takes(k, 4) && counterOf(t.methods[k]) > 0;
        if (!counts) continue;
        for (auto& [m, pops] : plain)
          if (pops >= 4) M.stack_.insert(m);
      }
  }

  static std::string shortName(const std::string& n) {
    int depth = 0;
    size_t cut = 0;
    for (size_t i = 0; i + 1 < n.size(); i++) {
      if (n[i] == '<') depth++;
      if (n[i] == '>') depth--;
      if (!depth && n[i] == ':' && n[i + 1] == ':') cut = i + 2;
    }
    std::string s = n.substr(cut);
    return s.substr(0, s.find('<'));
  }

  void names() {
    for (auto& c : M.classes) {
      std::string sn = shortName(c.name);
      for (auto& t : c.vtables) P.setAutoName(t.va, c.name + "::vftable" + (t.offset ? std::format("_{:X}", t.offset) : ""));
      for (u64 f : c.ctors) P.setAutoName(f, c.name + "::" + sn);
      for (u64 f : c.dtors) {
        const Function* fn = P.functionAt(f);
        if (itanium && fn && callsDelete(*fn)) continue;  // aşağıda, tablodaki yerine göre
        P.setAutoName(f, fn && deletesObject(*fn) ? c.name + "::`scalar deleting destructor'" : c.name + "::~" + sn);
      }
    }
    for (int k = 0; k < (int)M.classes.size(); k++) {
      ClassInfo& c = M.classes[(size_t)k];
      const std::string sn = shortName(c.name);
      static const char* const face[] = {"QueryInterface", "AddRef", "Release"};
      for (auto& t : c.vtables)
        for (size_t i = 0; i < t.methods.size(); i++) {
          u64 m = t.methods[i];
          // GCC yıkıcıyı iki kez yazar: nesneyi yıkan, ardından yıkıp belleğini de bırakan
          if (const Function* d = itanium && i + 1 < t.methods.size() ? P.functionAt(t.methods[i + 1]) : nullptr; d && m && !d->thunk && M.owner_[t.methods[i + 1]] == k && callsDelete(*d) && (dtor(c, m) || dtor(c, t.methods[i + 1]))) {
            P.setAutoName(t.methods[i + 1], c.name + "::`deleting destructor'");
            if (const Function* f = P.functionAt(m); f && !f->thunk && M.owner_[m] == k) P.setAutoName(m, c.name + "::~" + sn);
            i++;
            continue;
          }
          const Function* f = P.functionAt(m);
          if (!f || f->thunk || M.owner_[m] != k) continue;
          if (t.com && i < 3) P.setAutoName(m, std::format("{}::{}{}", c.name, face[i], t.offset ? std::format("_vt{:X}", t.offset) : ""));
          else if (deletesObject(*f)) P.setAutoName(m, c.name + "::`scalar deleting destructor'");
          else P.setAutoName(m, std::format("{}::vfunc_{}{}", c.name, i, t.offset ? std::format("_vt{:X}", t.offset) : ""));
        }
    }
  }

  static bool dtor(const ClassInfo& c, u64 f) { return std::find(c.dtors.begin(), c.dtors.end(), f) != c.dtors.end(); }
  // GCC: "operator delete" çağırıyor ya da ona atlıyor
  bool callsDelete(const Function& f) const {
    if (f.blocks.size() > 400) return false;
    for (u32 a : f.apis)
      if (I.imports[a].name.starts_with("_ZdlPv") || I.imports[a].name.starts_with("_ZdaPv")) return true;
    return std::any_of(f.callees.begin(), f.callees.end(), [&](u64 c) { return P.symbol(c).find("operator delete") != std::string::npos; });
  }
  // "if (flags & 1) operator delete(this)" kalıbı
  bool deletesObject(const Function& f) const {
    if (f.blocks.size() < 2 || f.blocks.size() > 24) return false;
    bool bit = false, del = false;
    for (u32 a : f.apis) del = del || I.imports[a].name.rfind("??3@", 0) == 0 || I.imports[a].name == "free";
    for (auto& b : f.blocks)
      for (u64 a = b.start; a < b.end;) {
        Insn in;
        if (!P.decode(a, in)) return false;
        a = in.next();
        if (in.mn == I_test && in.op[0].size == 1 && in.op[1].isImm() && in.op[1].imm == 1) bit = true;
        if (in.flow == Flow::Call && in.target()) {
          std::string n = P.symbol(in.target());
          del = del || n.find("operator delete") != n.npos;
          if (bit && !f.callees.empty()) del = true;  // isimsiz CRT: koşullu blokta tek çağrı
        }
      }
    return bit && del;
  }
};

}  // namespace

std::unique_ptr<ClassMap> ClassMap::build(Program& p) {
  auto m = std::make_unique<ClassMap>();
  Builder b(p, *m);
  b.scanMsvc();
  if (b.colSet.empty()) b.scanItanium();
  if (p.build->lang != BuildInfo::Go) b.scanAnonymous();  // Go'nun arayüz tabloları sınıf değildir
  std::sort(m->classes.begin(), m->classes.end(), [](auto& x, auto& y) { return x.name < y.name; });
  for (auto& c : m->classes) std::sort(c.vtables.begin(), c.vtables.end(), [](auto& x, auto& y) { return x.offset < y.offset; });
  b.constructors();
  b.owners();
  b.com();
  b.names();
  return m;
}

int ClassMap::byName(const std::string& n) const {
  auto it = std::lower_bound(classes.begin(), classes.end(), n, [](const ClassInfo& c, const std::string& s) { return c.name < s; });
  return it != classes.end() && it->name == n ? (int)(it - classes.begin()) : -1;
}
int ClassMap::ownerOf(u64 f) const {
  auto it = owner_.find(f);
  return it == owner_.end() ? -1 : it->second;
}
int ClassMap::thisOf(u64 f) const {
  int k = ownerOf(f);
  const auto it = shift_.find(f);
  i32 off = it == shift_.end() ? 0 : (i32)it->second;
  for (int hop = 0; hop < 8 && k >= 0 && off; hop++) {
    const BaseRef* in = nullptr;
    for (auto& b : classes[(size_t)k].bases)
      if (!b.isVirtual && b.offset <= off && (!in || b.offset > in->offset)) in = &b;
    if (!in) return -1;
    off -= in->offset, k = byName(in->name);
  }
  return off ? -1 : k;
}
int ClassMap::byVTable(u64 va) const {
  auto it = vt_.find(va);
  return it == vt_.end() ? -1 : it->second;
}

}  // namespace nester
