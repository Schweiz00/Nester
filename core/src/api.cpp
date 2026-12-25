#include "nester/api.h"
#include "nester/debuginfo.h"
#include "nester/usertypes.h"

#include <mutex>

namespace nester {

int ApiParam::sizeOfCode(const std::string& c, bool x64) {
  const int ps = x64 ? 8 : 4;
  if (c.empty() || c == "v") return 0;
  if (c[0] == 'p' || c[0] == 'h') return ps;
  if (c[0] == 'z') return c.size() > 1 ? atoi(c.c_str() + 1) : ps;
  if (c.size() > 1 && c[1] == 'n') return ps;
  return c.size() > 1 ? c[1] - '0' : ps;
}

namespace {
std::vector<std::string_view> split(std::string_view s, char c) {
  std::vector<std::string_view> v;
  for (size_t i = 0; i <= s.size();) {
    size_t j = s.find(c, i);
    if (j == s.npos) j = s.size();
    v.push_back(s.substr(i, j - i));
    i = j + 1;
  }
  return v;
}

// GCC ve MinGW'nin C++ çalışma zamanı: SDK başlıklarında yoktur, adlar Itanium ABI'sindeki gibidir
constexpr std::string_view kItanium =
    "__cxa_allocate_exception|c|pv:void*|un:size_t size\n"
    "__cxa_free_exception|c|v:void|pv:void* istisna\n"
    "__cxa_throw|c|v:void|pv:void* istisna|pz:std::type_info* tip|pf:void (*)(void*) yikici\n"
    "__cxa_init_primary_exception|c|pv:void*|pv:void* istisna|pz:std::type_info* tip|pf:void (*)(void*) yikici\n"
    "__cxa_begin_catch|c|pv:void*|pv:void* istisna\n"
    "__cxa_get_exception_ptr|c|pv:void*|pv:void* istisna\n"
    "__cxa_end_catch|c|v:void\n"
    "__cxa_rethrow|c|v:void\n"
    "__cxa_current_exception_type|c|pz:std::type_info*\n"
    "__cxa_guard_acquire|c|i4:int|pi8:int64_t* koruma\n"
    "__cxa_guard_release|c|v:void|pi8:int64_t* koruma\n"
    "__cxa_guard_abort|c|v:void|pi8:int64_t* koruma\n"
    "__cxa_atexit|c|i4:int|pf:void (*)(void*) func|pv:void* arg|pv:void* dso\n"
    "__cxa_thread_atexit|c|i4:int|pf:void (*)(void*) func|pv:void* arg|pv:void* dso\n"
    "__cxa_pure_virtual|c|v:void\n"
    "__cxa_deleted_virtual|c|v:void\n"
    "__cxa_bad_cast|c|v:void\n"
    "__cxa_bad_typeid|c|v:void\n"
    "__cxa_throw_bad_array_new_length|c|v:void\n"
    "__cxa_call_unexpected|c|v:void|pv:void* istisna\n"
    "__cxa_call_terminate|c|v:void|pv:void* istisna\n"
    "__cxa_demangle|c|pc1:char*|pc1:const char* name|pc1:char* output|pun:size_t* length|pi4:int* status\n"
    "__dynamic_cast|c|pv:void*|pv:const void* nesne|pz:std::type_info* tip|pz:std::type_info* istenen|in:ptrdiff_t fark\n"
    "_Unwind_Resume|c|v:void|pv:void* istisna\n"
    "_ZSt9terminatev|c|v:void\n"
    "_Znwy|c|pv:void*|un:size_t size\n"
    "_Znwj|c|pv:void*|un:size_t size\n"
    "_Znay|c|pv:void*|un:size_t size\n"
    "_Znaj|c|pv:void*|un:size_t size\n"
    "_ZdlPv|c|v:void|pv:void* block\n"
    "_ZdaPv|c|v:void|pv:void* block\n"
    "_ZdlPvy|c|v:void|pv:void* block|un:size_t size\n"
    "_ZdlPvj|c|v:void|pv:void* block|un:size_t size\n"
    "_ZdaPvy|c|v:void|pv:void* block|un:size_t size\n"
    "_ZdaPvj|c|v:void|pv:void* block|un:size_t size\n";

struct Db {
  std::vector<u8> text;
  std::unordered_map<std::string_view, std::string_view> lines;  // ad -> satır
  std::unordered_map<std::string_view, std::unique_ptr<ApiProto>> cache;
  std::mutex m;

