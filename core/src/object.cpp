// Neşter - PE olmayan kod: nesne dosyası (.obj / .o), kitaplık (.lib / .a) ve ham kod.
// Nesne dosyaları burada bağlayıcının yapacağı gibi belleğe yerleştirilir: bölümler türlerine göre dizilir, adresler
// yazılır, dışarıdan istenen adlar içe aktarma sayılır. Bundan sonrası için sıradan bir görüntüdür.
#include "nester/pe.h"

#include <windows.h>

#include "gcc.h"
#include "nester/x86.h"

namespace nester {
namespace {

constexpr u64 kObjectBase = 0x10000000;  // 32 bitlik mutlak adreslere sığar
constexpr u32 kFirst = 0x1000;           // ilk bölümün yeri; önü boş kalır
constexpr size_t kMaxObjects = 1ull << 30;

using Bytes = std::span<const u8>;
template <class T>
bool get(Bytes f, size_t at, T& v) {
  if (at > f.size() || f.size() - at < sizeof(T)) return false;
  std::memcpy(&v, f.data() + at, sizeof(T));
  return true;
}
bool sameMachine(u16 m) { return m == IMAGE_FILE_MACHINE_AMD64 || m == IMAGE_FILE_MACHINE_I386; }

constexpr u8 kBigObj[16] = {0xC7, 0xA1, 0xBA, 0xD1, 0xEE, 0xBA, 0xA9, 0x4B, 0xAF, 0x20, 0xFA, 0xF6, 0x6A, 0xA4, 0xDC, 0xB8};
constexpr u8 kIlObj[16] = {0x38, 0xFE, 0xB3, 0x0C, 0xA5, 0xD9, 0xAB, 0x4D, 0xAC, 0x9B, 0xD6, 0xB6, 0x22, 0x26, 0x53, 0xC2};

struct Head {
  enum What : u8 { No, Coff, Big, Stub, Il } what = No;  // Stub: "bu ad şu DLL'de" kaydı, Il: /GL ile derlenmiş ara kod
  u16 machine = 0;
  u32 stamp = 0, sections = 0, symbols = 0, count = 0;   // symbols, count: sembol tablosunun yeri ve kayıt sayısı
  size_t table = 0;                                      // bölüm tablosunun yeri
};

Head readHead(Bytes f) {
  Head h;
  u16 a = 0, b = 0;
  if (!get(f, 0, a) || !get(f, 2, b)) return h;
  if (!a && b == 0xFFFF) {
    u16 version = 0;
    get(f, 4, version), get(f, 6, h.machine), get(f, 8, h.stamp);
    if (!version) return h.what = f.size() >= 20 ? Head::Stub : Head::No, h;
    if (f.size() < 56) return h;
    if (!std::memcmp(f.data() + 12, kIlObj, 16)) return h.what = Head::Il, h;
    if (std::memcmp(f.data() + 12, kBigObj, 16)) return h;
    get(f, 44, h.sections), get(f, 48, h.symbols), get(f, 52, h.count);
    h.table = 56, h.what = Head::Big;
  } else {
    IMAGE_FILE_HEADER c{};
    if (!get(f, 0, c) || c.SizeOfOptionalHeader || !c.NumberOfSections || c.NumberOfSections > 0xFEFF) return h;
    if (!sameMachine(c.Machine) && c.Machine != IMAGE_FILE_MACHINE_ARM64 && c.Machine != IMAGE_FILE_MACHINE_ARMNT && c.Machine != 0xA641) return h;
    h = {Head::Coff, c.Machine, c.TimeDateStamp, c.NumberOfSections, c.PointerToSymbolTable, c.NumberOfSymbols, sizeof c};
  }
  // Türü iki baytlık bir sayı söylüyor: tabloların dosyaya sığması da aranır
  const u64 rec = h.what == Head::Big ? 20 : 18;
  if (h.table + (u64)h.sections * 40 > f.size() || h.symbols + h.count * rec > f.size()) return {};
  for (u32 i = 0; i < std::min(h.sections, 200u); i++) {
    IMAGE_SECTION_HEADER s{};
    get(f, h.table + i * 40ull, s);
    if (s.PointerToRawData && (u64)s.PointerToRawData + s.SizeOfRawData > f.size()) return {};
  }
  return h;
}

struct Sym {
  std::string name;
  u32 value = 0, tag = 0;  // tag: zayıf ad çözülemezse yerine geçen sembol
  i32 sec = 0;
  u16 type = 0;
  u8 cls = 0xFF, aux = 0;  // 0xFF: önceki sembolün ek kaydı
  bool func() const { return type >> 4 == IMAGE_SYM_DTYPE_FUNCTION; }
};
struct Sec {
  std::string name, key;  // key: birden çok nesnede aynı olan parçanın adı (COMDAT)
  u32 flags = 0, size = 0, raw = 0, rel = 0, rels = 0, rva = 0;  // raw, rel: dosyanın başına göre
  i32 with = -1;          // bağlı olduğu bölüm: o atılırsa bu da atılır
  u8 select = 0;
  bool keep = false;
};
struct Obj {
  u32 member = 0, stamp = 0;
  std::vector<Sec> secs;
  std::vector<Sym> syms;
};

// Bağlayıcının programa koymadığı, yalnız kendisi ya da hata ayıklayıcı için olan bölümler
bool forTools(const Sec& s) {
  if (s.flags & (IMAGE_SCN_LNK_REMOVE | IMAGE_SCN_LNK_INFO)) return true;
  for (const char* p : {".debug", ".drectve", ".llvm", ".chks", ".sxdata", ".gfids", ".giats", ".gljmp", ".gehcont", ".voltbl", ".retplne", ".zdebug", ".stab", ".comment"})
    if (s.name.starts_with(p)) return true;
  return false;
}
// ".text$mn", ".text.unlikely", ".rdata$r" -> ".text", ".text", ".rdata"
std::string groupOf(const std::string& n) {
  std::string g = n.substr(0, n.find('$'));
  for (const char* p : {".text.", ".rdata.", ".data.", ".bss."})
    if (g.starts_with(p)) g.resize(strlen(p) - 1);
  return g.empty() ? ".bolum" : g;
}

bool readObject(Bytes all, size_t at, size_t size, const Head& h, Obj& o) {
  const Bytes f = all.subspan(at, size);
  const bool big = h.what == Head::Big;
  const u32 rec = big ? 20 : 18;
  const size_t strings = (size_t)h.symbols + (size_t)h.count * rec;
  size_t room = f.size() * 8 + (64u << 10);  // binlerce sembol aynı uzun adı gösterebilir: küçük bir dosya belleği doldurmasın
  auto text = [&](size_t off) -> std::string {
    if (strings + off >= f.size()) return {};
    const char* p = (const char*)f.data() + strings + off;
    const size_t n = strnlen(p, std::min<size_t>(f.size() - strings - off, 16000));
    if (n > room) return {};
    return room -= n, std::string(p, n);
  };
  o.stamp = h.stamp;
  o.secs.resize(h.sections);
  for (u32 i = 0; i < h.sections; i++) {
    IMAGE_SECTION_HEADER s{};
    if (!get(f, h.table + i * 40ull, s)) return false;
    Sec& d = o.secs[i];
    d.name.assign((const char*)s.Name, strnlen((const char*)s.Name, 8));
    if (d.name.size() > 1 && d.name[0] == '/' && isdigit((u8)d.name[1])) d.name = text(strtoul(d.name.c_str() + 1, nullptr, 10));
    d.flags = s.Characteristics, d.size = s.SizeOfRawData;
    d.raw = s.PointerToRawData && !(d.flags & IMAGE_SCN_CNT_UNINITIALIZED_DATA) ? (u32)(at + s.PointerToRawData) : 0;
    if (d.raw && (u64)s.PointerToRawData + d.size > f.size()) d.size = (u32)(f.size() - std::min<size_t>(f.size(), s.PointerToRawData));
    d.rels = s.NumberOfRelocations, d.rel = (u32)(at + s.PointerToRelocations);
    if (d.flags & IMAGE_SCN_LNK_NRELOC_OVFL && d.rels == 0xFFFF)
      if (get(f, s.PointerToRelocations, d.rels) && d.rels) d.rels--, d.rel += 10;
    if (d.rel - at > f.size() || (u64)d.rels * 10 > f.size() - (d.rel - at)) d.rels = 0;
  }
  o.syms.resize(h.count);
  std::vector<u8> named(h.sections, 0);  // COMDAT bölümün ilk sembolü kendisi, ikincisi adıdır
  for (u32 i = 0; i < h.count; i++) {
    const u8* e = f.data() + h.symbols + (size_t)i * rec;
    Sym& s = o.syms[i];
    u32 lo = 0, off = 0;
    std::memcpy(&lo, e, 4), std::memcpy(&off, e + 4, 4), std::memcpy(&s.value, e + 8, 4);
    if (big) std::memcpy(&s.sec, e + 12, 4), std::memcpy(&s.type, e + 16, 2), s.cls = e[18], s.aux = e[19];
    else {
      i16 k = 0;
      std::memcpy(&k, e + 12, 2), std::memcpy(&s.type, e + 14, 2), s.cls = e[16], s.aux = e[17];
      s.sec = k;
    }
    s.name = lo ? std::string((const char*)e, strnlen((const char*)e, 8)) : text(off);
    s.aux = (u8)std::min<u32>(s.aux, h.count - 1 - i);
    if (s.cls == IMAGE_SYM_CLASS_WEAK_EXTERNAL && s.aux) std::memcpy(&s.tag, e + rec, 4);
    if (s.cls == IMAGE_SYM_CLASS_FILE && s.aux) s.name.assign((const char*)e + rec, strnlen((const char*)e + rec, (size_t)s.aux * rec));
    if (s.sec > 0 && (u32)s.sec <= h.sections) {
      Sec& d = o.secs[(size_t)s.sec - 1];
      u8& seen = named[(size_t)s.sec - 1];
      if (d.flags & IMAGE_SCN_LNK_COMDAT) {
        if (!seen && s.cls == IMAGE_SYM_CLASS_STATIC && s.aux) {
          const u8* x = e + rec;
          u16 low = 0, high = 0;
          std::memcpy(&low, x + 12, 2);
          if (big) std::memcpy(&high, x + 16, 2);
          d.select = x[14];
          if (d.select == IMAGE_COMDAT_SELECT_ASSOCIATIVE) d.with = (i32)((u32)high << 16 | low) - 1;
          seen = 1;
        } else if (seen == 1) {
          if (s.cls == IMAGE_SYM_CLASS_EXTERNAL) d.key = s.name;
          seen = 2;
        }
      }
    }
    i += s.aux;
  }
  return true;
}

// 32 bitte C adının süsü: _ad, _ad@12, @ad@8, __imp__ad@4. pops: çağrılanın yığından attığı bayt, bilinmiyorsa -1
std::string plainName(std::string n, bool x64, i32* pops = nullptr) {
  if (n.empty() || n[0] == '?') return n;
  if (const size_t k = n.rfind("@@"); k != n.npos && k && k + 2 < n.size() && n.find_first_not_of("0123456789", k + 2) == n.npos) return n.substr(0, k);  // __vectorcall
  if (x64) return n;
  const bool fast = n[0] == '@';
  if (const size_t k = n.rfind('@'); k != n.npos && k && k + 1 < n.size() && n.find_first_not_of("0123456789", k + 1) == n.npos) {
    const i32 b = atoi(n.c_str() + k + 1);
    if (pops && !fast) *pops = b;
    n.resize(k);
  }
  if (n.size() > 1 && (n[0] == '_' || fast)) n.erase(0, 1);
  return n;
}

// Kullanıcıya bir şey anlatmayan, derleyicinin kendi adları
bool privateName(const std::string& n) {
  if (n.empty() || n[0] == '$' || n[0] == '.' || (n[0] == '@' && !strchr(n.c_str() + 1, '@'))) return true;
  for (const char* p : {"??_C@", "__real@", "__xmm@", "__ymm@", "__zmm@", "??_R", "??_7", "??_8", "__unwind$", "__ehfuncinfo$", "__ehhandler$", "__catch$", "__tryblocktable$", "__unwindtable$", "__catchsym$", "__sehtable$",
                        "__unwindfunclet$", "__TI", "__CT", "_TI", "_CT", "_BADOFF", "__imp_", "@feat.", "@comp.", "@vol."})
    if (n.starts_with(p)) return true;
  for (const char* p : {"?catch$", "?dtor$", "?filt$", "?fin$", "$LN", "$unwind$", "$pdata$", "$cppxdata$", "$ip2state$", "$handlerMap$", "$tryMap$", "$stateUnwindMap$"})
    if (n.find(p) != n.npos) return true;
  return false;
}

// Arşiv üyeleri: ad, dosyadaki yer, boy
struct Member {
  std::string name;
  size_t at = 0, size = 0;
};
std::vector<Member> membersOf(Bytes f) {
  std::vector<Member> r;
  Bytes longs;
  for (size_t at = 8; at + 60 <= f.size();) {
    const char* h = (const char*)f.data() + at;
    if (h[58] != '`' || h[59] != '\n') break;
    const size_t size = strtoull(std::string(h + 48, 10).c_str(), nullptr, 10), body = at + 60;
    if (size > f.size() - body) break;
    std::string n(h, 16);
    n.resize(n.find_last_not_of(' ') + 1);
    if (n == "//") longs = f.subspan(body, size);
    else if (n != "/" && n != "/SYM64/" && n != "/<ECSYMBOLS>/" && n != "/<HYBRIDMAP>/") {
      if (n.size() > 1 && n[0] == '/' && isdigit((u8)n[1])) {
        const size_t o = strtoul(n.c_str() + 1, nullptr, 10);
        n.clear();
        for (size_t k = o; k < longs.size() && longs[k] && longs[k] != '\n'; k++) n += (char)longs[k];
      }
      if (!n.empty() && n.back() == '/') n.pop_back();
      if (const size_t k = n.find_last_of("\\/"); k != n.npos) n.erase(0, k + 1);
      r.push_back({std::move(n), body, size});
    }
    at = body + size + (size & 1);
  }
  return r;
}

}  // namespace

// ---------------------------------------------------------------- tür

Image::Kind Image::sniff(std::span<const u8> f) {
  if (f.size() >= 2 && f[0] == 'M' && f[1] == 'Z') return Pe;
  if (f.size() >= 8 && !std::memcmp(f.data(), "!<arch>\n", 8)) return Library;
  return readHead(f).what != Head::No ? Object : Raw;
}

std::string Image::kindName() const {
  switch (kind) {
    case Object: return "nesne dosyası";
    case Library: return "kitaplık (.lib)";
    case Raw: return "ham kod";
    default: return driver ? "sürücü" : dll ? "DLL" : "program";
  }
}

// ---------------------------------------------------------------- nesne dosyası ve kitaplık

bool Image::parseObjects(std::string& err) {
  const Bytes f(file);
  std::vector<Obj> objs;
  std::unordered_map<std::string, std::string> dlls;  // bağlama kaydı: ad -> DLL
  std::set<std::string> stubs;
  size_t il = 0, foreign = 0;
  auto take = [&](size_t at, size_t size, const std::string& nm) {
    const Bytes o = f.subspan(at, size);
    const Head h = readHead(o);
    if (h.what == Head::No) return;
    if (h.what == Head::Il) return void(il++);
    if (!sameMachine(h.machine) || (machine && h.machine != machine)) return void(foreign++);
    if (h.what == Head::Stub) {
      const std::string s((const char*)o.data() + 20, strnlen((const char*)o.data() + 20, o.size() - 20));
      const size_t d = 20 + s.size() + 1;
      const std::string dll = d < o.size() ? std::string((const char*)o.data() + d, strnlen((const char*)o.data() + d, o.size() - d)) : "";
      dlls.emplace(s, dll), stubs.insert(dll);
      return;
    }
    Obj x;
    x.member = (u32)members.size();
    if (!readObject(f, at, size, h, x)) return;
    machine = h.machine;
    members.push_back(nm);
    objs.push_back(std::move(x));
  };
  if (kind == Library)
    for (auto& m : membersOf(f)) take(m.at, m.size, m.name);
  else take(0, f.size(), name);
  auto many = [](size_t n, const char* what) { return std::to_string(n) + " " + what; };
  if (objs.empty()) {
    if (il) err = "Bu dosya /GL (bütün program eniyilemesi) ile derlenmiş: içinde makine kodu yok, yalnız derleyicinin ara kodu var";
    else if (!stubs.empty()) {
      std::string list;
      for (auto& d : stubs)
        if (list.size() < 60) list += (list.empty() ? "" : ", ") + d;
      err = "Bu bir bağlama kitaplığı: içinde kod yok, yalnız " + many(dlls.size(), "fonksiyonun") + " hangi DLL'de olduğu yazıyor (" + list + "). O DLL'i aç";
    } else if (foreign) err = "Desteklenmeyen işlemci türü (yalnızca x86 ve x64)";
    else err = kind == Library ? "Kitaplığın içinde nesne dosyası yok" : "Nesne dosyası okunamadı";
    return false;
  }
  if (il) warn(many(il, "nesne /GL ile derlenmiş, içlerinde makine kodu yok"));
  if (foreign) warn(many(foreign, "nesne başka bir işlemci için, atlandı"));
  x64 = machine == IMAGE_FILE_MACHINE_AMD64, base = kObjectBase, timestamp = objs[0].stamp, sectionAlign = 0x1000;
  const u32 ps = x64 ? 8 : 4;

  // Hangi bölümler programa girer: birden çok nesnede bulunan parçaların ilki
  std::unordered_set<std::string> once;
  for (auto& o : objs) {
    for (auto& s : o.secs) s.keep = s.size && !forTools(s) && !(s.flags & IMAGE_SCN_LNK_COMDAT && s.select != IMAGE_COMDAT_SELECT_ASSOCIATIVE && !s.key.empty() && !once.insert(s.key).second);
    for (int n = 0; n < 4; n++)
      for (auto& s : o.secs)
        if (s.select == IMAGE_COMDAT_SELECT_ASSOCIATIVE && s.with >= 0 && (size_t)s.with < o.secs.size() && !o.secs[(size_t)s.with].keep && o.secs[(size_t)s.with].size) s.keep = false;
  }

  // Adlar: tanımlandıkları yer
  struct Def {
    const Obj* o = nullptr;
    const Sec* s = nullptr;
    u32 value = 0;
  };
  std::unordered_map<std::string, Def> defs;
  std::map<std::string, u32> commons;  // boyu yazılmış, yeri ayrılmamış veriler
  for (auto& o : objs)
    for (auto& s : o.syms) {
      if (s.cls != IMAGE_SYM_CLASS_EXTERNAL) continue;
      if (s.sec > 0 && (size_t)s.sec <= o.secs.size()) {
        if (const Sec& d = o.secs[(size_t)s.sec - 1]; d.keep) defs.try_emplace(s.name, Def{&o, &d, s.value});
      } else if (s.sec == IMAGE_SYM_ABSOLUTE) {
        defs.try_emplace(s.name, Def{&o, nullptr, s.value});
      } else if (!s.sec && s.value) {
        commons[s.name] = std::max(commons[s.name], s.value);
      }
    }
  for (auto& [n, d] : defs) commons.erase(n);

  // Dışarıdan istenenler
  struct Ext {
    bool func = false, data = false;
    u32 cell = 0, stub = 0, var = 0;  // adresinin yazılacağı hücre, ona atlayan kod, verinin yeri
  };
  std::map<std::string, Ext> exts;
  const std::string imp = "__imp_";
  // Sembolün bağlandığı ad ya da yer. ext: dışarıdan istenen ad (süslü, __imp_ öneki atılmış)
  struct Goal {
    const Sec* s = nullptr;
    u32 value = 0;
    bool absolute = false, cell = false, lost = false;
    std::string ext;
  };
  auto resolve = [&](const Obj& o, u32 k) {
    Goal g;
    for (int hop = 0; hop < 4; hop++) {
      if (k >= o.syms.size() || o.syms[k].cls == 0xFF) return g.lost = true, g;
      const Sym& s = o.syms[k];
      if (s.sec > 0 && (size_t)s.sec <= o.secs.size() && o.secs[(size_t)s.sec - 1].keep) return g.s = &o.secs[(size_t)s.sec - 1], g.value = s.value, g;
      if (s.sec == IMAGE_SYM_ABSOLUTE) return g.absolute = true, g.value = s.value, g;
      if (const auto it = defs.find(s.name); it != defs.end() && s.cls != IMAGE_SYM_CLASS_STATIC) return g.s = it->second.s, g.value = it->second.value, g.absolute = !g.s, g;
      if (s.cls == IMAGE_SYM_CLASS_WEAK_EXTERNAL && s.aux) { k = s.tag; continue; }
      if (s.sec || (s.cls != IMAGE_SYM_CLASS_EXTERNAL && s.cls != IMAGE_SYM_CLASS_WEAK_EXTERNAL)) return g.lost = true, g;
      g.ext = s.name;
      if (g.ext.starts_with(imp)) g.ext.erase(0, imp.size()), g.cell = true;
      return g;
    }
    return g.lost = true, g;
  };
  for (auto& o : objs)
    for (auto& s : o.secs) {
      if (!s.keep) continue;
      for (u32 i = 0; i < s.rels; i++) {
        IMAGE_RELOCATION r{};
        const size_t e = s.rel + (size_t)i * 10;
        if (!get(f, e, r.VirtualAddress) || !get(f, e + 4, r.SymbolTableIndex) || !get(f, e + 8, r.Type)) break;
        const Goal g = resolve(o, r.SymbolTableIndex);
        if (g.ext.empty() || commons.count(g.ext)) continue;
        Ext& x = exts[g.ext];
        if (g.cell) { x.func = true; continue; }
        const Sym& y = o.syms[r.SymbolTableIndex];
        // Türü yazılmamış ad: çağrılıyor ya da atlanıyorsa fonksiyondur
        bool call = y.func();
        if (!call && s.raw && r.VirtualAddress && r.VirtualAddress < s.size && r.Type == (x64 ? IMAGE_REL_AMD64_REL32 : IMAGE_REL_I386_REL32)) {
          const u8* p = f.data() + s.raw + r.VirtualAddress;
          call = p[-1] == 0xE8 || p[-1] == 0xE9 || (r.VirtualAddress > 1 && p[-2] == 0x0F && (p[-1] & 0xF0) == 0x80);
        }
        (call ? x.func : x.data) = true;
      }
    }
  auto isBase = [&](const std::string& n) { return n == (x64 ? "__ImageBase" : "___ImageBase"); };
  for (auto& [n, x] : exts)
    if (x.func) x.data = false;

  // Yerleşim: aynı türden bölümler yan yana, önce kod
  struct Group {
    std::string name;
    u32 flags = 0, rva = 0, size = 0;
    int rank = 0;
    std::vector<std::pair<Obj*, Sec*>> parts;
  };
  std::vector<Group> groups;
  std::unordered_map<std::string, size_t> byName;
  for (auto& o : objs)
    for (auto& s : o.secs) {
      if (!s.keep) continue;
      const std::string n = groupOf(s.name);
      const auto [it, fresh] = byName.try_emplace(n, groups.size());
      if (fresh) groups.push_back({n});
      Group& g = groups[it->second];
      g.flags |= s.flags & (IMAGE_SCN_CNT_CODE | IMAGE_SCN_CNT_INITIALIZED_DATA | IMAGE_SCN_CNT_UNINITIALIZED_DATA | IMAGE_SCN_MEM_EXECUTE | IMAGE_SCN_MEM_READ | IMAGE_SCN_MEM_WRITE);
      if (s.flags & IMAGE_SCN_CNT_CODE) g.flags |= IMAGE_SCN_MEM_EXECUTE;
      g.parts.push_back({&o, &s});
    }
  if (!commons.empty() && byName.try_emplace(".bss", groups.size()).second) groups.push_back({".bss", IMAGE_SCN_CNT_UNINITIALIZED_DATA | IMAGE_SCN_MEM_READ | IMAGE_SCN_MEM_WRITE});
  for (auto& g : groups) {
    g.flags |= IMAGE_SCN_MEM_READ;
    g.rank = g.flags & IMAGE_SCN_MEM_EXECUTE ? 0 : g.name == ".pdata" || g.name == ".xdata" ? 2 : !(g.flags & IMAGE_SCN_MEM_WRITE) ? 1 : g.flags & IMAGE_SCN_CNT_INITIALIZED_DATA ? 3 : 4;
    std::stable_sort(g.parts.begin(), g.parts.end(), [](auto& a, auto& b) { return a.second->name < b.second->name; });
  }
  std::stable_sort(groups.begin(), groups.end(), [](auto& a, auto& b) { return a.rank < b.rank; });
  u64 top = kFirst;
  std::unordered_map<std::string, u32> commonAt;
  auto open = [&] { return top = (top + 0xFFF) & ~0xFFFull; };
  for (auto& g : groups) {
    g.rva = (u32)open();
    for (auto& [o, s] : g.parts) {
      const u32 a = (s->flags & IMAGE_SCN_ALIGN_MASK) >> 20;
      const u64 al = a ? 1ull << (a - 1) : 16;
      top = (top + al - 1) & ~(al - 1);
      s->rva = (u32)top, top += s->size;
      if (s->raw) pieces.push_back({s->rva, s->size, s->raw, o->member});
      if (top > kMaxObjects) return err = "Dosyadaki bölümler 1 GB sınırını aşıyor", false;
    }
    if (g.name == ".bss")
      for (auto& [n, size] : commons) {
        const u64 al = size >= 16 ? 16 : size >= 8 ? 8 : 4;
        top = (top + al - 1) & ~(al - 1);
        commonAt[n] = (u32)top, top += size;
        if (top > kMaxObjects) return err = "Dosyadaki bölümler 1 GB sınırını aşıyor", false;
      }
    g.size = (u32)(top - g.rva);
  }
  // Dış adlar: adres hücreleri, onlara atlayan kısa kod, dış veriler
  const u32 cellsAt = (u32)open();
  for (auto& [n, x] : exts)
    if (x.func && !isBase(n)) x.cell = (u32)top, top += ps;
  const u32 cellsEnd = (u32)top, stubsAt = (u32)open();
  for (auto& [n, x] : exts)
    if (x.func && !isBase(n)) x.stub = (u32)top, top += 8;
  const u32 stubsEnd = (u32)top, varsAt = (u32)open();
  for (auto& [n, x] : exts)
    if (x.data && !isBase(n)) x.var = (u32)top, top += 16;
  const u32 varsEnd = (u32)top;
  if (top > kMaxObjects) return err = "Dosyadaki bölümler 1 GB sınırını aşıyor", false;
  mem.assign((size_t)((top + 0xFFF) & ~0xFFFull), 0);
  std::sort(pieces.begin(), pieces.end(), [](auto& a, auto& b) { return a.rva < b.rva; });
  for (auto& p : pieces) std::memcpy(mem.data() + p.rva, f.data() + p.rawOff, p.size);

  // Adreslerin yazılması
  auto put = [&](u32 at, auto v) {
    if ((u64)at + sizeof v <= mem.size()) std::memcpy(mem.data() + at, &v, sizeof v);
  };
  auto add32 = [&](u32 at, u32 v) {
    u32 was = 0;
    if ((u64)at + 4 > mem.size()) return;
    std::memcpy(&was, mem.data() + at, 4), put(at, was + v);
  };
  for (auto& [n, x] : exts) {
    if (!x.cell) continue;
    Import m;
    i32 pops = -1;
    m.name = plainName(n, x64, &pops), m.pops = pops, m.iat = base + x.cell;
    if (const auto it = dlls.find(n); it != dlls.end()) m.dll = it->second;
    // Aynı dosyada tanımlı bir ad __imp_ ile istenmiş: hücrede onun adresi durur
    const auto own = defs.find(n);
    if (own != defs.end() && own->second.s) {
      const u64 to = base + own->second.s->rva + own->second.value;
      if (x64) put(x.cell, to);
      else put(x.cell, (u32)to);
      relocs.push_back(x.cell);
    } else {
      if (m.dll.empty()) m.dll = "dışarıda";
      imports.push_back(std::move(m));
    }
    mem[x.stub] = 0xFF, mem[x.stub + 1] = 0x25, mem[x.stub + 6] = mem[x.stub + 7] = 0xCC;
    if (x64) put(x.stub + 2, (u32)(x.cell - x.stub - 6));
    else put(x.stub + 2, (u32)(base + x.cell)), relocs.push_back(x.stub + 2);
  }
  // Hedefin görüntü başına uzaklığı; mutlak değerlerde tabandan çıkarılmış hâli
  auto target = [&](const Goal& g, u32& to) {
    if (g.lost) return false;
    if (g.absolute) return to = (u32)(g.value - base), true;
    if (g.s) return to = g.s->rva + g.value, true;
    if (isBase(g.ext)) return to = 0, true;
    if (const auto c = commonAt.find(g.ext); c != commonAt.end()) return to = c->second, true;
    const auto x = exts.find(g.ext);
    if (x == exts.end()) return false;
    return to = g.cell ? x->second.cell : x->second.func ? x->second.stub : x->second.var, true;
  };
  size_t odd = 0;
  for (auto& o : objs)
    for (auto& s : o.secs) {
      if (!s.keep || !s.raw) continue;
      for (u32 i = 0; i < s.rels; i++) {
        u32 off = 0, sym = 0, to = 0;
        u16 type = 0;
        const size_t e = s.rel + (size_t)i * 10;
        if (!get(f, e, off) || !get(f, e + 4, sym) || !get(f, e + 8, type)) break;
        if (!type || off >= s.size) continue;
        const u32 at = s.rva + off;
        fixups.push_back({at, (u32)e});
        const Goal g = resolve(o, sym);
        if (!target(g, to)) continue;
        const Group* owner = nullptr;
        for (auto& q : groups)
          if (to >= q.rva && to < q.rva + std::max(q.size, 1u)) owner = &q;
        const u32 inside = owner ? to - owner->rva : to;
        const u16 index = owner ? (u16)(owner - groups.data() + 1) : 0;
        if (x64) switch (type) {
            case IMAGE_REL_AMD64_ADDR64: {
              u64 v = 0;
              if (off + 8 <= s.size) std::memcpy(&v, mem.data() + at, 8), put(at, g.absolute ? v + g.value : v + base + to), relocs.push_back(at);
              break;
            }
            case IMAGE_REL_AMD64_ADDR32: add32(at, (u32)base + to); break;
            case IMAGE_REL_AMD64_ADDR32NB: add32(at, to); break;
            case IMAGE_REL_AMD64_REL32: case IMAGE_REL_AMD64_REL32_1: case IMAGE_REL_AMD64_REL32_2: case IMAGE_REL_AMD64_REL32_3: case IMAGE_REL_AMD64_REL32_4: case IMAGE_REL_AMD64_REL32_5:
              add32(at, to - (at + 4 + (type - IMAGE_REL_AMD64_REL32)));
              break;
            case IMAGE_REL_AMD64_SECTION: put(at, index); break;
            case IMAGE_REL_AMD64_SECREL: add32(at, inside); break;
            default: odd++;
          }
        else switch (type) {
            case IMAGE_REL_I386_DIR32: add32(at, (u32)base + to), relocs.push_back(at); break;
            case IMAGE_REL_I386_DIR32NB: add32(at, to); break;
            case IMAGE_REL_I386_REL32: add32(at, to - (at + 4)); break;
            case IMAGE_REL_I386_SECTION: put(at, index); break;
            case IMAGE_REL_I386_SECREL: add32(at, inside); break;
            default: odd++;
          }
      }
    }
  if (odd) warn(many(odd, "adres kaydı tanınmayan türde, yazılmadı"));
  std::sort(relocs.begin(), relocs.end());
  relocs.erase(std::unique(relocs.begin(), relocs.end()), relocs.end());
  std::sort(fixups.begin(), fixups.end(), [](auto& a, auto& b) { return a.rva < b.rva; });

  // Bölümler
  auto section = [&](const std::string& n, u32 a, u32 b, u32 flags, bool fromFile) {
    if (b <= a) return;
    Section s;
    s.name = n, s.rva = a, s.vsize = b - a, s.flags = flags;
    if (fromFile) {
      s.rawSize = s.vsize;
      const auto p = std::lower_bound(pieces.begin(), pieces.end(), a, [](const Piece& x, u32 v) { return x.rva < v; });
      if (p != pieces.end() && p->rva < b) s.rawOff = p->rawOff;
      s.entropy = entropyOf({mem.data() + a, b - a});
    }
    sections.push_back(std::move(s));
  };
  for (auto& g : groups) section(g.name, g.rva, g.rva + g.size, g.flags, g.rank < 4);
  constexpr u32 rd = IMAGE_SCN_MEM_READ | IMAGE_SCN_CNT_INITIALIZED_DATA;
  section(".idata", cellsAt, cellsEnd, rd, false);
  section(".dis", stubsAt, stubsEnd, IMAGE_SCN_MEM_READ | IMAGE_SCN_MEM_EXECUTE | IMAGE_SCN_CNT_CODE, false);
  section(".disveri", varsAt, varsEnd, rd | IMAGE_SCN_MEM_WRITE, false);

  // Semboller, dışa açık adlar, korunan çağrıların hedefleri, derleyici
  auto cookie = [&](const std::string& n, u32 rva) {
    const std::string p = plainName(n, x64);
    if (p == "__security_cookie") securityCookie = base + rva;
    else if (p == "__guard_check_icall_fptr") guardCheckPtr = base + rva;
    else if (p == "__guard_dispatch_icall_fptr") guardDispatchPtr = base + rva;
  };
  for (auto& [n, x] : exts)
    if (x.var) symbols.push_back({x.var, 0, plainName(n, x64), false, false}), cookie(n, x.var);
  for (auto& [n, x] : exts)
    if (isBase(n)) symbols.push_back({0, 0, "__ImageBase", false, false});
  for (auto& [n, at] : commonAt) symbols.push_back({at, 0, plainName(n, x64), false, true});
  std::map<std::pair<u16, u16>, u32> tools;
  for (auto& o : objs) {
    std::string source;
    for (auto& s : o.syms) {
      if (s.cls == 0xFF) continue;
      if (s.cls == IMAGE_SYM_CLASS_FILE) { source = s.name; continue; }
      if (s.sec == IMAGE_SYM_ABSOLUTE && s.name == "@comp.id") tools[{(u16)(s.value >> 16), (u16)s.value}]++;
      if (s.sec <= 0 || (size_t)s.sec > o.secs.size()) continue;
      const Sec& d = o.secs[(size_t)s.sec - 1];
      if (!d.keep || s.value > d.size || (s.cls != IMAGE_SYM_CLASS_EXTERNAL && s.cls != IMAGE_SYM_CLASS_STATIC && s.cls != IMAGE_SYM_CLASS_LABEL)) continue;
      const u32 rva = d.rva + s.value;
      cookie(s.name, rva);
      if ((s.cls == IMAGE_SYM_CLASS_STATIC && s.aux && !s.value && !s.func()) || privateName(s.name) || (s.cls == IMAGE_SYM_CLASS_LABEL && s.name.starts_with("L"))) continue;
      const bool code = d.flags & (IMAGE_SCN_CNT_CODE | IMAGE_SCN_MEM_EXECUTE), pub = s.cls == IMAGE_SYM_CLASS_EXTERNAL;
      const bool func = code && (s.func() || pub), own = !(d.flags & IMAGE_SCN_LNK_COMDAT) || d.select == IMAGE_COMDAT_SELECT_NODUPLICATES;
      if (code && !func) continue;
      const std::string plain = plainName(s.name, x64);
      symbols.push_back({rva, o.member, plain, func, own});
      if (pub && own) {
        Export x;
        x.name = plain, x.ordinal = (u32)exports.size() + 1, x.va = base + rva;
        exports.push_back(std::move(x));
      }
    }
    for (auto& s : o.secs) {
      if (s.name.starts_with(".llvm") && madeBy.empty()) madeBy = "Clang / LLVM";
      if (!s.name.starts_with(".gfids") || !s.raw) continue;
      for (u32 i = 0; i + 4 <= s.size; i += 4) {
        u32 k = 0, to = 0;
        if (get(f, s.raw + i, k) && k < o.syms.size() && target(resolve(o, k), to) && isCode(base + to)) guardFunctions.push_back(to);
      }
    }
  }
  std::stable_sort(symbols.begin(), symbols.end(), [](auto& a, auto& b) { return a.rva < b.rva; });
  for (auto& [t, n] : tools) rich.push_back({t.first, t.second, n});
  for (auto& g : groups)
    if (x64 && g.name == ".pdata") parseUnwind(g.rva, g.size);
  if (rich.empty()) {
    if (!x64)
      for (auto& q : gcc::frames(*this)) unwind.push_back({(u32)(q.begin - base), (u32)(q.end - base), (u32)(q.begin - base)});
    gcc::joinColdParts(*this);
  }
  return true;
}

// ---------------------------------------------------------------- ham kod

namespace {
int hexDigit(u8 c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }

// Yazıyla verilmiş baytlar: "\xfc\x48", "0xFC, 0x48", "FC 48 83 E4". Öyle değilse boş
std::vector<u8> bytesFromText(Bytes f) {
  std::vector<u8> r;
  if (f.size() < 8 || f.size() > 64u << 20) return r;
  for (size_t i = 0; i < std::min<size_t>(f.size(), 4096); i++)
    if (f[i] >= 0x80 || (f[i] < 0x20 && f[i] != '\n' && f[i] != '\r' && f[i] != '\t')) return r;
  size_t used = 0;
  for (const char mark : {'x', ' '}) {  // önce \x ve 0x ile yazılanlar, yoksa düz çiftler
    r.clear(), used = 0;
    for (size_t i = 0; i < f.size();) {
      const u8 c = f[i];
      if (mark == 'x') {
        if (i + 2 < f.size() && (c == '\\' || c == '0') && (f[i + 1] == 'x' || f[i + 1] == 'X') && hexDigit(f[i + 2]) >= 0) {
          const int a = hexDigit(f[i + 2]), b = i + 3 < f.size() ? hexDigit(f[i + 3]) : -1;
          r.push_back((u8)(b < 0 ? a : a * 16 + b));
          i += b < 0 ? 3 : 4, used += 4;
        } else {
          used += c <= ' ' || strchr(",;\"'{}", c) != nullptr, i++;
        }
      } else {
        if (c <= ' ' || c == ',') { used++, i++; continue; }
        const int a = hexDigit(c), b = i + 1 < f.size() ? hexDigit(f[i + 1]) : -1;
        if (a < 0 || b < 0) return {};
        r.push_back((u8)(a * 16 + b)), i += 2, used += 2;
      }
    }
    if (r.size() >= 4 && used * 10 >= f.size() * 6) return r;
  }
  return {};
}

// Baştan akışı izleyerek ne kadar anlamlı kod çıktığı: (iyi, kötü) komut sayısı
std::pair<int, int> readsAs(Bytes f, bool x64) {
  using namespace x86;
  int good = 0, bad = 0, prefix = 0;
  std::vector<u64> work{0};
  std::unordered_set<u64> seen;
  const u64 at = 0x10000;
  while (!work.empty() && seen.size() < 600) {
    u64 p = work.back();
    work.pop_back();
    std::array<bool, 16> thin{};  // son değeri 32 bitlik işlemle yazılmış yazmaçlar
    while (p < f.size() && seen.size() < 600 && seen.insert(p).second) {
      Insn in;
      if (!decode(f.data() + p, std::min<size_t>(f.size() - p, 15), at + p, x64, in)) { bad += 4; break; }
      const bool zero = in.len == 2 && !f[p] && !f[p + 1];
      switch (in.mn) {
        case I_in: case I_out: case I_ins: case I_outs: case I_hlt: case I_cli: case I_sti: case I_retf: case I_iret: case I_into: case I_salc: case I_jmpf: case I_callf:
        case I_aaa: case I_aas: case I_aam: case I_aad: case I_daa: case I_das: bad += 2; break;
        default: zero ? bad += 2 : good++;
      }
      // 64 bit kodun önekleri 32 bitte "dec eax" gibi görünür
      if (!x64 && in.len == 1 && f[p] >= 0x40 && f[p] <= 0x4F) prefix++;
      // 32 bit kod 64 bitte okununca yığın göstericisi ve işaretçiler yarım kalır
      for (int k = 0; k < in.nops; k++) {
        const Operand& o = in.op[k];
        if (o.isMem()) {
          bad += o.seg == (x64 ? SegFS : SegGS) ? 4 : 0;
          if (x64 && o.base.cls == RC::Gpr && !o.ripRel && in.mn != I_lea && in.mn != I_nop && thin[o.base.idx & 15]) bad += 2;
        }
      }
      if (x64) {
        const Operand& d = in.op[0];
        if (in.flow == Flow::Ret && in.nops) bad += 2;
        if (d.isReg() && d.reg.cls == RC::Gpr && (d.acc & AccW)) {
          if (d.reg.idx == RSP && d.size == 4) bad += 6;
          thin[d.reg.idx & 15] = d.size == 4;
        }
        if (in.flow == Flow::Call) thin = {};
      }
      if (const u64 t = in.target(); t && in.flow != Flow::Next) {
        if (t < at || t - at >= f.size()) bad += 2;
        else work.push_back(t - at);
      }
      if (in.flow == Flow::Ret || in.flow == Flow::Jump || in.flow == Flow::Halt || in.flow == Flow::Trap) break;
      p += in.len;
    }
  }
  if (prefix * 8 > good) bad += prefix * 2;
  return {good, bad};
}
}  // namespace

Image::RawGuess Image::guessRaw(std::span<const u8> f) {
  RawGuess g;
  const std::vector<u8> t = bytesFromText(f);
  const Bytes b = t.empty() ? f : Bytes(t);
  auto sure = [&](bool x64) {
    const auto [good, bad] = readsAs(b, x64);
    return good ? (int)(100.0 * good / (good + 5 * bad) * std::min(good, 12) / 12) : 0;
  };
  const int a = sure(true), c = sure(false);
  g.code.x64 = a >= c, g.sure = std::max(a, c), g.other = std::min(a, c);
  return g;
}

bool Image::parseRaw(std::string& err) {
  if (file.empty()) return err = "Dosya boş", false;
  if (file.size() > 256u << 20) return err = "Ham kod en çok 256 MB olabilir", false;
  const u64 most = raw.x64 ? 0x7FFFFFFF0000 : 0xFFFF0000;
  if (raw.at < kFirst || raw.at > most - file.size()) return err = std::format("Başlangıç adresi {:X} ile {:X} arasında olmalı", kFirst, most - file.size()), false;
  x64 = raw.x64, machine = x64 ? IMAGE_FILE_MACHINE_AMD64 : IMAGE_FILE_MACHINE_I386;
  base = raw.at - kFirst, entryRva = kFirst, sectionAlign = 0x1000;
  mem.assign((size_t)((kFirst + file.size() + 0xFFF) & ~0xFFFull), 0);
  std::memcpy(mem.data() + kFirst, file.data(), file.size());
  Section s;
  s.name = "kod", s.rva = kFirst, s.vsize = s.rawSize = (u32)file.size(), s.flags = IMAGE_SCN_CNT_CODE | IMAGE_SCN_MEM_EXECUTE | IMAGE_SCN_MEM_READ, s.entropy = entropyOf(file);
  sections.push_back(std::move(s));
  return true;
}

bool Image::parseOther(const RawCode* as, std::string& err) {
  if (kind == Raw)
    if (auto t = bytesFromText(file); !t.empty()) file = std::move(t), kind = sniff(file);
  if (kind == Raw) {
    if (!as) return err = "Bu bir Windows programı değil (MZ imzası yok)", false;
    raw = *as;
    return parseRaw(err);
  }
  return kind == Pe ? parseHeaders(err) : parseObjects(err);
}

}  // namespace nester