  Db() {
    std::string err;
    if (!readFile(moduleDir() + L"\\data\\api.txt", text, err)) return;
    lines.reserve(16384);
    add({(const char*)text.data(), text.size()});
    add(kItanium);
  }
  void add(std::string_view s) {
    for (size_t i = 0; i < s.size();) {
      size_t j = s.find('\n', i);
      if (j == s.npos) j = s.size();
      std::string_view ln = s.substr(i, j - i);
      if (size_t b = ln.find('|'); b != ln.npos) lines.emplace(ln.substr(0, b), ln);
      i = j + 1;
    }
  }
};
Db& db() {
  static Db d;
  return d;
}

ApiParam parseParam(std::string_view s) {
  ApiParam p;
  size_t c = s.find(':');
  if (c == s.npos) return p;
  std::string_view k = s.substr(0, c);
  s.remove_prefix(c + 1);
  if (!k.empty() && (k[0] == '>' || k[0] == '&' || k[0] == '<')) {
    p.dir = k[0] == '>' ? 'o' : k[0] == '&' ? 'b' : 'i';
    k.remove_prefix(1);
    if (!k.empty() && k[0] == '{') {
      const std::string l(k.substr(1, k.find('}') - 1));
      k.remove_prefix(k.find('}') + 1);
      const char* q = l.c_str();
      if (*q == '=') {
        p.lenMul = (u32)atoi(q + 1);
      } else {
        if (*q == '*') p.lenPtr = true, q++;
        p.lenArg = (i8)atoi(q);
        if ((q = strchr(q, '*')) != nullptr) p.lenMul = (u32)atoi(q + 1);
      }
    }
  }
  p.code = k;
  size_t sp = s.rfind(' ');
  if (sp != s.npos && sp + 1 < s.size()) p.type = s.substr(0, sp), p.name = s.substr(sp + 1);
  else p.type = s;
  return p;
}

// guid.txt: "onaltılık16bayt ad" satırları, sıralı
struct Guids {
  struct Hash {
    size_t operator()(const std::array<u64, 2>& k) const { return (size_t)(k[0] * 0x9E3779B97F4A7C15ull ^ k[1]); }
  };
  std::unordered_map<std::array<u64, 2>, std::string, Hash> names;
  Guids() {
    std::vector<u8> text;
    std::string err;
    if (!readFile(moduleDir() + L"\\data\\guid.txt", text, err)) return;
    names.reserve(text.size() / 60);
    for (std::string_view ln : split({(const char*)text.data(), text.size()}, '\n')) {
      if (ln.size() < 34) continue;
      std::array<u64, 2> k{};
      for (size_t i = 0; i < 32; i++) ((u8*)k.data())[i / 2] |= (u8)((ln[i] <= '9' ? ln[i] - '0' : ln[i] - 'A' + 10) << (i & 1 ? 0 : 4));
      names.emplace(k, ln.substr(33));
    }
  }
};

// structs.txt ve callbacks.txt: "ad|diğer adlar|..." satırları
struct Table {
  std::vector<u8> text;
  std::unordered_map<std::string_view, std::string_view> lines;  // ad ya da diğer ad -> satır
  std::unordered_map<const char*, std::unique_ptr<ApiStruct>> structs;
  std::unordered_map<std::string, std::unique_ptr<ApiStruct>> linked;  // "YAPI@bag"
  std::unordered_map<const char*, std::unique_ptr<ApiProto>> protos;
  std::mutex m;

  explicit Table(const wchar_t* file) {
    std::string err;
    if (!readFile(moduleDir() + L"\\data\\" + file, text, err)) return;
    for (std::string_view ln : split({(const char*)text.data(), text.size()}, '\n')) {
      const size_t a = ln.find('|'), b = a == ln.npos ? a : ln.find('|', a + 1);
      if (b == ln.npos) continue;
      lines[ln.substr(0, a)] = ln;
      if (b > a + 1)
        for (std::string_view n : split(ln.substr(a + 1, b - a - 1), ' ')) lines.emplace(n, ln);
    }
  }
  std::string_view find(std::string_view n) const {
    auto it = lines.find(n);
    return it == lines.end() ? std::string_view{} : it->second;
  }
};
Table& structs() {
  static Table t(L"structs.txt");
  return t;
}
Table& callbacks() {
  static Table t(L"callbacks.txt");
  return t;
}
std::string_view bare(std::string_view s) {  // "const struct X*" -> "X"
  for (std::string_view p : {"const ", "struct ", "union "})
    if (s.starts_with(p)) s.remove_prefix(p.size());
  while (!s.empty() && (s.back() == '*' || s.back() == ' ')) s.remove_suffix(1);
  if (s.ends_with(" const")) s.remove_suffix(6);
  return s;
}
}  // namespace

const ApiStruct* findStruct(const std::string& type) {
  if (const UserTypes* u = scopeTypes())
    if (const ApiStruct* s = u->structure(bare(type))) return s;
  if (const DebugInfo* d = scopeDebug())
    if (const ApiStruct* s = d->structure(bare(type))) return s;
  Table& t = structs();
  std::string_view n = bare(type), ln = t.find(n);
  if (const size_t c = n.find('@'); c != n.npos) {
    const ApiStruct* s = findStruct(std::string(n.substr(0, c)));
    if (!s) return nullptr;
    std::lock_guard lk(t.m);
    auto& slot = t.linked[std::string(n)];
    if (!slot) {
      slot = std::make_unique<ApiStruct>(*s);
      slot->name = n;
      i32 at[2]{};
      for (auto& q : s->f)
        if (q.name == n.substr(c + 1)) at[0] = q.off[0], at[1] = q.off[1];
      for (auto& q : slot->f) q.off[0] -= at[0], q.off[1] -= at[1];
      slot->size[0] = slot->size[1] = 0;
    }
    return slot.get();
  }
  for (std::string_view p : {"LPC", "LP", "PC", "P"})
    if (ln.empty() && n.size() > p.size() + 2 && n.starts_with(p) && isupper((unsigned char)n[p.size()])) ln = t.find(n.substr(p.size()));
  if (ln.empty()) return nullptr;
  std::lock_guard lk(t.m);
  auto& slot = t.structs[ln.data()];
  if (!slot) {
    slot = std::make_unique<ApiStruct>();
    const auto f = split(ln, '|');
    auto num = [](std::string_view s) { return (u32)strtoul(std::string(s).c_str(), nullptr, 10); };
    slot->name = f[0];
    slot->size[0] = num(f[2]), slot->size[1] = num(f[3]);
    for (size_t i = 4; i < f.size(); i++) {
      std::string_view s = f[i];
      ApiField q;
      u32 v[4];
      for (u32& p : v) {
        const size_t c = s.find(',');
        p = num(s.substr(0, c)), s.remove_prefix(c + 1);
      }
      q.off[0] = (i32)v[0], q.off[1] = (i32)v[1], q.size[0] = v[2], q.size[1] = v[3];
      const size_t c = s.find(':'), e = s.rfind(' ');
      q.code = s.substr(0, c), q.type = s.substr(c + 1, e - c - 1), q.name = s.substr(e + 1);
      if (q.code.ends_with("[]")) q.array = true, q.code.resize(q.code.size() - 2);
      slot->f.push_back(std::move(q));
    }
    if (!slot->f.empty())
      if (const ApiField& q = slot->f.back(); q.array && (u32)q.off[0] + q.size[0] + 8 > slot->size[0]) {
        const int z = q.code == "z" ? 0 : ApiParam::sizeOfCode(q.code, true);
        slot->open = z ? (u32)z == q.size[0] : (u32)q.off[1] + q.size[1] >= slot->size[1];
        if (!z)  // yapı dizisi: tek eleman mı?
          if (const std::string_view l2 = t.find(q.type); !l2.empty()) slot->open = num(split(l2, '|')[2]) == q.size[0];
      }
  }
  return slot.get();
}

const ApiStruct* findStructSized(const std::string& type, i64 size, bool x64) {
  const ApiStruct* s = findStruct(type);
  const int w = x64 ? 0 : 1;
  if (!s || s->open || s->size[w] == (u32)size) return s;
  std::string n = s->name;
  const char c = n.size() > 3 && (n.back() == 'A' || n.back() == 'W') && isupper((unsigned char)n[n.size() - 2]) ? n.back() : 0;
  if (c) n.pop_back();
  n += "EX";
  if (c) n += c;
  const ApiStruct* k = findStruct(n);
  return k && k->size[w] == (u32)size ? k : s;
}

std::string structName(const std::string& type) {
  const ApiStruct* s = findStruct(type);
  const std::string_view n = bare(type);
  if (const UserTypes* u = scopeTypes(); u && s && u->structure(n) == s) return s->name;
  if (const DebugInfo* d = scopeDebug(); d && s && d->structure(n) == s) return s->name;
  if (!s || n.find('@') != n.npos) return std::string(n);
  if (n.starts_with("_") || n.starts_with("tag")) return s->name;
  if (type.find('*') != type.npos && structs().find(n).data() == structs().find(s->name).data()) return std::string(n);
  for (std::string_view p : {"LPC", "LP", "PC", "NP", "P"})
    if (n.size() > p.size() + 2 && n.starts_with(p))
      if (const std::string_view r = n.substr(p.size()); structs().find(r).data() == structs().find(s->name).data()) return std::string(r);
  return type.find('*') == type.npos && structs().find(n).data() == structs().find(s->name).data() && !n.starts_with("LP") && !n.starts_with("P") ? std::string(n) : s->name;
}

std::string apiTypeCode(const std::string& name) {
  static const std::unordered_map<std::string, std::string> all = [] {
    std::unordered_map<std::string, std::string> m;
    auto see = [&](std::string_view part, bool named) {  // ">{1*2}pw2:LPWSTR lpszFilter"
      if (!part.empty() && (part[0] == '>' || part[0] == '&' || part[0] == '<')) part.remove_prefix(1);
      if (!part.empty() && part[0] == '{') part.remove_prefix(std::min(part.find('}'), part.size() - 1) + 1);
      const size_t c = part.find(':');
      if (c == part.npos) return;
      const std::string_view code = part.substr(0, c);
      std::string_view type = part.substr(c + 1);
      if (named)
        if (const size_t sp = type.rfind(' '); sp != type.npos) type = type.substr(0, sp);
      if (type.empty() || code.empty() || code[0] == 'z' || code.find('[') != code.npos || type.find_first_of(" *[(") != type.npos) return;
      m.emplace(type, code);
    };
    for (auto& [n, ln] : db().lines) {
      const auto f = split(ln, '|');
      for (size_t i = 2; i < f.size(); i++) see(f[i], i > 2);
    }
    for (auto& [n, ln] : structs().lines) {
      const auto f = split(ln, '|');
      if (n != f[0]) continue;
      for (size_t i = 4; i < f.size(); i++) {
        std::string_view s = f[i];
        for (int k = 0; k < 4; k++) s.remove_prefix(std::min(s.find(',') + 1, s.size()));
        see(s, true);
      }
    }
    for (auto& [n, ln] : callbacks().lines) m[std::string(n)] = "pf";
    return m;
  }();
  auto it = all.find(name);
  return it == all.end() ? std::string() : it->second;
}

const ApiProto* findCallback(const std::string& type) {
  if (const UserTypes* u = scopeTypes())
    if (const ApiProto* p = u->callback(type)) return p;
  if (const DebugInfo* d = scopeDebug())
    if (const ApiProto* p = d->callback(bare(type))) return p;
  Table& t = callbacks();
  const std::string_view ln = t.find(bare(type));
  if (ln.empty()) return nullptr;
  std::lock_guard lk(t.m);
  auto& slot = t.protos[ln.data()];
  if (!slot) {
    slot = std::make_unique<ApiProto>();
    const auto f = split(ln, '|');
    slot->name = f[0];
    slot->conv = f.size() > 2 && !f[2].empty() ? f[2][0] : 's';
    if (f.size() > 3) {
      const size_t c = f[3].find(':');
      slot->ret.code = f[3].substr(0, c);
      if (c != f[3].npos) slot->ret.type = f[3].substr(c + 1);
    }
    for (size_t i = 4; i < f.size(); i++) slot->params.push_back(parseParam(f[i]));
  }
  return slot.get();
}

std::vector<std::string> apiNames() {
  std::vector<std::string> r;
  for (auto& [n, l] : db().lines) r.emplace_back(n);
  std::sort(r.begin(), r.end());
  return r;
}

const std::string& guidName(const u8* at) {
  static const Guids g;
  static const std::string none;
  std::array<u64, 2> k;
  std::memcpy(k.data(), at, 16);
  const auto it = g.names.find(k);
  return it == g.names.end() ? none : it->second;
}

const ApiProto* findApi(const std::string& raw) {
  Db& d = db();
  auto find = [&](std::string_view n) -> const ApiProto* {
    auto it = d.lines.find(n);
    if (it == d.lines.end()) return nullptr;
    std::lock_guard lk(d.m);
    auto& slot = d.cache[it->first];
    if (!slot) {
      slot = std::make_unique<ApiProto>();
      const std::vector<std::string_view> f = split(it->second, '|');
      slot->name = f[0];
      slot->conv = f.size() > 1 && !f[1].empty() ? f[1][0] : 's';
      if (f.size() > 2) {
        std::string_view r = f[2];  // dönüş tipinde ad yok
        size_t c = r.find(':');
        slot->ret.code = r.substr(0, c);
        if (c != r.npos) slot->ret.type = r.substr(c + 1);
      }
      for (size_t i = 3; i < f.size(); i++) slot->params.push_back(parseParam(f[i]));
    }
    return slot.get();
  };
  if (raw.empty() || raw[0] == '?' || raw[0] == '#') return nullptr;
  std::string_view n = raw;
  if (const ApiProto* p = find(n)) return p;
  for (std::string_view pre : {"__imp_", "_o_", "_imp_"})
    if (n.starts_with(pre))
      if (const ApiProto* p = find(n.substr(pre.size()))) return p;
  if (n.starts_with("Zw"))
    if (const ApiProto* p = find("Nt" + std::string(n.substr(2)))) return p;
  if (n.size() > 1 && n[0] == '_')
    if (const ApiProto* p = find(n.substr(1))) return p;
  return nullptr;
}

// ---------------------------------------------------------------- görev etiketleri

namespace {
struct Rule {
  const char* prefix;  // sonunda '$' varsa tam eşleşme
  const char* id;
};
const ApiTag kTags[] = {
    {"dosya", "Dosya işlemleri"},
    {"kayit", "Kayıt defteri"},
    {"ag", "Ağ iletişimi"},
    {"surec", "Süreç ve iş parçacığı"},
    {"bellek", "Bellek yönetimi"},
    {"enjeksiyon", "Başka sürece müdahale"},
    {"kripto", "Şifreleme / özet"},
    {"modul", "Modül ve API yükleme"},
    {"servis", "Windows servisleri"},
    {"pencere", "Pencere ve arayüz"},
    {"cizim", "Grafik / çizim"},
    {"girdi", "Klavye ve fare"},
    {"pano", "Pano"},
    {"ekran", "Ekran görüntüsü"},
    {"yetki", "Yetki ve güvenlik"},
    {"kullanici", "Kullanıcı ve sistem bilgisi"},
    {"hataayik", "Hata ayıklayıcı denetimi"},
    {"zaman", "Zaman"},
    {"esitleme", "Eşzamanlama"},
    {"kaynak", "Gömülü kaynaklar"},
    {"com", "COM / OLE"},
    {"calistir", "Program çalıştırma"},
    {"konsol", "Konsol"},
    {"metin", "Metin işleme"},
    {"istisna", "Hata yakalama"},
    {"yazici", "Yazdırma"},
    {"ses", "Ses ve medya"},
    {"matematik", "Matematik"},
};
// Sıra önemli: ilk uyan kural geçerlidir.
const Rule kRules[] = {
    {"IsDebuggerPresent$", "hataayik"}, {"CheckRemoteDebuggerPresent$", "hataayik"}, {"OutputDebugString", "hataayik"}, {"DebugBreak", "hataayik"},
    {"NtQueryInformationProcess$", "hataayik"}, {"NtSetInformationThread$", "hataayik"}, {"DebugActiveProcess", "hataayik"}, {"ContinueDebugEvent$", "hataayik"},
    {"WaitForDebugEvent", "hataayik"},
    {"WriteProcessMemory$", "enjeksiyon"}, {"ReadProcessMemory$", "enjeksiyon"}, {"CreateRemoteThread", "enjeksiyon"}, {"VirtualAllocEx", "enjeksiyon"},
    {"VirtualProtectEx$", "enjeksiyon"}, {"QueueUserAPC", "enjeksiyon"}, {"SetThreadContext$", "enjeksiyon"}, {"Wow64SetThreadContext$", "enjeksiyon"},
    {"NtUnmapViewOfSection$", "enjeksiyon"}, {"NtMapViewOfSection$", "enjeksiyon"}, {"NtWriteVirtualMemory$", "enjeksiyon"}, {"NtCreateThreadEx$", "enjeksiyon"},
    {"RtlCreateUserThread$", "enjeksiyon"}, {"NtQueueApcThread", "enjeksiyon"}, {"SetWindowsHook", "girdi"}, {"UnhookWindowsHook", "girdi"},
    {"ShellExecute", "calistir"}, {"CreateProcess", "calistir"}, {"WinExec$", "calistir"}, {"system$", "calistir"}, {"_wsystem$", "calistir"}, {"_popen$", "calistir"},
    {"_wpopen$", "calistir"}, {"_spawn", "calistir"}, {"_execl", "calistir"}, {"_execv", "calistir"},
    {"GetAsyncKeyState$", "girdi"}, {"GetKeyState$", "girdi"}, {"GetKeyboard", "girdi"}, {"keybd_event$", "girdi"}, {"mouse_event$", "girdi"}, {"SendInput$", "girdi"},
    {"MapVirtualKey", "girdi"}, {"GetCursorPos$", "girdi"}, {"SetCursorPos$", "girdi"}, {"RegisterRawInputDevices$", "girdi"}, {"GetRawInput", "girdi"}, {"BlockInput$", "girdi"},
    {"RegisterHotKey$", "girdi"},
    {"OpenClipboard$", "pano"}, {"GetClipboardData$", "pano"}, {"SetClipboardData$", "pano"}, {"EmptyClipboard$", "pano"}, {"CloseClipboard$", "pano"}, {"AddClipboard", "pano"},
    {"BitBlt$", "ekran"}, {"PrintWindow$", "ekran"}, {"StretchBlt$", "ekran"}, {"GetDIBits$", "ekran"}, {"CreateCompatible", "cizim"},
    {"Crypt", "kripto"}, {"BCrypt", "kripto"}, {"NCrypt", "kripto"}, {"Cert", "kripto"}, {"PFX", "kripto"}, {"SystemFunction036$", "kripto"}, {"RtlGenRandom$", "kripto"},
    {"OpenSCManager", "servis"}, {"CreateService", "servis"}, {"OpenService", "servis"}, {"StartService", "servis"}, {"ControlService", "servis"}, {"DeleteService$", "servis"},
    {"ChangeServiceConfig", "servis"}, {"QueryService", "servis"}, {"RegisterServiceCtrlHandler", "servis"}, {"SetServiceStatus$", "servis"}, {"EnumServices", "servis"},
    {"RegisterClass", "pencere"}, {"RegisterWindowMessage", "pencere"}, {"RegisterDeviceNotification", "pencere"}, {"RegisterEventSource", "servis"}, {"RegisterApplication", "surec"},
    {"RegisterWaitFor", "esitleme"}, {"Reg", "kayit"}, {"SHGetValue", "kayit"}, {"SHSetValue", "kayit"}, {"NtSetValueKey$", "kayit"}, {"NtOpenKey", "kayit"}, {"NtCreateKey$", "kayit"},
    {"NtQueryValueKey$", "kayit"}, {"NtDeleteKey$", "kayit"},
    {"WinHttp", "ag"}, {"Internet", "ag"}, {"Http", "ag"}, {"Ftp", "ag"}, {"URLDownload", "ag"}, {"WSA", "ag"}, {"socket$", "ag"}, {"connect$", "ag"}, {"bind$", "ag"},
    {"listen$", "ag"}, {"accept$", "ag"}, {"send$", "ag"}, {"sendto$", "ag"}, {"recv$", "ag"}, {"recvfrom$", "ag"}, {"closesocket$", "ag"}, {"ioctlsocket$", "ag"},
    {"setsockopt$", "ag"}, {"getsockopt$", "ag"}, {"select$", "ag"}, {"shutdown$", "ag"}, {"htons$", "ag"}, {"htonl$", "ag"}, {"ntohs$", "ag"}, {"ntohl$", "ag"},
    {"inet_", "ag"}, {"Inet", "ag"}, {"gethostby", "ag"}, {"gethostname$", "ag"}, {"getaddrinfo$", "ag"}, {"GetAddrInfo", "ag"}, {"freeaddrinfo$", "ag"}, {"FreeAddrInfo", "ag"},
    {"getpeername$", "ag"}, {"getsockname$", "ag"}, {"Dns", "ag"}, {"GetAdapters", "ag"}, {"Icmp", "ag"}, {"GetTcp", "ag"}, {"GetExtendedTcp", "ag"}, {"NetShare", "ag"}, {"WNet", "ag"},
    {"AdjustToken", "yetki"}, {"OpenProcessToken$", "yetki"}, {"OpenThreadToken$", "yetki"}, {"LookupPrivilege", "yetki"}, {"GetToken", "yetki"}, {"SetToken", "yetki"},
    {"DuplicateToken", "yetki"}, {"Impersonate", "yetki"}, {"RevertToSelf$", "yetki"}, {"LogonUser", "yetki"}, {"CheckTokenMembership$", "yetki"}, {"AllocateAndInitializeSid$", "yetki"},
    {"SetSecurity", "yetki"}, {"GetSecurity", "yetki"}, {"InitializeSecurityDescriptor$", "yetki"}, {"ConvertStringSecurity", "yetki"}, {"ConvertSid", "yetki"}, {"SetEntriesInAcl", "yetki"},
    {"IsUserAnAdmin$", "yetki"}, {"RtlAdjustPrivilege$", "yetki"}, {"Lsa", "yetki"}, {"Cred", "yetki"},
    {"CreateFileMapping", "bellek"}, {"MapViewOfFile", "bellek"}, {"UnmapViewOfFile", "bellek"}, {"OpenFileMapping", "bellek"},
    {"CreateFile", "dosya"}, {"ReadFile", "dosya"}, {"WriteFile", "dosya"}, {"DeleteFile", "dosya"}, {"CopyFile", "dosya"}, {"MoveFile", "dosya"}, {"FindFirstFile", "dosya"},
    {"FindNextFile", "dosya"}, {"FindClose$", "dosya"}, {"SetFile", "dosya"}, {"GetFile", "dosya"}, {"CreateDirectory", "dosya"}, {"RemoveDirectory", "dosya"}, {"GetTempPath", "dosya"},
    {"GetTempFileName", "dosya"}, {"GetFullPathName", "dosya"}, {"GetLongPathName", "dosya"}, {"GetShortPathName", "dosya"}, {"FlushFileBuffers$", "dosya"}, {"LockFile", "dosya"},
    {"UnlockFile", "dosya"}, {"GetDrive", "dosya"}, {"GetLogicalDrive", "dosya"}, {"GetDiskFreeSpace", "dosya"}, {"GetVolume", "dosya"}, {"SetEndOfFile$", "dosya"}, {"Path", "dosya"},
    {"SHFileOperation", "dosya"}, {"SHCreateDirectory", "dosya"}, {"SHGetFolderPath", "dosya"}, {"SHGetKnownFolderPath$", "dosya"}, {"SHGetSpecialFolder", "dosya"}, {"DeviceIoControl$", "dosya"},
    {"ReadDirectoryChanges", "dosya"}, {"SetCurrentDirectory", "dosya"}, {"GetCurrentDirectory", "dosya"}, {"NtCreateFile$", "dosya"}, {"NtOpenFile$", "dosya"}, {"NtReadFile$", "dosya"},
    {"NtWriteFile$", "dosya"}, {"NtDeleteFile$", "dosya"}, {"GetOpenFileName", "dosya"}, {"GetSaveFileName", "dosya"}, {"fopen", "dosya"}, {"_wfopen", "dosya"}, {"_fsopen$", "dosya"},
    {"_wfsopen$", "dosya"}, {"fread", "dosya"}, {"fwrite", "dosya"}, {"fclose", "dosya"}, {"fseek", "dosya"}, {"_fseeki64", "dosya"}, {"ftell", "dosya"}, {"_ftelli64", "dosya"}, {"fgets", "dosya"},
    {"fgetc$", "dosya"}, {"fputc$", "dosya"}, {"fgetpos$", "dosya"}, {"fsetpos$", "dosya"}, {"ungetc$", "dosya"}, {"setvbuf$", "dosya"}, {"fflush$", "dosya"}, {"_get_stream_buffer_pointers$", "dosya"},
    {"_open", "dosya"}, {"_wopen", "dosya"}, {"_read$", "dosya"}, {"_write$", "dosya"}, {"_close$", "dosya"}, {"remove$", "dosya"}, {"_unlink", "dosya"}, {"_wunlink$", "dosya"}, {"rename$", "dosya"},
    {"_stat", "dosya"}, {"_wstat", "dosya"}, {"_mkdir$", "dosya"}, {"_lock_file$", "dosya"}, {"_unlock_file$", "dosya"},
    {"FindResource", "kaynak"}, {"LoadResource$", "kaynak"}, {"LockResource$", "kaynak"}, {"SizeofResource$", "kaynak"}, {"EnumResource", "kaynak"}, {"UpdateResource", "kaynak"},
    {"BeginUpdateResource", "kaynak"}, {"EndUpdateResource", "kaynak"},
    {"LoadLibrary", "modul"}, {"GetProcAddress$", "modul"}, {"GetModuleHandle", "modul"}, {"GetModuleFileName", "modul"}, {"FreeLibrary", "modul"}, {"LdrLoadDll$", "modul"},
    {"LdrGetProcedureAddress", "modul"}, {"LdrGetDllHandle", "modul"}, {"EnumProcessModules", "modul"}, {"GetModuleBaseName", "modul"}, {"GetModuleInformation$", "modul"},
    {"VirtualAlloc$", "bellek"}, {"VirtualFree", "bellek"}, {"VirtualProtect$", "bellek"}, {"VirtualQuery", "bellek"}, {"Heap", "bellek"}, {"GetProcessHeap$", "bellek"}, {"GlobalAlloc$", "bellek"},
    {"GlobalFree$", "bellek"}, {"GlobalLock$", "bellek"}, {"GlobalUnlock$", "bellek"}, {"LocalAlloc$", "bellek"}, {"LocalFree$", "bellek"}, {"RtlAllocateHeap$", "bellek"}, {"RtlFreeHeap$", "bellek"},
    {"NtAllocateVirtualMemory$", "bellek"}, {"NtFreeVirtualMemory$", "bellek"}, {"NtProtectVirtualMemory$", "bellek"}, {"malloc$", "bellek"}, {"calloc$", "bellek"}, {"realloc$", "bellek"},
    {"free$", "bellek"}, {"_aligned_", "bellek"}, {"??2@", "bellek"}, {"_Znw", "bellek"}, {"_Zna", "bellek"}, {"_ZdlPv", "bellek"}, {"_ZdaPv", "bellek"}, {"??3@", "bellek"}, {"??_U@", "bellek"}, {"??_V@", "bellek"}, {"memcpy", "bellek"}, {"memmove", "bellek"}, {"memset$", "bellek"},
    {"GetSystemTime", "zaman"}, {"GetLocalTime$", "zaman"}, {"GetTickCount", "zaman"}, {"QueryPerformance", "zaman"}, {"Sleep", "zaman"}, {"FileTimeTo", "zaman"}, {"SystemTimeTo", "zaman"},
    {"SetTimer$", "zaman"}, {"KillTimer$", "zaman"}, {"timeGetTime$", "zaman"}, {"_time", "zaman"}, {"time$", "zaman"}, {"clock$", "zaman"}, {"_localtime", "zaman"}, {"localtime", "zaman"},
    {"strftime$", "zaman"}, {"NtDelayExecution$", "zaman"}, {"GetTimeZone", "zaman"}, {"_Xtime", "zaman"}, {"_Thrd_sleep", "zaman"},
    {"CreateToolhelp32Snapshot$", "surec"}, {"Process32", "surec"}, {"Module32", "surec"}, {"Thread32", "surec"}, {"EnumProcesses$", "surec"}, {"OpenProcess$", "surec"}, {"TerminateProcess$", "surec"},
    {"GetExitCode", "surec"}, {"CreateThread", "surec"}, {"_beginthread", "surec"}, {"ExitThread$", "surec"}, {"SuspendThread$", "surec"}, {"ResumeThread$", "surec"}, {"OpenThread$", "surec"},
    {"GetCurrentProcess", "surec"}, {"GetCurrentThread", "surec"}, {"GetThreadContext$", "surec"}, {"QueryFullProcessImageName", "surec"}, {"NtOpenProcess$", "surec"}, {"NtTerminateProcess$", "surec"},
    {"ExitProcess$", "surec"}, {"SetPriorityClass$", "surec"}, {"SetThreadPriority$", "surec"}, {"TlsAlloc$", "surec"}, {"TlsGetValue", "surec"}, {"TlsSetValue$", "surec"}, {"Fls", "surec"},
    {"GetProcess", "surec"}, {"CreatePipe$", "surec"}, {"CreateNamedPipe", "surec"}, {"ConnectNamedPipe$", "surec"}, {"PeekNamedPipe$", "surec"},
    {"CreateMutex", "esitleme"}, {"OpenMutex", "esitleme"}, {"ReleaseMutex$", "esitleme"}, {"CreateEvent", "esitleme"}, {"SetEvent$", "esitleme"}, {"ResetEvent$", "esitleme"},
    {"WaitFor", "esitleme"}, {"MsgWaitFor", "esitleme"}, {"InitializeCriticalSection", "esitleme"}, {"EnterCriticalSection$", "esitleme"}, {"LeaveCriticalSection$", "esitleme"},
    {"DeleteCriticalSection$", "esitleme"}, {"TryEnterCriticalSection$", "esitleme"}, {"AcquireSRW", "esitleme"}, {"ReleaseSRW", "esitleme"}, {"InitializeSRW", "esitleme"}, {"CreateSemaphore", "esitleme"},
    {"ReleaseSemaphore$", "esitleme"}, {"Interlocked", "esitleme"}, {"InitOnce", "esitleme"}, {"_Mtx_", "esitleme"}, {"_Cnd_", "esitleme"}, {"WakeAll", "esitleme"}, {"WakeConditionVariable$", "esitleme"},
    {"SleepConditionVariable", "esitleme"},
    {"GetUserName", "kullanici"}, {"GetComputerName", "kullanici"}, {"GetSystemInfo$", "kullanici"}, {"GetNativeSystemInfo$", "kullanici"}, {"GetVersion", "kullanici"}, {"RtlGetVersion$", "kullanici"},
    {"GlobalMemoryStatus", "kullanici"}, {"GetSystemMetrics$", "kullanici"}, {"GetSystemDirectory", "kullanici"}, {"GetWindowsDirectory", "kullanici"}, {"GetEnvironment", "kullanici"},
    {"SetEnvironmentVariable", "kullanici"}, {"ExpandEnvironmentStrings", "kullanici"}, {"getenv", "kullanici"}, {"NtQuerySystemInformation$", "kullanici"}, {"SystemParametersInfo", "kullanici"},
    {"NetUser", "kullanici"}, {"NetLocalGroup", "kullanici"}, {"EnumDisplay", "kullanici"}, {"GetLocaleInfo", "kullanici"}, {"GetUserDefault", "kullanici"}, {"GetCommandLine", "kullanici"},
    {"IsProcessorFeaturePresent$", "kullanici"}, {"GetStartupInfo", "kullanici"}, {"ExitWindows", "kullanici"}, {"InitiateSystemShutdown", "kullanici"},
    {"CompareFileTime$", "zaman"}, {"Co", "com"}, {"Ole", "com"}, {"SysAllocString", "com"}, {"SysFreeString$", "com"}, {"SafeArray", "com"}, {"Variant", "com"}, {"CLSIDFrom", "com"}, {"StringFromGUID2$", "com"},
    {"GetConsole", "konsol"}, {"SetConsole", "konsol"}, {"WriteConsole", "konsol"}, {"ReadConsole", "konsol"}, {"AllocConsole$", "konsol"}, {"FreeConsole$", "konsol"}, {"AttachConsole$", "konsol"},
    {"GetStdHandle$", "konsol"}, {"SetStdHandle$", "konsol"}, {"printf", "konsol"}, {"wprintf", "konsol"}, {"puts$", "konsol"}, {"putchar$", "konsol"}, {"getchar$", "konsol"}, {"_getch", "konsol"},
    {"__stdio_common_vfprintf", "konsol"}, {"__stdio_common_vfwprintf", "konsol"}, {"__acrt_iob_func$", "konsol"}, {"gets", "konsol"},
    {"SetUnhandledExceptionFilter$", "istisna"}, {"UnhandledExceptionFilter$", "istisna"}, {"RaiseException$", "istisna"}, {"AddVectored", "istisna"}, {"_CxxThrowException$", "istisna"},
    {"RtlVirtualUnwind$", "istisna"}, {"RtlLookupFunctionEntry$", "istisna"}, {"RtlCaptureContext$", "istisna"}, {"GetLastError$", "istisna"}, {"SetLastError$", "istisna"}, {"FormatMessage", "istisna"},
    {"MiniDumpWriteDump$", "istisna"}, {"abort$", "istisna"}, {"terminate$", "istisna"},
    {"StartDoc", "yazici"}, {"OpenPrinter", "yazici"}, {"PrintDlg", "yazici"}, {"EndDoc$", "yazici"}, {"StartPage$", "yazici"}, {"EndPage$", "yazici"},
    {"PlaySound", "ses"}, {"wave", "ses"}, {"mci", "ses"}, {"Beep$", "ses"}, {"DirectSound", "ses"}, {"MessageBeep$", "ses"},
    {"TextOut", "cizim"}, {"DrawText", "cizim"}, {"BeginPaint$", "cizim"}, {"EndPaint$", "cizim"}, {"GetDC", "cizim"}, {"ReleaseDC$", "cizim"}, {"CreateFont", "cizim"}, {"CreatePen$", "cizim"},
    {"CreateSolidBrush$", "cizim"}, {"SelectObject$", "cizim"}, {"DeleteObject$", "cizim"}, {"DeleteDC$", "cizim"}, {"FillRect$", "cizim"}, {"Rectangle$", "cizim"}, {"Gdip", "cizim"}, {"Gdiplus", "cizim"},
    {"SetBkMode$", "cizim"}, {"SetTextColor$", "cizim"}, {"SetBkColor$", "cizim"}, {"GetDeviceCaps$", "cizim"}, {"GetStockObject$", "cizim"}, {"D3D", "cizim"}, {"CreateDXGI", "cizim"}, {"Direct3D", "cizim"},
    {"LoadIcon", "pencere"}, {"LoadCursor", "pencere"}, {"LoadString", "kaynak"}, {"LoadImage", "pencere"}, {"LoadBitmap", "kaynak"}, {"LoadMenu", "pencere"}, {"LoadAccelerators", "pencere"},
    {"MultiByteToWideChar$", "metin"}, {"WideCharToMultiByte$", "metin"}, {"lstr", "metin"}, {"str", "metin"}, {"wcs", "metin"}, {"_str", "metin"}, {"_wcs", "metin"}, {"sprintf", "metin"}, {"swprintf", "metin"},
    {"_snprintf", "metin"}, {"_snwprintf", "metin"}, {"__stdio_common_vs", "metin"}, {"wsprintf", "metin"}, {"wvsprintf", "metin"}, {"CharUpper", "metin"}, {"CharLower", "metin"}, {"CharNext", "metin"},
    {"CompareString", "metin"}, {"LCMapString", "metin"}, {"GetStringType", "metin"}, {"atoi", "metin"}, {"atof$", "metin"}, {"atol", "metin"}, {"_atoi64$", "metin"}, {"_itoa", "metin"}, {"_ultoa", "metin"},
    {"tolower$", "metin"}, {"toupper$", "metin"}, {"isalpha$", "metin"}, {"isdigit$", "metin"}, {"isspace$", "metin"}, {"isalnum$", "metin"}, {"memcmp$", "metin"}, {"memchr$", "metin"}, {"RtlInitUnicodeString", "metin"},
    {"sin", "matematik"}, {"cos", "matematik"}, {"tan", "matematik"}, {"sqrt", "matematik"}, {"pow", "matematik"}, {"exp", "matematik"}, {"log", "matematik"}, {"floor", "matematik"}, {"ceil", "matematik"},
    {"fmod", "matematik"}, {"atan", "matematik"}, {"rand$", "matematik"}, {"srand$", "matematik"}, {"abs$", "matematik"},
    {"CreateWindow", "pencere"}, {"DestroyWindow$", "pencere"}, {"ShowWindow$", "pencere"}, {"UpdateWindow$", "pencere"}, {"MoveWindow$", "pencere"}, {"SetWindow", "pencere"}, {"GetWindow", "pencere"},
    {"FindWindow", "pencere"}, {"EnumWindows$", "pencere"}, {"EnumChildWindows$", "pencere"}, {"EnumThreadWindows$", "pencere"}, {"GetForegroundWindow$", "pencere"}, {"SetForegroundWindow$", "pencere"},
    {"GetMessage", "pencere"}, {"PeekMessage", "pencere"}, {"TranslateMessage$", "pencere"}, {"TranslateAccelerator", "pencere"}, {"DispatchMessage", "pencere"}, {"DefWindowProc", "pencere"},
    {"PostMessage", "pencere"}, {"SendMessage", "pencere"}, {"PostQuitMessage$", "pencere"}, {"PostThreadMessage", "pencere"}, {"MessageBox", "pencere"}, {"DialogBox", "pencere"}, {"CreateDialog", "pencere"},
    {"EndDialog$", "pencere"}, {"GetDlg", "pencere"}, {"SetDlg", "pencere"}, {"SendDlg", "pencere"}, {"IsDialogMessage", "pencere"}, {"IsWindow", "pencere"}, {"EnableWindow$", "pencere"}, {"SetFocus$", "pencere"},
    {"GetFocus$", "pencere"}, {"GetClientRect$", "pencere"}, {"ClientToScreen$", "pencere"}, {"ScreenToClient$", "pencere"}, {"InvalidateRect$", "pencere"}, {"CreateMenu$", "pencere"}, {"CreatePopupMenu$", "pencere"},
    {"AppendMenu", "pencere"}, {"InsertMenu", "pencere"}, {"TrackPopupMenu", "pencere"}, {"GetMenu", "pencere"}, {"SetMenu", "pencere"}, {"CheckMenuItem$", "pencere"}, {"EnableMenuItem$", "pencere"},
    {"DestroyMenu$", "pencere"}, {"DrawMenuBar$", "pencere"}, {"DestroyIcon$", "pencere"}, {"Shell_NotifyIcon", "pencere"}, {"InitCommonControls", "pencere"}, {"ImageList_", "pencere"}, {"SetScroll", "pencere"},
    {"GetScroll", "pencere"}, {"SetCapture$", "pencere"}, {"ReleaseCapture$", "pencere"}, {"CallWindowProc", "pencere"}, {"Dwm", "pencere"}, {"DragQueryFile", "pencere"}, {"DragAcceptFiles$", "pencere"},
};
}  // namespace

const ApiTag* apiTag(const std::string& name) {
  std::string_view n = name;
  for (std::string_view pre : {"__imp_", "_o_"})
    if (n.starts_with(pre)) n.remove_prefix(pre.size());
  if (n.starts_with("Zw")) return apiTag("Nt" + std::string(n.substr(2)));
  for (auto& r : kRules) {
    std::string_view p = r.prefix;
    bool exact = p.back() == '$';
    if (exact) p.remove_suffix(1);
    if (p == "Co" && n.size() > 2 && !std::isupper((u8)n[2])) continue;  // CoCreateInstance evet, CopyRect hayır
    if (exact ? n == p : n.starts_with(p))
      for (auto& t : kTags)
        if (!strcmp(t.id, r.id)) return &t;
  }
  return nullptr;
}

bool apiKeeps(const std::string& name, int param) {
  static const std::unordered_map<std::string_view, std::vector<int>> m = {
      {"CreateThread", {3}}, {"CreateRemoteThread", {4}}, {"_beginthread", {2}}, {"_beginthreadex", {3}}, {"QueueUserWorkItem", {1}}, {"CreateThreadpoolWork", {1}},
      {"CreateThreadpoolTimer", {1}}, {"CreateThreadpoolWait", {1}}, {"CreateTimerQueueTimer", {3}}, {"RegisterWaitForSingleObject", {3}}, {"QueueUserAPC", {2}},
      {"ReadFile", {4}}, {"WriteFile", {4}}, {"ReadFileEx", {1, 3}}, {"WriteFileEx", {1, 3}}, {"DeviceIoControl", {7}}, {"ConnectNamedPipe", {1}}, {"LockFileEx", {5}},
      {"ReadDirectoryChangesW", {1, 6}}, {"WSARecv", {1, 5}}, {"WSASend", {1, 5}}, {"AcceptEx", {7}}, {"SetWindowLongPtrA", {2}}, {"SetWindowLongPtrW", {2}}, {"SetWindowLongA", {2}},
      {"SetWindowLongW", {2}}, {"SetPropA", {2}}, {"SetPropW", {2}}, {"TlsSetValue", {1}}, {"FlsSetValue", {1}}, {"InitializeCriticalSection", {0}}, {"InitializeCriticalSectionEx", {0}},
      {"InitializeCriticalSectionAndSpinCount", {0}}, {"InitializeConditionVariable", {0}}, {"InitializeSRWLock", {0}}, {"CreateFiber", {2}}, {"setvbuf", {1}}, {"CreateWindowExA", {11}},
      {"CreateWindowExW", {11}}, {"AddVectoredExceptionHandler", {1}}, {"SetServiceStatus", {}}, {"StartServiceCtrlDispatcherA", {}}, {"NtCreateThreadEx", {5}}, {"RtlCreateUserThread", {7}}};
  auto it = m.find(name);
  return it != m.end() && std::find(it->second.begin(), it->second.end(), param) != it->second.end();
}

}  // namespace nester
