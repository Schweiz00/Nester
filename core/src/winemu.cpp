#include "winemu.h"

#include <windows.h>

#include <mutex>
#include <optional>

#include "nester/api.h"
#include "seh64.h"

namespace nester {
using namespace x86;

namespace {

std::string lower(std::string s) {
  for (char& c : s) c = (char)tolower((unsigned char)c);
  return s;
}
std::wstring lower(std::wstring s) {
  for (wchar_t& c : s) c = c < 0x80 ? (wchar_t)tolower(c) : c;
  return s;
}

// Yalnız dosya adı: incelenen program \\sunucu\pay\x.dll gibi bir yol verse de ağa ya da başka bir klasöre gidilmez
std::string plainName(std::string s) {
  if (const size_t k = s.find_last_of("\\/:"); k != s.npos) s = s.substr(k + 1);
  while (!s.empty() && (s.back() == ' ' || s.back() == '.')) s.pop_back();
  for (unsigned char c : s)
    if (!isalnum(c) && c != '.' && c != '_' && c != '-' && c != '+' && c != ' ') return {};
  return s.size() > 120 ? std::string() : lower(s);
}
std::string dllName(std::string s) {
  s = plainName(std::move(s));
  if (!s.empty() && s.find('.') == s.npos) s += ".dll";
  return s;
}

std::wstring systemDir(bool x64) {
  wchar_t b[MAX_PATH]{};
  if (x64 || !GetSystemWow64DirectoryW(b, MAX_PATH)) GetSystemDirectoryW(b, MAX_PATH);
  return b;
}

// Ayrıştırılmış sistem DLL'leri bir kez okunur, bütün koşular paylaşır
std::shared_ptr<const Image> systemImage(const std::string& name, bool x64) {
  static std::mutex m;
  static std::map<std::pair<std::string, bool>, std::shared_ptr<const Image>> cache;
  std::lock_guard lk(m);
  auto [it, fresh] = cache.try_emplace({name, x64});
  if (fresh) {
    std::string err;
    auto img = Image::load(systemDir(x64) + L"\\" + toWide(name), err);
    if (img && img->x64 == x64) it->second = img;
  }
  return it->second;
}

// api-ms-win-crt-runtime-l1-1-0 -> ucrtbase.dll (Windows'un kendi eşleme tablosundan)
std::string apiSetHost(std::string name) {
  static const std::unordered_map<std::string, std::string> map = [] {
    std::unordered_map<std::string, std::string> m;
    std::string err;
    std::vector<u8> f;
    wchar_t b[MAX_PATH]{};
    GetSystemDirectoryW(b, MAX_PATH);
    auto img = Image::load(std::wstring(b) + L"\\apisetschema.dll", err);
    const Section* s = nullptr;
    if (img)
      for (auto& q : img->sections)
        if (q.name == ".apiset") s = &q;
    if (!s) return m;
    const u64 at = img->base + s->rva;
    auto text = [&](u32 off, u32 bytes) {
      std::string r;
      for (u32 i = 0; i + 1 < bytes && i < 512; i += 2) {
        u16 c = 0;
        img->read(at + off + i, c);
        r += (char)c;
      }
      return lower(r);
    };
    u32 h[7]{};
    if (!img->read(at, h) || h[0] != 6) return m;
    for (u32 i = 0; i < std::min(h[3], 20000u); i++) {
      u32 e[6]{}, v[5]{};
      if (!img->read(at + h[4] + (u64)i * 24, e) || !e[5] || !img->read(at + e[4], v)) continue;
      m[text(e[1], e[3])] = text(v[3], v[4]);
    }
    return m;
  }();
  name = lower(name);
  if (name.size() > 4 && name.ends_with(".dll")) name.resize(name.size() - 4);
  if (name.rfind("api-", 0) && name.rfind("ext-", 0)) return {};
  const size_t k = name.rfind('-');  // sondaki alt sürüm eşlemeye katılmaz
  auto it = map.find(name.substr(0, k));
  if (it != map.end()) return it->second;
  if (name.find("-crt-") != name.npos) return "ucrtbase.dll";
  return name.rfind("api-ms-win-core", 0) == 0 ? "kernelbase.dll" : "";
}

// Korumalı alanlarda ve sanal makinelerde bulunan DLL'ler: gerçek bir bilgisayarda yüklenemezler
bool trapDll(const std::string& n) {
  static const std::unordered_set<std::string> k = {"sbiedll.dll", "sbiedllx.dll", "cuckoomon.dll", "api_log.dll", "dir_watch.dll", "vmcheck.dll", "wpespy.dll", "pstorec.dll",
                                                    "cmdvrt32.dll", "cmdvrt64.dll", "cwsandbox.dll", "sxin.dll", "snxhk.dll", "snxhk64.dll", "avghookx.dll", "avghooka.dll", "vboxhook.dll", "vboxmrxnp.dll", "vmhgfs.dll"};
  return k.count(n) != 0;
}

constexpr u32 kSlot = 64, kMadeSlots = 0x2000, kSpare = 256;
constexpr u64 kShared = 0x7FFE0000;
constexpr u64 kInvalid = ~0ull;
constexpr u64 kLastRet = 0x7DFF0000;  // Emulator::call'ın dönüş adresi: iç içe çağrının sınırı

constexpr u32 kSuccess = 0, kAccess = 0xC0000005, kBreakpoint = 0x80000003, kSingleStep = 0x80000004, kGuard = 0x80000001;

u64 up(u64 v, u64 a) { return (v + a - 1) & ~(a - 1); }

}  // namespace

// ---------------------------------------------------------------- API'ler

struct FakeWindows::Impl {
  FakeWindows& w;
  Emulator& e;
  const bool x64;
  const int p;  // işaretçi boyu
  bool wide = false;   // çağrılan adın sonu W
  bool jumped = false; // yanıt ip'yi kendisi kurdu
  const Fn* fn = nullptr;
  const Module* mod = nullptr;
  u64 from = 0;        // çağrının döneceği adres

  struct Handle {
    enum Kind : u8 { File, Section, Event, Thread, Process, Token, Debug, Snapshot, Other } kind = Other;
    int file = -1;
    u64 pos = 0, size = 0;
    bool image = false, ran = false;
    bool inherit = false, keep = false;  // keep: kapatılmaya karşı korumalı
    u64 start = 0, param = 0;
    u32 code = 0;
  };
  std::map<u64, Handle> handles;
  u64 nextHandle = 0x84;
  std::vector<bool> tlsUsed = std::vector<bool>(1088), flsUsed = std::vector<bool>(1088);
  std::map<u32, u64> flsVal;
  std::vector<std::pair<u64, u64>> veh;  // tutamaç, işleyici
  bool hidden = false;                   // ana iş parçacığı hata ayıklayıcıdan gizlendi (ThreadHideFromDebugger)
  u64 unhandled = 0, nextVeh = 0x5C0010;
  std::unordered_map<u64, u64> blocks;   // yığın blokları ve boyları
  std::map<std::wstring, std::wstring> env;
  std::wstring self, dir, cmd;
  u64 cmdA = 0, cmdW = 0, envW = 0, envA = 0;
  u32 build = 19045;
  u64 now = 0;     // başlangıç zamanı (FILETIME)
  u64 crt = 0;     // C kitaplığının değişkenleri (_fmode, __argv ...)
  int depth = 0;   // iç içe istisna
  u32 seed = 1;

  Impl(FakeWindows& win, Emulator& emu) : w(win), e(emu), x64(emu.x64()), p(emu.ptr()) {}

  const Image& I() const { return w.I; }
  u64 nano() const { return w.nano(); }

  // ---- bellek ve metin ----
  u64 ptr(u64 at) const { return x64 ? e.get<u64>(at) : e.get<u32>(at); }
  void setPtr(u64 at, u64 v) const {
    if (at) e.write(at, &v, (size_t)p);
  }
  template <class T>
  void set(u64 at, T v) const {
    if (at) e.put<T>(at, v);
  }
  std::string text(u64 at, bool wd, size_t max = 0x8000) const {
    if (!at) return {};
    return wd ? toUtf8(e.readWide(at, max)) : e.readString(at, max);
  }
  std::string text(u64 at) const { return text(at, wide); }
  // Metni yazar; cap harf sayısı (sondaki sıfır dahil). Yazılan harf sayısını döndürür.
  size_t put(u64 at, std::wstring_view t, size_t cap, bool wd) const {
    if (!at || !cap) return 0;
    const size_t n = std::min(t.size(), cap - 1);
    if (wd) {
      std::vector<wchar_t> b(t.begin(), t.begin() + (ptrdiff_t)n);
      b.push_back(0), e.write(at, b.data(), b.size() * 2);
    } else {
      std::string b;
      for (size_t i = 0; i < n; i++) b += t[i] < 0x100 ? (char)t[i] : '?';
      b += '\0', e.write(at, b.data(), b.size());
    }
    return n;
  }
  // GetModuleFileName gibi: sığarsa uzunluğu, sığmazsa gereken boyu döndürenler
  u64 give(u64 at, std::wstring_view t, u64 cap) {
    if (t.size() + 1 > cap || !at) return t.size() + 1;
    put(at, t, (size_t)cap, wide);
    return t.size();
  }
  std::wstring unicode(u64 us) const {  // UNICODE_STRING
    if (!us) return {};
    const u16 n = e.get<u16>(us);
    const u64 b = ptr(us + (u64)p);
    std::wstring s(n / 2, 0);
    if (!e.read(b, s.data(), s.size() * 2)) return {};
    return s;
  }
  std::string ansi(u64 as) const {
    if (!as) return {};
    std::string s(e.get<u16>(as), 0);
    if (!e.read(ptr(as + (u64)p), s.data(), s.size())) return {};
    return s;
  }
  void setUnicode(u64 at, u64 buf, size_t chars) const { set<u16>(at, (u16)(chars * 2)), set<u16>(at + 2, (u16)(chars * 2 + 2)), setPtr(at + (u64)p, buf); }
  u64 wideText(std::wstring_view s) {
    const u64 a = e.alloc(s.size() * 2 + 2);
    put(a, s, s.size() + 1, true);
    return a;
  }
  u64 narrowText(std::wstring_view s) {
    const u64 a = e.alloc(s.size() + 1);
    put(a, s, s.size() + 1, false);
    return a;
  }

  void error(u32 c) const { e.put<u32>(e.teb() + (x64 ? 0x68 : 0x34), c); }
  u32 error() const { return e.get<u32>(e.teb() + (x64 ? 0x68 : 0x34)); }
  u64 fail(u32 c, u64 r = 0) const { return error(c), r; }

  u64 handle(Handle h) {
    const u64 v = nextHandle;
    nextHandle += 4;
    handles[v] = h;
    return v;
  }
  Handle* get(u64 h, int kind = -1) {
    auto it = handles.find(h);
    return it == handles.end() || (kind >= 0 && it->second.kind != kind) ? nullptr : &it->second;
  }

  // ---- bellek bölgeleri ----
  void region(u64 va, u64 size, u32 state, u32 prot, u32 type, u64 alloc) {
    auto& m = w.regs_;
    const u64 end = va + size;
    cut(va), cut(end);
    u32 first = prot;
    if (auto it = m.find(va); it != m.end()) first = it->second.first;
    m.erase(m.lower_bound(va), m.lower_bound(end));
    m[va] = {va, size, alloc, state, prot, type, first};
  }
  void cut(u64 at) {  // bölgeyi verilen adreste ikiye böler
    auto& m = w.regs_;
    auto it = m.upper_bound(at);
    if (it == m.begin()) return;
    --it;
    Region& r = it->second;
    if (at <= r.va || at >= r.va + r.size) return;
    Region hi = r;
    hi.va = at, hi.size = r.va + r.size - at, r.size = at - r.va;
    m[at] = hi;
  }
  Region* owner(u64 at) {
    auto it = w.regs_.upper_bound(at);
    if (it == w.regs_.begin()) return nullptr;
    --it;
    return at < it->second.va + it->second.size ? &it->second : nullptr;
  }
  bool vacant(u64 va, u64 size) {
    if (!va || va + size < va) return false;
    auto it = w.regs_.upper_bound(va);
    if (it != w.regs_.end() && it->first < va + size) return false;
    if (it == w.regs_.begin()) return true;
    --it;
    return it->second.va + it->second.size <= va;
  }
  u64 valloc(u64 at, u64 size, u32 type, u32 prot) {
    if (!size || size > 0x40000000) return fail(8);
    if (at) {
      const u64 lo = type & 0x2000 ? at & ~0xFFFFull : at & ~0xFFFull, n = up(at + size, 0x1000) - lo;
      if (type & 0x2000) {
        if (!vacant(lo, n)) return fail(487);
        e.map(lo, (size_t)n), region(lo, n, type & 0x1000 ? 0x1000 : 0x2000, prot, 0x20000, lo);
        return lo;
      }
      Region* r = owner(lo);
      if (!r || lo + n > r->va + r->size) {
        if (r || !vacant(lo, n)) {
          if (!r) return fail(487);
        } else return fail(487);
      }
      region(lo, n, 0x1000, prot, r->type, r->alloc);
      return lo;
    }
    const u64 n = up(size, 0x1000), top = x64 ? 0x0000'0220'0000'0000 : 0x5F000000;
    u64 a = w.nextAlloc_;
    while (!vacant(a, n)) {
      a += 0x10000;
      if (a + n > top) return fail(8);
    }
    w.nextAlloc_ = up(a + n, 0x10000) + (x64 ? 0x30000 : 0);
    e.map(a, (size_t)n), region(a, n, type & 0x1000 || !(type & 0x2000) ? 0x1000 : 0x2000, prot, 0x20000, a);
    return a;
  }
  bool vfree(u64 at, u64 size, u32 type) {
    Region* r = owner(at & ~0xFFFull);
    if (!r) return error(487), false;
    if (type & 0x4000) {
      const u64 lo = at & ~0xFFFull, n = size ? up(at + size, 0x1000) - lo : r->size;
      region(lo, n, 0x2000, 1, r->type, r->alloc);
      return true;
    }
    const u64 base = r->alloc;
    if (base != at) return error(487), false;
    std::vector<std::pair<u64, u64>> gone;
    for (auto& [a, q] : w.regs_)
      if (q.alloc == base) gone.push_back({a, q.size});
    for (auto& [a, n] : gone) w.regs_.erase(a);
    e.unmap(base, 0);
    return true;
  }
  bool vprotect(u64 at, u64 size, u32 prot, u32* old) {
    const u64 lo = at & ~0xFFFull, n = up(at + std::max<u64>(size, 1), 0x1000) - lo;
    Region* r = owner(lo);
    if (!r) return error(487), false;
    if (old) *old = r->prot;
    for (u64 a = lo; a < lo + n;) {
      Region* q = owner(a);
      if (!q) return error(487), false;
      const u64 end = std::min(q->va + q->size, lo + n), next = end;
      region(a, end - a, q->state, prot, q->type, q->alloc);
      a = next;
    }
    e.protect(lo, (size_t)n, prot & 0x100 ? Emulator::Prot::Guard : (prot & 0xFF) == 1 ? Emulator::Prot::NoAccess : Emulator::Prot::Normal);
    return true;
  }
  u64 vquery(u64 at, u64 out) {
    const u64 a = at & ~0xFFFull;
    u64 alloc = 0, size = 0;
    u32 state = 0x10000, prot = 1, type = 0, first = 0;
    if (Region* r = owner(a)) {
      alloc = r->alloc, size = r->va + r->size - a, state = r->state, prot = r->state == 0x2000 ? 0 : r->prot, type = r->type, first = r->first;
    } else {
      auto it = w.regs_.upper_bound(a);
      if (it == w.regs_.end()) {
        if (a >= (x64 ? 0x7FFF'FFFF'0000ull : 0x7FFF0000ull)) return 0;
        size = (x64 ? 0x7FFF'FFFF'0000ull : 0x7FFF0000ull) - a;
      } else size = it->first - a;
    }
    if (x64) {
      u8 z[48]{};
      e.write(out, z, sizeof z);
      set<u64>(out, a), set<u64>(out + 8, alloc), set<u32>(out + 16, first), set<u64>(out + 24, size), set<u32>(out + 32, state), set<u32>(out + 36, prot), set<u32>(out + 40, type);
      return 48;
    }
    set<u32>(out, (u32)a), set<u32>(out + 4, (u32)alloc), set<u32>(out + 8, first), set<u32>(out + 12, (u32)size), set<u32>(out + 16, state), set<u32>(out + 20, prot), set<u32>(out + 24, type);
    return 28;
  }

  // ---- yığın ----
  u64 halloc(u64 n) {
    if (n > 0x04000000) return fail(8);
    const u64 a = e.alloc((size_t)std::max<u64>(n, 1));
    if (a) blocks[a] = n;
    return a;
  }
  u64 hrealloc(u64 at, u64 n) {
    if (!at) return halloc(n);
    auto it = blocks.find(at);
    const u64 had = it == blocks.end() ? 0 : it->second;
    if (it != blocks.end() && n <= had) return it->second = n, at;
    const u64 a = halloc(n);
    copy(a, at, std::min(had, n));
    return a;
  }
  bool copy(u64 to, u64 src, u64 n) {
    if (n > 0x10000000) return false;
    std::vector<u8> b((size_t)n);
    return e.read(src, b.data(), b.size()) && e.write(to, b.data(), b.size());
  }

  // ---- dosyalar ----
  std::wstring full(std::wstring q) const {
    for (const wchar_t* k : {L"\\??\\", L"\\\\?\\", L"\\\\.\\"})
      if (q.rfind(k, 0) == 0 && q.size() > 6 && q[5] == L':') q = q.substr(4);
    const std::wstring lo = lower(q);
    if (lo.rfind(L"\\systemroot\\", 0) == 0) q = L"C:\\Windows\\" + q.substr(12);
    else if (lo.rfind(L"\\knowndlls32\\", 0) == 0) q = L"C:\\Windows\\System32\\" + q.substr(13);
    else if (lo.rfind(L"\\knowndlls\\", 0) == 0) q = L"C:\\Windows\\System32\\" + q.substr(11);
    else if (q.size() < 2 || (q[1] != L':' && q[0] != L'\\')) q = dir + L"\\" + q;
    for (wchar_t& c : q)
      if (c == L'/') c = L'\\';
    return q;
  }
  int fileOf(const std::wstring& path) {
    const std::wstring q = lower(full(path));
    for (size_t i = 0; i < w.files.size(); i++)
      if (lower(w.files[i].path) == q) return (int)i;
    // Sistem DLL'inin dosyası: yalnız sistem klasöründen, yalnız okunur
    for (const wchar_t* k : {L"c:\\windows\\system32\\", L"c:\\windows\\syswow64\\", L"c:\\windows\\sysnative\\"})
      if (q.rfind(k, 0) == 0) {
        const std::string n = plainName(toUtf8(q.substr(wcslen(k))));
        if (n.empty() || (!n.ends_with(".dll") && !n.ends_with(".exe"))) return -1;
        if (auto img = systemImage(n, x64); img && !img->file.empty()) {
          w.files.push_back({full(path), std::make_shared<std::vector<u8>>(img->file), false});
          return (int)w.files.size() - 1;
        }
      }
    return -1;
  }
  // disposition: 1 yeni, 2 her durumda yeni, 3 var olan, 4 yoksa oluştur, 5 boşalt
  u64 open(const std::wstring& path, u32 how, u32& err) {
    err = 0;
    int f = fileOf(path);
    if (f < 0 && (how == 3 || how == 5)) return err = 2, kInvalid;
    if (f >= 0 && how == 1) return err = 80, kInvalid;
    if (f < 0) {
      w.files.push_back({full(path), std::make_shared<std::vector<u8>>(), true}), f = (int)w.files.size() - 1;
    } else if (how == 2 || how == 5) {
      w.files[(size_t)f].data = std::make_shared<std::vector<u8>>(), w.files[(size_t)f].made = true;
    } else if (how == 4) err = 183;
    Handle h;
    h.kind = Handle::File, h.file = f;
    return handle(h);
  }
  bool readAt(Handle& h, u64 buf, u64 n, u64& got) {
    auto& d = *w.files[(size_t)h.file].data;
    got = h.pos >= d.size() ? 0 : std::min<u64>(n, d.size() - h.pos);
    if (got && !e.write(buf, d.data() + h.pos, (size_t)got)) return false;
    h.pos += got;
    return true;
  }
  bool writeAt(Handle& h, u64 buf, u64 n) {
    auto& f = w.files[(size_t)h.file];
    if (n > 0x08000000 || h.pos > 0x20000000) return false;
    std::vector<u8> b((size_t)n);
    if (!e.read(buf, b.data(), b.size())) return false;
    if (!f.made) f.data = std::make_shared<std::vector<u8>>(*f.data), f.made = true;
    if (f.data->size() < h.pos + n) f.data->resize((size_t)(h.pos + n));
    std::copy(b.begin(), b.end(), f.data->begin() + (ptrdiff_t)h.pos), h.pos += n;
    return true;
  }
  u64 view(Handle& s, u64 want, u64 off, u64 size, u32 prot) {
    std::vector<u8> d;
    if (s.file >= 0) d = *w.files[(size_t)s.file].data;
    if (s.image) {
      std::string err;
      auto img = Image::parse(d, "x", err);
      if (!img) return 0;
      d = img->mem;
      if (!size) size = d.size();
    }
    const u64 whole = std::max<u64>(s.size, d.size());
    if (off > whole) return 0;
    if (!size) size = whole - off;
    if (!size) return 0;
    const u64 a = valloc(want, size, 0x3000, prot);
    if (!a) return 0;
    if (off < d.size()) e.write(a, d.data() + off, (size_t)std::min<u64>(size, d.size() - off));
    region(a, up(size, 0x1000), 0x1000, prot, s.image ? 0x1000000 : 0x40000, a);
    return a;
  }

  // ---- zaman ----
  u64 fileTime() const { return now + nano() / 100; }
  void systemTime(u64 at, u64 ft) const {
    FILETIME f{(DWORD)ft, (DWORD)(ft >> 32)};
    SYSTEMTIME t{};
    FileTimeToSystemTime(&f, &t);
    e.write(at, &t, sizeof t);
  }

  // ---- iç içe çağrı ----
  // Programın kendi fonksiyonunu çağırır. false: dönmedi (yürütme durduruldu)
  bool invoke(u64 f, std::initializer_list<u64> args, u64& r) {
    const Emulator::Cpu c = e.saveCpu();
    std::vector<u64> v(args);
    const auto s = e.call(f, v, 2'000'000'000);
    r = e.reg[RAX] & maskOf(p);
    if (s != Emulator::Stop::Return) {
      if (s == Emulator::Stop::User && unwound) return false;  // RtlUnwindEx dış dağıtıma dönüyor
      if (s != Emulator::Stop::User && w.trouble.empty()) w.trouble = std::format("geri çağrı {:X} dönmedi: {}", f, stopName(s));
      e.interrupt();
      return false;
    }
    e.loadCpu(c);
    return true;
  }
  void runThread(Handle& h) {
    if (h.ran || !h.start) return;
    h.ran = true;
    const Emulator::Cpu c = e.saveCpu();
    const u64 st = valloc(0, 0x40000, 0x3000, 4);
    if (!st) return;
    e.reg[RSP] = st + 0x3F000;
    std::vector<u64> v{h.param};
    const auto s = e.call(h.start, v, 200'000'000);
    if (s == Emulator::Stop::User) {
      e.interrupt();
      return;
    }
    h.code = (u32)e.reg[RAX];
    e.loadCpu(c);
  }

  std::string format(u64 fmt, bool wd, const std::function<u64()>& next) {
    const std::string f = text(fmt, wd);
    std::string r;
    for (size_t i = 0; i < f.size() && r.size() < 0x10000; i++) {
      if (f[i] != '%') { r += f[i]; continue; }
      if (++i >= f.size()) break;
      if (f[i] == '%') { r += '%'; continue; }
      std::string flags;
      while (i < f.size() && std::string_view("-+ #0").find(f[i]) != std::string_view::npos) flags += f[i++];
      int width = 0, prec = -1, longs = 0;
      bool narrow = false, big = false;
      if (i < f.size() && f[i] == '*') width = (i32)next(), i++;
      while (i < f.size() && isdigit((u8)f[i])) width = std::min(width * 10 + f[i++] - '0', 4096);
      if (i < f.size() && f[i] == '.') {
        prec = 0, i++;
        if (i < f.size() && f[i] == '*') prec = (i32)next(), i++;
        while (i < f.size() && isdigit((u8)f[i])) prec = std::min(prec * 10 + f[i++] - '0', 4096);
      }
      for (; i < f.size(); i++) {
        if (f[i] == 'l') longs++;
        else if (f[i] == 'h') narrow = true;
        else if (f[i] == 'I' && f.compare(i, 3, "I64") == 0) big = true, i += 2;
        else if (f[i] == 'I' && f.compare(i, 3, "I32") == 0) i += 2;
        else if (f[i] == 'z' || f[i] == 't' || f[i] == 'I') big = x64;
        else break;
      }
      if (i >= f.size()) break;
      big |= longs > 1;
      std::string s;
      u64 v = next();
      if (big && !x64) v |= next() << 32;
      const u64 m = big ? v : (u32)v;
      switch (f[i]) {
        case 'd': case 'i': s = std::to_string(big ? (i64)v : (i64)(i32)v); break;
        case 'u': s = std::to_string(m); break;
        case 'x': s = std::format("{:x}", m); break;
        case 'X': s = std::format("{:X}", m); break;
        case 'p': s = std::format("{:0{}X}", v, p * 2); break;
        case 'c': case 'C': s = std::string(1, (char)v); break;
        case 's': case 'S': s = v ? text(v, longs ? true : narrow ? false : (f[i] == 's') == wd) : "(null)"; if (prec >= 0 && s.size() > (size_t)prec) s.resize((size_t)prec); break;
        default: s = "?"; break;
      }
      const bool num = f[i] != 's' && f[i] != 'S' && f[i] != 'c';
      if (num && prec > 0 && s.size() < (size_t)prec) s.insert(0, (size_t)prec - s.size(), '0');
      if (s.size() < (size_t)std::max(0, width)) {
        const size_t k = (size_t)width - s.size();
        if (flags.find('-') != flags.npos) s.append(k, ' ');
        else s.insert(0, k, num && flags.find('0') != flags.npos ? '0' : ' ');
      }
      r += s;
    }
    return r;
  }
  std::string formatStack(u64 fmt, bool wd, int first) {
    int i = first;
    return format(fmt, wd, [&] { return e.arg(i++); });
  }
  std::string formatList(u64 fmt, bool wd, u64 list) {
    return format(fmt, wd, [&, list]() mutable { const u64 v = ptr(list); list += (u64)p; return v; });
  }

  // Sahte SMBIOS: gerçek bir dizüstü bilgisayar gibi görünür
  static std::vector<u8> smbios() {
    std::vector<u8> t;
    auto table = [&](std::vector<u8> body, std::initializer_list<const char*> strs) {
      t.insert(t.end(), body.begin(), body.end());
      for (const char* s : strs) t.insert(t.end(), s, s + strlen(s) + 1);
      if (!strs.size()) t.push_back(0);
      t.push_back(0);
    };
    std::vector<u8> bios(24), sys(27), board(15);
    bios[0] = 0, bios[1] = 24, bios[4] = 1, bios[5] = 2, bios[7] = 0xE0, bios[8] = 3, bios[9] = 0xFF;
    sys[0] = 1, sys[1] = 27, sys[2] = 1, sys[4] = 1, sys[5] = 2, sys[6] = 3, sys[7] = 4, sys[24] = 6, sys[25] = 5, sys[26] = 6;
    for (int i = 0; i < 16; i++) sys[8 + i] = (u8)(0x31 + i * 13);
    board[0] = 2, board[1] = 15, board[2] = 2, board[4] = 1, board[5] = 2, board[6] = 3, board[7] = 4;
    table(bios, {"LENOVO", "N2LET68W (1.42 )", "06/14/2022"});
    table(sys, {"LENOVO", "20S0S0KU00", "ThinkPad T14 Gen 1", "PF2K7M3X", "LENOVO_MT_20S0_BU_Think_FM_ThinkPad T14 Gen 1", "ThinkPad T14 Gen 1"});
    table(board, {"LENOVO", "20S0S0KU00", "SDK0J40697 WIN", "L1HF0CK03AJ"});
    table({127, 4, 3, 0}, {});
    std::vector<u8> r{0, 3, 2, 0};
    const u32 n = (u32)t.size();
    r.insert(r.end(), (const u8*)&n, (const u8*)&n + 4), r.insert(r.end(), t.begin(), t.end());
    return r;
  }

  u32 systemInfo(u32 cls, u64 out, u64 len, u64 ret);
  u32 typeInfo(const Handle& h, u64 out, u64 len, u64 ret);
  u32 processInfo(u64 h, u32 cls, u64 out, u64 len, u64 ret);
  void saveContext(u64 at, const Emulator::Cpu& c) const;
  Emulator::Cpu readContext(u64 at, u64& flags) const;
  void loadContext(u64 at) const;

  // ---- x64 istisna çerçeveleri (RtlDispatchException, RtlUnwindEx) ----
  struct Dispatch {
    u64 rec = 0, ctx = 0;  // istisna kaydı ve hatanın özgün bağlamı
  };
  std::vector<Dispatch> dispatching;  // iç içe dağıtımlar
  struct Unwound {
    Emulator::Cpu cpu;
    u64 flags = 0;
    size_t level = 0;  // bağlamın yükleneceği dağıtım
  };
  std::optional<Unwound> unwound;  // geri sarmanın vardığı bağlam: o düzeydeki dağıtım yükler
  bool function(u64 ip, u64& base, seh64::Function& f);
  bool frame(Emulator::Cpu& c, u32 type, u64& base, seh64::Function& f, seh64::Unwound& u);
  void dispatcherContext(u64 dc, u64 pc, u64 base, const seh64::Function& f, const seh64::Unwound& u, u64 target, u64 ctx);
  int frames(u64 rec, u64 ctx, u64 ctx2, u64 dc);
  bool unwindTo(u64 target, u64 targetIp, u64 rec, u64 retval, Emulator::Cpu c, u64 flags, size_t level);
  u64 specificHandler(u64 rec, u64 frame, u64 ctx, u64 dc);
};

namespace {
constexpr u32 kNotFound = 0xC0000034, kBadHandle = 0xC0000008, kBadClass = 0xC0000003, kLength = 0xC0000004, kNoMemory = 0xC0000017, kNotImplemented = 0xC0000002, kNotMapped = 0xC0000019, kMisaligned = 0x80000002, kKeepOpen = 0xC0000235;
// Çekirdek, çağıranın arabelleğini önce hizasına göre yoklar
bool skewed(u64 at, u64 len) { return len && (at & 3); }
// Sözde tutamaçlar: geçerli süreç ve iş parçacığı
bool pseudo(u64 h, bool x64) { return h == (x64 ? ~0ull : 0xFFFFFFFFull) || h == (x64 ? ~1ull : 0xFFFFFFFEull); }
}

u32 FakeWindows::Impl::processInfo(u64 h, u32 cls, u64 out, u64 len, u64 ret) {
  if (skewed(out, len)) return kMisaligned;
  if (ret && !e.mapped(ret, 4)) return kAccess;  // Windows dönüş uzunluğunu sınıftan önce yoklar (VMP bunu dener)
  if (!pseudo(h, x64) && !get(h, Handle::Process)) return kBadHandle;
  auto done = [&](u32 n) {
    set<u32>(ret, n);
    return len < n ? kLength : kSuccess;
  };
  if (cls == 0) {  // ProcessBasicInformation
    const u32 n = x64 ? 48 : 24;
    if (len < n) return kLength;
    u8 z[48]{};
    e.write(out, z, n);
    const u64 peb = e.teb() + 0x2000;
    if (x64) set<u64>(out + 8, peb), set<u64>(out + 16, 0xFF), set<u64>(out + 24, 8), set<u64>(out + 32, 0x1F34), set<u64>(out + 40, 0x1A2C);
    else set<u32>(out + 4, (u32)peb), set<u32>(out + 8, 0xFF), set<u32>(out + 12, 8), set<u32>(out + 16, 0x1F34), set<u32>(out + 20, 0x1A2C);
    return done(n);
  }
  switch (cls) {
    case 7: case 0x1A: if (len != (u64)p) return kLength; setPtr(out, 0); return done((u32)p);   // DebugPort, Wow64Information
    case 0x1E: if (len != (u64)p) return kLength; setPtr(out, 0); set<u32>(ret, (u32)p); return 0xC0000353;  // DebugObjectHandle: STATUS_PORT_NOT_SET
    case 0x1F: if (len < 4) return kLength; set<u32>(out, 1); return done(4);                  // DebugFlags: ayıklanmıyor
    case 0x22: if (len < 4) return kLength; set<u32>(out, 0xD); return done(4);                // ExecuteFlags
    case 0x12: if (len < 4) return kLength; set<u32>(out, 0x20); return done(4);
    case 0x14: if (len < 4) return kLength; set<u32>(out, (u32)handles.size()); return done(4);
    case 0x1B: case 0x2B: {  // ImageFileName
      const std::wstring s = cls == 0x2B ? self : L"\\Device\\HarddiskVolume3" + self.substr(2);
      const u32 n = (u32)(p * 2 + s.size() * 2 + 2);
      if (len < n) return set<u32>(ret, n), kLength;
      put(out + (u64)p * 2, s, s.size() + 1, true), setUnicode(out, out + (u64)p * 2, s.size());
      return done(n);
    }
    default: return kBadClass;
  }
}

u32 FakeWindows::Impl::systemInfo(u32 cls, u64 out, u64 len, u64 ret) {
  if (cls != 0x23 && skewed(out, len)) return kMisaligned;
  if (ret && !e.mapped(ret, 4)) return kAccess;
  auto fits = [&](u64 n) {
    set<u32>(ret, (u32)n);
    return len >= n;
  };
  switch (cls) {
    case 0: case 0x72: {  // SystemBasicInformation
      const u32 n = x64 ? 64 : 44;
      if (!fits(n)) return kLength;
      u8 z[64]{};
      e.write(out, z, n);
      set<u32>(out + 4, 156250), set<u32>(out + 8, 0x1000), set<u32>(out + 12, 0x3F8000), set<u32>(out + 16, 1), set<u32>(out + 20, 0x43FFFF), set<u32>(out + 24, 0x10000);
      if (x64) set<u64>(out + 32, 0x10000), set<u64>(out + 40, 0x7FFF'FFFE'FFFF), set<u64>(out + 48, 0xFF), set<u8>(out + 56, 8);
      else set<u32>(out + 28, 0x10000), set<u32>(out + 32, 0x7FFEFFFF), set<u32>(out + 36, 0xFF), set<u8>(out + 40, 8);
      return kSuccess;
    }
    case 5: {  // çalışan süreçler
      static const struct { const wchar_t* name; u32 pid, parent; } k[] = {{L"", 0, 0}, {L"System", 4, 0}, {L"smss.exe", 0x1B4, 4}, {L"csrss.exe", 0x26C, 0x25C}, {L"wininit.exe", 0x2B0, 0x25C}, {L"services.exe", 0x2F4, 0x2B0},
                                                                         {L"lsass.exe", 0x310, 0x2B0}, {L"svchost.exe", 0x3A8, 0x2F4}, {L"explorer.exe", 0x1A2C, 0x19F0}};
      const u32 head = x64 ? 0x100 : 0xB8;
      const size_t count = std::size(k) + 1;
      std::wstring me = self.substr(self.find_last_of(L'\\') + 1);
      u64 need = 0;
      for (size_t i = 0; i < count; i++) need += head + up((i < std::size(k) ? wcslen(k[i].name) : me.size()) * 2 + 2, 8);
      if (!fits(need)) return kLength;
      u64 at = out;
      for (size_t i = 0; i < count; i++) {
        const bool mine = i == std::size(k);
        const std::wstring n = mine ? me : std::wstring(k[i].name);
        const u64 size = head + up(n.size() * 2 + 2, 8);
        std::vector<u8> z((size_t)size);
        e.write(at, z.data(), z.size());
        if (i + 1 < count) set<u32>(at, (u32)size);
        set<u32>(at + 4, 1), put(at + head, n, n.size() + 1, true);
        setUnicode(at + 0x38, n.empty() ? 0 : at + head, n.size());
        const u64 id = at + (x64 ? 0x50 : 0x44);
        setPtr(id, mine ? 0x1F34 : k[i].pid), setPtr(id + (u64)p, mine ? 0x1A2C : k[i].parent);
        at += size;
      }
      return kSuccess;
    }
    case 0xB: {  // yüklü sürücüler
      static const char* const k[] = {"ntoskrnl.exe", "hal.dll", "kdcom.dll", "CI.dll", "CLFS.SYS", "tm.sys", "ntfs.sys", "tcpip.sys", "win32k.sys"};
      const u32 one = x64 ? 296 : 284;
      if (!fits((x64 ? 8 : 4) + one * std::size(k))) return kLength;
      std::vector<u8> z((x64 ? 8 : 4) + one * std::size(k));
      e.write(out, z.data(), z.size()), set<u32>(out, (u32)std::size(k));
      for (u32 i = 0; i < std::size(k); i++) {
        const u64 at = out + (x64 ? 8 : 4) + (u64)i * one, q = at + (u64)p * 2;
        const std::string s = std::string(i > 3 ? "\\SystemRoot\\System32\\drivers\\" : "\\SystemRoot\\system32\\") + k[i];
        setPtr(q, x64 ? 0xFFFFF80412A00000ull + i * 0x1000000ull : 0x81A00000 + i * 0x200000), set<u32>(q + (u64)p, 0x180000);
        set<u16>(q + (u64)p + 8, (u16)i), set<u16>(q + (u64)p + 12, 1), set<u16>(q + (u64)p + 14, (u16)(s.size() - strlen(k[i])));
        e.write(q + (u64)p + 16, s.c_str(), s.size() + 1);
      }
      return kSuccess;
    }
    case 0x23: if (!fits(2)) return kLength; set<u16>(out, 0x0100); return kSuccess;  // çekirdek hata ayıklayıcısı yok
    case 0x67: if (!fits(8)) return kLength; set<u32>(out, 8), set<u32>(out + 4, 1); return kSuccess;  // kod bütünlüğü açık
    case 0x4C: {  // donanım yazılımı tabloları
      if (len < 16) return kLength;
      if (e.get<u32>(out) != 'RSMB' || e.get<u32>(out + 4) != 1) return kNotImplemented;
      const auto b = smbios();
      set<u32>(out + 12, (u32)b.size());
      if (!fits(16 + b.size())) return 0xC0000023;
      e.write(out + 16, b.data(), b.size());
      return kSuccess;
    }
    case 3: if (!fits(48)) return kLength; { u8 z[48]{}; e.write(out, z, 48); set<u64>(out + 8, fileTime()); } return kSuccess;
    default: return kBadClass;
  }
}

// NtQueryObject / ObjectTypeInformation: tipin adı ve sistemdeki sayısı
u32 FakeWindows::Impl::typeInfo(const Handle& h, u64 out, u64 len, u64 ret) {
  static const wchar_t* const k[] = {L"File", L"Section", L"Event", L"Thread", L"Process", L"Token", L"DebugObject", L"Mutant"};
  const std::wstring n = k[h.kind];
  const u32 head = x64 ? 0x68 : 0x60, need = head + (u32)up(n.size() * 2 + 2, (u64)p);
  set<u32>(ret, need);
  if (len < need) return kLength;
  std::vector<u8> z(need);
  e.write(out, z.data(), z.size());
  setUnicode(out, out + head, n.size()), put(out + head, n, n.size() + 1, true);
  u32 mine = 0;
  for (auto& [v, q] : handles) mine += q.kind == h.kind;
  const u32 others = h.kind == Handle::Debug ? 0 : 1000;  // bizimkinden başka hata ayıklama nesnesi yok
  set<u32>(out + (u64)p * 2, mine + others), set<u32>(out + (u64)p * 2 + 4, mine + others);
  return kSuccess;
}

struct FakeWindows::Api {
  const char* names;  // | ile ayrılmış; A ve W biçimleri aynı karşılığı paylaşır
  int args;           // eksi: cdecl (yığını çağıran temizler)
  u64 (*fn)(Impl& s, const u64* a);
};

#define NESTER_FN []([[maybe_unused]] FakeWindows::Impl & s, [[maybe_unused]] const u64* a) -> u64

static const FakeWindows::Api* apiTable(size_t& n);

// ---- API karşılıkları ----

static u64 openKey(FakeWindows::Impl&, const u64*) { return 2; }  // kayıt defteri boş görünür

static u64 waitFor(FakeWindows::Impl& s, u64 h) {
  if (auto* t = s.get(h, FakeWindows::Impl::Handle::Thread)) s.runThread(*t);
  return 0;
}

static u64 ldrProc(FakeWindows::Impl& s, const u64* a) {
  auto* m = s.w.at(a[0]);
  if (!m) return 0xC0000135;
  const u64 r = a[1] ? s.w.proc(*m, s.ansi(a[1]), m->made) : s.w.proc(*m, (u32)a[2]);
  return r ? (s.setPtr(a[3], r), 0) : 0xC0000139;
}

static u64 sleepFor(FakeWindows::Impl& s, const u64* a) {
  s.e.clock += (i64)std::min<u64>(a[0] & 0xFFFFFFFF, 3'600'000) * 3'000'000, s.w.tick();
  for (auto& [k, h] : s.handles)
    if (h.kind == FakeWindows::Impl::Handle::Thread && !h.ran) {
      s.runThread(h);
      break;
    }
  return 0;
}

static u64 openNt(FakeWindows::Impl& s, const u64* a) {
  u32 err = 0;
  const u64 h = s.open(s.unicode(s.ptr(a[2] + (u64)s.p * 2)), 3, err);
  if (err) return kNotFound;
  return s.setPtr(a[0], h), s.set<u32>(a[3], 0), s.setPtr(a[3] + (u64)s.p, 1), 0;
}

static u64 queryVersion(FakeWindows::Impl& s, u64 at) {
  s.set<u32>(at + 4, 10), s.set<u32>(at + 8, 0), s.set<u32>(at + 12, s.build), s.set<u32>(at + 16, 2);
  return 1;
}

static const FakeWindows::Api* apiTable(size_t& n) {
  using I = FakeWindows::Impl;
  using H = I::Handle;
  static const FakeWindows::Api t[] = {
      // ---- bellek ----
      {"VirtualAlloc", 4, NESTER_FN { return s.valloc(a[0], a[1], (u32)a[2], (u32)a[3]); }},
      {"VirtualAllocEx", 5, NESTER_FN { return s.valloc(a[1], a[2], (u32)a[3], (u32)a[4]); }},
      {"VirtualFree", 3, NESTER_FN { return (u64)s.vfree(a[0], a[1], (u32)a[2]); }},
      {"VirtualFreeEx", 4, NESTER_FN { return (u64)s.vfree(a[1], a[2], (u32)a[3]); }},
      {"VirtualProtect", 4, NESTER_FN {
         u32 old = 0;
         if (!s.vprotect(a[0], a[1], (u32)a[2], &old)) return 0;
         s.set<u32>(a[3], old);
         return 1;
       }},
      {"VirtualProtectEx", 5, NESTER_FN {
         u32 old = 0;
         if (!s.vprotect(a[1], a[2], (u32)a[3], &old)) return 0;
         s.set<u32>(a[4], old);
         return 1;
       }},
      {"VirtualQuery", 3, NESTER_FN { return a[2] < (s.x64 ? 48u : 28u) ? s.fail(24) : s.vquery(a[0], a[1]); }},
      {"VirtualQueryEx", 4, NESTER_FN { return a[3] < (s.x64 ? 48u : 28u) ? s.fail(24) : s.vquery(a[1], a[2]); }},
      {"HeapDestroy|HeapLock|HeapUnlock", 1, NESTER_FN { return 1; }},
      {"VirtualLock|VirtualUnlock", 2, NESTER_FN { return 1; }},
      {"FlushInstructionCache|HeapValidate|SetProcessWorkingSetSize", 3, NESTER_FN { return 1; }},
      {"NtFlushInstructionCache", 3, NESTER_FN { return 0; }},
      {"HeapSetInformation", 4, NESTER_FN { return 1; }},
      {"NtAllocateVirtualMemory", 6, NESTER_FN {
         const u64 r = s.valloc(s.ptr(a[1]), s.ptr(a[3]), (u32)a[4], (u32)a[5]);
         if (!r) return 0xC0000018;
         const u64 lo = s.ptr(a[1]);
         s.setPtr(a[3], up((lo ? lo : r) + s.ptr(a[3]), 0x1000) - r), s.setPtr(a[1], r);
         return 0;
       }},
      {"NtFreeVirtualMemory", 4, NESTER_FN { return s.vfree(s.ptr(a[1]), s.ptr(a[2]), (u32)a[3]) ? 0 : 0xC000001B; }},
      {"NtProtectVirtualMemory", 5, NESTER_FN {
         const u64 at = s.ptr(a[1]), n = s.ptr(a[2]), lo = at & ~0xFFFull;
         u32 old = 0;
         if (!s.vprotect(at, n, (u32)a[3], &old)) return kNotMapped;
         s.setPtr(a[1], lo), s.setPtr(a[2], up(at + n, 0x1000) - lo), s.set<u32>(a[4], old);
         return 0;
       }},
      {"NtQueryVirtualMemory", 6, NESTER_FN {
         if ((u32)a[2] == 0) {
           const u64 r = s.vquery(a[1], a[3]);
           s.setPtr(a[5], r);
           return r ? 0 : 0xC000000D;
         }
         if ((u32)a[2] == 2) {  // MemorySectionName
           auto* m = s.w.at(a[1]);
           if (!m) return 0xC0000141;
           const std::wstring q = L"\\Device\\HarddiskVolume3" + (m->path.size() > 2 ? m->path.substr(2) : L"");
           const u64 need = (u64)s.p * 2 + q.size() * 2 + 2;
           s.setPtr(a[5], need);
           if (a[4] < need) return 0x80000005;
           s.put(a[3] + (u64)s.p * 2, q, q.size() + 1, true), s.setUnicode(a[3], a[3] + (u64)s.p * 2, q.size());
           return 0;
         }
         return kBadClass;
       }},
      {"ReadProcessMemory|NtReadVirtualMemory", 5, NESTER_FN {
         const bool nt = s.fn->name[0] == 'N';
         if (!s.copy(a[2], a[1], a[3])) return nt ? 0x8000000D : s.fail(299);
         s.setPtr(a[4], a[3]);
         return !nt;
       }},
      {"WriteProcessMemory|NtWriteVirtualMemory", 5, NESTER_FN {
         const bool nt = s.fn->name[0] == 'N';
         if (!s.copy(a[1], a[2], a[3])) return nt ? 0x8000000D : s.fail(299);
         s.setPtr(a[4], a[3]);
         return !nt;
       }},
      {"GetProcessHeap", 0, NESTER_FN { return s.ptr(s.e.teb() + 0x2000 + (s.x64 ? 0x30 : 0x18)); }},
      {"HeapCreate", 3, NESTER_FN { return 0x5D0000; }},
      {"RtlCreateHeap", 6, NESTER_FN { return 0x5D0000; }},
      {"RtlDestroyHeap", 1, NESTER_FN { return 0; }},
      {"HeapAlloc|RtlAllocateHeap", 3, NESTER_FN { return s.halloc(a[2]); }},
      {"HeapReAlloc|RtlReAllocateHeap", 4, NESTER_FN { return s.hrealloc(a[2], a[3]); }},
      {"HeapFree|RtlFreeHeap", 3, NESTER_FN { return s.blocks.erase(a[2]), 1; }},
      {"HeapSize|RtlSizeHeap", 3, NESTER_FN { return s.blocks.count(a[2]) ? s.blocks[a[2]] : ~0ull; }},
      {"LocalAlloc|GlobalAlloc", 2, NESTER_FN { return s.halloc(a[1]); }},
      {"LocalReAlloc|GlobalReAlloc", 3, NESTER_FN { return s.hrealloc(a[0], a[1]); }},
      {"LocalFree|GlobalFree", 1, NESTER_FN { return s.blocks.erase(a[0]), 0; }},
      {"LocalLock|GlobalLock|LocalHandle|GlobalHandle", 1, NESTER_FN { return a[0]; }},
      {"LocalUnlock|GlobalUnlock", 1, NESTER_FN { return 1; }},
      {"LocalSize|GlobalSize", 1, NESTER_FN { return s.blocks.count(a[0]) ? s.blocks[a[0]] : 0; }},
      {"CoTaskMemAlloc", 1, NESTER_FN { return s.halloc(a[0]); }},
      {"CoTaskMemFree", 1, NESTER_FN { return 0; }},
      {"RtlMoveMemory|RtlCopyMemory", 3, NESTER_FN { return s.copy(a[0], a[1], a[2]), 0; }},
      {"RtlZeroMemory|SecureZeroMemory", 2, NESTER_FN {
         const std::vector<u8> z((size_t)std::min<u64>(a[1], 0x10000000));
         return s.e.write(a[0], z.data(), z.size()), 0;
       }},
      {"RtlFillMemory", 3, NESTER_FN {
         const std::vector<u8> z((size_t)std::min<u64>(a[1], 0x10000000), (u8)a[2]);
         return s.e.write(a[0], z.data(), z.size()), 0;
       }},
      {"RtlCompareMemory", 3, NESTER_FN {
         for (u64 i = 0; i < a[2]; i++)
           if (s.e.get<u8>(a[0] + i) != s.e.get<u8>(a[1] + i)) return i;
         return a[2];
       }},
      {"GlobalMemoryStatusEx", 1, NESTER_FN {
         s.set<u32>(a[0] + 4, 41);
         const u64 v[] = {0x3F8000000, 0x258000000, 0x4B8000000, 0x2C0000000, 0x7FFFFFFE0000, 0x7FFFF0000000, 0};
         return s.e.write(a[0] + 8, v, sizeof v), 1;
       }},

      // ---- modüller ----
      {"LoadLibraryA|LoadLibraryW", 1, NESTER_FN {
         const std::string n = dllName(s.text(a[0]));
         auto* m = n.empty() || trapDll(n) ? nullptr : s.w.load(n, true);
         return m ? m->base : s.fail(126);
       }},
      {"LoadLibraryExA|LoadLibraryExW", 3, NESTER_FN {
         const std::string n = dllName(s.text(a[0]));
         auto* m = n.empty() || trapDll(n) ? nullptr : s.w.load(n, true);
         return m ? m->base : s.fail(126);
       }},
      {"GetModuleHandleA|GetModuleHandleW", 1, NESTER_FN {
         if (!a[0]) return s.ptr(s.e.teb() + 0x2000 + (s.x64 ? 0x10 : 8));
         auto* m = s.w.find(dllName(s.text(a[0])));
         return m ? m->base : s.fail(126);
       }},
      {"GetModuleHandleExA|GetModuleHandleExW", 3, NESTER_FN {
         auto* m = a[0] & 4 ? s.w.at(a[1]) : a[1] ? s.w.find(dllName(s.text(a[1]))) : nullptr;
         const u64 r = m ? m->base : a[1] ? 0 : s.ptr(s.e.teb() + 0x2000 + (s.x64 ? 0x10 : 8));
         s.setPtr(a[2], r);
         return r ? 1 : s.fail(126);
       }},
      {"GetProcAddress", 2, NESTER_FN {
         auto* m = s.w.at(a[0]);
         if (!m) return s.fail(126);
         const u64 r = a[1] < 0x10000 ? s.w.proc(*m, (u32)a[1]) : s.w.proc(*m, s.text(a[1], false), m->made);
         return r ? r : s.fail(127);
       }},
      {"FreeLibrary|DisableThreadLibraryCalls", 1, NESTER_FN { return 1; }},
      {"GetModuleFileNameA|GetModuleFileNameW", 3, NESTER_FN {
         auto* m = a[0] ? s.w.at(a[0]) : nullptr;
         const std::wstring& q = m ? m->path : s.self;
         return s.put(a[1], q, (size_t)a[2], s.wide);
       }},
      {"GetModuleFileNameExA|GetModuleFileNameExW|K32GetModuleFileNameExA|K32GetModuleFileNameExW", 4, NESTER_FN {
         auto* m = a[1] ? s.w.at(a[1]) : nullptr;
         return s.put(a[2], m ? m->path : s.self, (size_t)a[3], s.wide);
       }},
      {"LdrLoadDll", 4, NESTER_FN {
         const std::string n = dllName(toUtf8(s.unicode(a[2])));
         auto* m = n.empty() || trapDll(n) ? nullptr : s.w.load(n, true);
         if (!m) return 0xC0000135;
         return s.setPtr(a[3], m->base), 0;
       }},
      {"LdrGetDllHandle", 4, NESTER_FN {
         auto* m = s.w.find(dllName(toUtf8(s.unicode(a[2]))));
         return m ? (s.setPtr(a[3], m->base), 0) : 0xC0000135;
       }},
      {"LdrGetDllHandleEx", 5, NESTER_FN {
         auto* m = s.w.find(dllName(toUtf8(s.unicode(a[3]))));
         return m ? (s.setPtr(a[4], m->base), 0) : 0xC0000135;
       }},
      {"LdrGetProcedureAddress", 4, ldrProc},
      {"LdrGetProcedureAddressEx", 5, ldrProc},
      {"LdrGetProcedureAddressForCaller", 6, ldrProc},
      {"LdrUnloadDll|LdrDisableThreadCalloutsForDll", 1, NESTER_FN { return 0; }},
      {"LdrLockLoaderLock", 3, NESTER_FN { return s.set<u32>(a[1], 1), s.setPtr(a[2], 0x1234), 0; }},
      {"LdrUnlockLoaderLock", 2, NESTER_FN { return 0; }},

      // ---- süreç ve iş parçacığı ----
      {"GetCurrentProcess", 0, NESTER_FN { return ~0ull; }},
      {"GetCurrentThread", 0, NESTER_FN { return ~0ull - 1; }},
      {"GetCurrentProcessId", 0, NESTER_FN { return 0x1F34; }},
      {"GetCurrentThreadId", 0, NESTER_FN { return 0x2A10; }},
      {"GetProcessId", 1, NESTER_FN { return 0x1F34; }},
      {"GetThreadId", 1, NESTER_FN { return 0x2A10; }},
      {"GetProcessVersion", 1, NESTER_FN { return 0xA0000; }},
      {"ExitProcess|RtlExitUserProcess|FatalExit", 1, NESTER_FN { return s.w.exited = true, s.w.exitCode = (u32)a[0], s.e.interrupt(), s.jumped = true, 0; }},
      {"TerminateProcess|NtTerminateProcess", 2, NESTER_FN {
         if (a[0] != ~0ull && a[0] != 0xFFFFFFFF && a[0]) return s.fn->name[0] == 'T';
         if (!a[0] && s.fn->name[0] == 'T') return s.fail(6);
         return s.w.exited = true, s.w.exitCode = (u32)a[1], s.e.interrupt(), s.jumped = true, 0;
       }},
      {"FatalAppExitA|FatalAppExitW", 2, NESTER_FN { return s.w.messages.push_back(s.text(a[1])), s.w.exited = true, s.e.interrupt(), s.jumped = true, 0; }},
      {"ExitThread|RtlExitUserThread", 1, NESTER_FN { return s.w.exited = true, s.e.interrupt(), s.jumped = true, 0; }},
      {"CreateThread", 6, NESTER_FN {
         H h;
         h.kind = H::Thread, h.start = a[2], h.param = a[3];
         s.set<u32>(a[5], 0x2B40);
         return s.handle(h);
       }},
      {"NtCreateThreadEx", 11, NESTER_FN {
         H h;
         h.kind = H::Thread, h.start = a[4], h.param = a[5];
         return s.setPtr(a[0], s.handle(h)), 0;
       }},
      {"ResumeThread|SuspendThread", 1, NESTER_FN { return 1; }},
      {"NtResumeThread|NtSuspendThread|NtAlertResumeThread", 2, NESTER_FN { return s.set<u32>(a[1], 1), 0; }},
      {"WaitForSingleObject", 2, NESTER_FN { return waitFor(s, a[0]); }},
      {"WaitForSingleObjectEx|NtWaitForSingleObject", 3, NESTER_FN { return waitFor(s, a[0]); }},
      {"WaitForMultipleObjects", 4, NESTER_FN {
         for (u64 i = 0; i < std::min<u64>(a[0], 64); i++) waitFor(s, s.ptr(a[1] + i * (u64)s.p));
         return 0;
       }},
      {"GetExitCodeThread|GetExitCodeProcess", 2, NESTER_FN {
         auto* h = s.get(a[0]);
         return s.set<u32>(a[1], h && h->ran ? h->code : 259), 1;
       }},
      {"Sleep", 1, sleepFor},
      {"SleepEx", 2, sleepFor},
      {"NtDelayExecution", 2, NESTER_FN {
         const i64 v = s.e.get<i64>(a[1]);
         if (v < 0) s.e.clock += std::min<i64>(-v, 36'000'000'000) * 300;
         return s.w.tick(), 0;
       }},
      {"SwitchToThread|NtYieldExecution", 0, NESTER_FN { return 0; }},
      {"SetThreadPriority|SetPriorityClass|SetThreadPriorityBoost|SetProcessPriorityBoost|SetProcessAffinityMask", 2, NESTER_FN { return 1; }},
      {"SetThreadAffinityMask", 2, NESTER_FN { return 0xFF; }},
      {"GetThreadPriority", 1, NESTER_FN { return 0; }},
      {"GetPriorityClass", 1, NESTER_FN { return 0x20; }},
      {"GetProcessAffinityMask", 3, NESTER_FN { return s.setPtr(a[1], 0xFF), s.setPtr(a[2], 0xFF), 1; }},
      {"GetCurrentProcessorNumber", 0, NESTER_FN { return 0; }},
      {"GetThreadContext|NtGetContextThread", 2, NESTER_FN {
         const bool nt = s.fn->name[0] == 'N';
         const u32 flags = s.e.get<u32>(a[1] + (s.x64 ? 0x30 : 0));
         Emulator::Cpu c = s.e.saveCpu();
         s.saveContext(a[1], c), s.set<u32>(a[1] + (s.x64 ? 0x30 : 0), flags);  // donanım kesme noktaları sıfır görünür
         return !nt;
       }},
      {"SetThreadContext|NtSetContextThread", 2, NESTER_FN { return s.fn->name[0] != 'N'; }},
      // Anlık görüntü: sürecin kendisi, tek iş parçacığı ve yüklü modüller. Sayım bitince ERROR_NO_MORE_FILES
      {"CreateToolhelp32Snapshot", 2, NESTER_FN {
         H h;
         h.kind = H::Snapshot, h.code = (u32)a[0];
         return s.handle(h);
       }},
      {"Thread32First|Thread32Next", 2, NESTER_FN {
         H* h = s.get(a[0], H::Snapshot);
         if (!h) return s.fail(6);
         if (s.fn->name == "Thread32First") h->pos = 0;
         if (!(h->code & 4) || h->pos >= 1) return s.fail(18);
         if (s.e.get<u32>(a[1]) < 28) return s.fail(24);
         s.set<u32>(a[1] + 4, 0), s.set<u32>(a[1] + 8, 0x2A10), s.set<u32>(a[1] + 12, 0x1F34), s.set<u32>(a[1] + 16, 8), s.set<u32>(a[1] + 20, 0), s.set<u32>(a[1] + 24, 0);
         return h->pos++, 1;
       }},
      {"Process32First|Process32FirstW|Process32Next|Process32NextW", 2, NESTER_FN {
         H* h = s.get(a[0], H::Snapshot);
         if (!h) return s.fail(6);
         if (s.fn->name.starts_with("Process32First")) h->pos = 0;
         static const struct { u32 pid, parent, threads; const wchar_t* exe; } kProc[] = {{4, 0, 120, L"System"}, {0x1A2C, 0x3E8, 60, L"explorer.exe"}, {0x1F34, 0x1A2C, 1, L"rundll32.exe"}};
         if (!(h->code & 2) || h->pos >= std::size(kProc)) return s.fail(18);
         const bool w = s.fn->name.back() == 'W';
         const u64 b = a[1];
         const u32 need = s.x64 ? (w ? 568 : 304) : (w ? 556 : 296);
         if (s.e.get<u32>(b) < need) return s.fail(24);
         const auto& q = kProc[h->pos++];
         const u64 ex = s.x64 ? 44 : 36;
         s.set<u32>(b + 4, 0), s.set<u32>(b + 8, q.pid), s.setPtr(b + (s.x64 ? 16 : 12), 0), s.set<u32>(b + (s.x64 ? 24 : 16), 0);
         s.set<u32>(b + (s.x64 ? 28 : 20), q.threads), s.set<u32>(b + (s.x64 ? 32 : 24), q.parent), s.set<u32>(b + (s.x64 ? 36 : 28), 8), s.set<u32>(b + (s.x64 ? 40 : 32), 0);
         const std::wstring n = q.exe;
         return s.put(b + ex, n, 260, w), 1;
       }},
      {"OpenThread", 3, NESTER_FN {
         if ((u32)a[2] != 0x2A10) return s.fail(87);
         H h;
         h.kind = H::Thread;
         return s.handle(h);
       }},
      // Yerel ayar işleri ana makinenin Windows'una sorulur: CRT'nin karakter sınıfı tabloları gerçekteki gibi dolar
      {"GetStringTypeW", 4, NESTER_FN {
         const i32 n = (i32)a[2];
         std::wstring t = n < 0 ? s.e.readWide(a[1], 0x10000) + L'\0' : std::wstring((size_t)std::min(n, 0x10000), L'\0');
         if (n >= 0) s.e.read(a[1], t.data(), t.size() * 2);
         std::vector<WORD> r(t.size() + 1);
         if (!::GetStringTypeW((DWORD)a[0], t.data(), (int)t.size(), r.data())) return s.fail(87);
         return s.e.write(a[3], r.data(), t.size() * 2), 1;
       }},
      {"GetStringTypeA|GetStringTypeExA", 5, NESTER_FN {
         const i32 n = (i32)a[3];
         std::string t = n < 0 ? s.e.readString(a[2], 0x10000) + '\0' : std::string((size_t)std::min(n, 0x10000), '\0');
         if (n >= 0) s.e.read(a[2], t.data(), t.size());
         std::vector<WORD> r(t.size() + 1);
         if (!::GetStringTypeA((LCID)a[0], (DWORD)a[1], t.data(), (int)t.size(), r.data())) return s.fail(87);
         return s.e.write(a[4], r.data(), t.size() * 2), 1;
       }},
      {"LCMapStringW", 6, NESTER_FN {
         const i32 n = (i32)a[3];
         std::wstring t = n < 0 ? s.e.readWide(a[2], 0x10000) + L'\0' : std::wstring((size_t)std::min(n, 0x10000), L'\0');
         if (n >= 0) s.e.read(a[2], t.data(), t.size() * 2);
         const DWORD fl = (DWORD)a[1];
         const int need = ::LCMapStringW((LCID)a[0], fl, t.data(), (int)t.size(), nullptr, 0);
         if (need <= 0) return s.fail(87);
         if ((i32)a[5] == 0) return (u64)need;
         if ((i32)a[5] < need) return s.fail(122);
         std::vector<wchar_t> r((size_t)need);
         const int k = ::LCMapStringW((LCID)a[0], fl, t.data(), (int)t.size(), r.data(), need);
         return s.e.write(a[4], r.data(), (size_t)k * ((fl & LCMAP_SORTKEY) ? 1 : 2)), (u64)k;
       }},
      {"GetLocaleInfoA|GetLocaleInfoW", 4, NESTER_FN {
         const bool w = s.fn->name.back() == 'W';
         const int cap = (int)(i32)a[3];
         if (cap < 0) return s.fail(87);
         if (w) {
           std::vector<wchar_t> r((size_t)std::max(cap, 1) + 256);
           const int k = ::GetLocaleInfoW((LCID)a[0], (LCTYPE)a[1], cap ? r.data() : nullptr, cap);
           if (k <= 0) return s.fail(::GetLastError());
           if (cap) s.e.write(a[2], r.data(), (size_t)k * 2);
           return (u64)k;
         }
         std::vector<char> r((size_t)std::max(cap, 1) + 256);
         const int k = ::GetLocaleInfoA((LCID)a[0], (LCTYPE)a[1], cap ? r.data() : nullptr, cap);
         if (k <= 0) return s.fail(::GetLastError());
         if (cap) s.e.write(a[2], r.data(), (size_t)k);
         return (u64)k;
       }},
      {"SetHandleCount", 1, NESTER_FN { return a[0]; }},
      {"NtContinue", 2, NESTER_FN { return s.loadContext(a[0]), s.jumped = true, 0; }},
      {"TlsAlloc", 0, NESTER_FN {
         for (u32 i = 1; i < 64; i++)
           if (!s.tlsUsed[i]) return s.tlsUsed[i] = true, s.setPtr(s.e.teb() + (s.x64 ? 0x1480 : 0xE10) + (u64)i * (u64)s.p, 0), i;
         return s.fail(8, 0xFFFFFFFF);
       }},
      {"TlsFree", 1, NESTER_FN { return a[0] < 64 && (s.tlsUsed[(size_t)a[0]] = false, 1); }},
      {"TlsGetValue|TlsGetValue2", 1, NESTER_FN { return s.error(0), a[0] < 64 ? s.ptr(s.e.teb() + (s.x64 ? 0x1480 : 0xE10) + a[0] * (u64)s.p) : 0; }},
      {"TlsSetValue", 2, NESTER_FN { return a[0] < 64 ? (s.setPtr(s.e.teb() + (s.x64 ? 0x1480 : 0xE10) + a[0] * (u64)s.p, a[1]), 1) : 0; }},
      {"FlsAlloc", 1, NESTER_FN {
         for (u32 i = 1; i < 128; i++)
           if (!s.flsUsed[i]) return s.flsUsed[i] = true, s.flsVal[i] = 0, i;
         return 0xFFFFFFFF;
       }},
      {"FlsFree", 1, NESTER_FN { return a[0] < 128 && (s.flsUsed[(size_t)a[0]] = false, 1); }},
      {"FlsGetValue|FlsGetValue2", 1, NESTER_FN { return s.error(0), s.flsVal.count((u32)a[0]) ? s.flsVal[(u32)a[0]] : 0; }},
      {"FlsSetValue", 2, NESTER_FN { return s.flsVal[(u32)a[0]] = a[1], 1; }},
      {"CreateProcessA|CreateProcessW", 10, NESTER_FN {  // süreç başlatılmaz; sahte tutamaç verilir
         H q;
         q.kind = H::Process;
         s.setPtr(a[9], s.handle(q));
         q.kind = H::Thread;
         s.setPtr(a[9] + (u64)s.p, s.handle(q)), s.set<u32>(a[9] + (u64)s.p * 2, 0x2C10), s.set<u32>(a[9] + (u64)s.p * 2 + 4, 0x2C14);
         return 1;
       }},
      {"OpenProcess|OpenThread", 3, NESTER_FN {
         if (a[2] != 0x1F34 && a[2] != 0x2A10) return s.fail(5);
         H h;
         h.kind = H::Process;
         return s.handle(h);
       }},
      {"WinExec", 2, NESTER_FN { return 5; }},
      {"ShellExecuteA|ShellExecuteW", 6, NESTER_FN { return 5; }},

      // ---- hata ayıklayıcı sorguları ----
      {"IsDebuggerPresent", 0, NESTER_FN { return 0; }},
      {"CheckRemoteDebuggerPresent", 2, NESTER_FN { return s.set<u32>(a[1], 0), 1; }},
      {"NtRaiseHardError", 6, NESTER_FN {  // hata penceresi: metin, başlık
         if (((u32)a[0] & 0xEFFFFFFF) == 0x40000018 && a[1] >= 2 && s.w.messages.size() < 200)
           s.w.messages.push_back(toUtf8(s.unicode(s.ptr(a[3] + (u64)s.p))) + ": " + toUtf8(s.unicode(s.ptr(a[3]))));
         return s.set<u32>(a[5], 6), 0;
       }},
      {"OutputDebugStringA|OutputDebugStringW", 1, NESTER_FN {
         if (s.w.messages.size() < 200) s.w.messages.push_back(s.text(a[0]));
         return s.error(2), 0;
       }},
      {"NtQueryInformationProcess", 5, NESTER_FN { return s.processInfo(a[0], (u32)a[1], a[2], a[3] & 0xFFFFFFFF, a[4]); }},
      {"NtSetInformationProcess", 4, NESTER_FN { return 0; }},
      {"NtSetInformationThread", 4, NESTER_FN {
         if (!pseudo(a[0], s.x64) && !s.get(a[0], H::Thread)) return kBadHandle;
         if ((u32)a[1] == 0x11) {  // ThreadHideFromDebugger: arabellek almaz
           if ((u32)a[3]) return kLength;
           s.hidden = true;
         }
         return 0;
       }},
      {"NtSetInformationFile", 5, NESTER_FN { return 0; }},
      {"NtQueryInformationThread", 5, NESTER_FN {
         if (a[4] && !s.e.mapped(a[4], 4)) return kAccess;
         if ((u32)a[1] == 0x11) return (u32)a[3] != 1 ? kLength : (s.set<u8>(a[2], s.hidden), s.set<u32>(a[4], 1), 0u);
         if (skewed(a[2], (u32)a[3])) return kMisaligned;
         if ((u32)a[1] == 9) return s.setPtr(a[2], s.I().entry()), s.set<u32>(a[4], (u32)s.p), 0;
         if ((u32)a[1] == 0 && a[3] >= (s.x64 ? 48u : 28u)) {
           u8 z[48]{};
           s.e.write(a[2], z, s.x64 ? 48 : 28), s.set<u32>(a[2], 0x103), s.setPtr(a[2] + (u64)s.p, s.e.teb());
           s.setPtr(a[2] + (u64)s.p * 2, 0x1F34), s.setPtr(a[2] + (u64)s.p * 3, 0x2A10);
           return 0;
         }
         return kBadClass;
       }},
      {"NtQuerySystemInformation", 4, NESTER_FN { return s.systemInfo((u32)a[0], a[1], a[2] & 0xFFFFFFFF, a[3]); }},
      {"NtQueryObject", 5, NESTER_FN {
         if ((u32)a[1] == 3) {  // bütün nesne tipleri: DebugObject'ten hiç yok
           if ((a[3] & 0xFFFFFFFF) < 16) return s.set<u32>(a[4], 16), kLength;
           return s.set<u64>(a[2], 0), s.set<u64>(a[2] + 8, 0), s.set<u32>(a[4], 16), 0;
         }
         auto* h = s.get(a[0]);
         if (!h) return kBadHandle;
         if ((u32)a[1] == 4) return (u32)a[3] != 2 ? kLength : (s.set<u8>(a[2], h->inherit), s.set<u8>(a[2] + 1, h->keep), s.set<u32>(a[4], 2), 0u);
         if ((u32)a[1] == 2) return s.typeInfo(*h, a[2], (u32)a[3], a[4]);
         return kBadClass;
       }},
      {"NtSetInformationObject", 4, NESTER_FN {
         auto* h = s.get(a[0]);
         if (!h) return kBadHandle;
         if ((u32)a[1] != 4) return kBadClass;
         if ((u32)a[3] != 2) return kLength;
         return h->inherit = s.e.get<u8>(a[2]) != 0, h->keep = s.e.get<u8>(a[2] + 1) != 0, 0;
       }},
      {"NtCreateDebugObject", 4, NESTER_FN {
         H h;
         h.kind = H::Debug;
         return s.setPtr(a[0], s.handle(h)), 0;
       }},
      {"NtRemoveProcessDebug|DbgUiDebugActiveProcess", 2, NESTER_FN { return 0xC0000353; }},  // ayıklanmıyor
      {"NtClose", 1, NESTER_FN {
         if (auto* h = s.get(a[0]); h && h->keep) return kKeepOpen;
         return s.handles.erase(a[0]) ? 0 : kBadHandle;
       }},
      {"CloseHandle", 1, NESTER_FN {
         if (auto* h = s.get(a[0]); h && h->keep) return s.fail(6);
         return s.handles.erase(a[0]) ? 1 : s.fail(6);
       }},
      {"DuplicateHandle", 7, NESTER_FN { return s.setPtr(a[3], a[1]), 1; }},
      {"NtDuplicateObject", 7, NESTER_FN { return s.setPtr(a[3], a[1]), 0; }},
      {"SetHandleInformation", 3, NESTER_FN {
         auto* h = s.get(a[0]);
         if (!h) return s.fail(6);
         if (a[1] & 1) h->inherit = a[2] & 1;
         if (a[1] & 2) h->keep = a[2] >> 1 & 1;
         return 1;
       }},
      {"GetHandleInformation", 2, NESTER_FN {
         auto* h = s.get(a[0]);
         return h ? (s.set<u32>(a[1], (u32)h->inherit | (u32)h->keep << 1), 1) : s.fail(6);
       }},
      {"DbgBreakPoint|DebugBreak", 0, NESTER_FN { return 0; }},
      {"DbgUiRemoteBreakin|DbgUserBreakPoint", 0, NESTER_FN { return 0; }},

      // ---- istisnalar ----
      {"__C_specific_handler", -4, NESTER_FN { return s.x64 ? s.specificHandler(a[0], a[1], a[2], a[3]) : 1; }},
      {"RtlUnwindEx|RtlUnwind", 6, NESTER_FN {  // x64: (hedef çerçeve, hedef adres, kayıt, dönüş değeri, bağlam, geçmiş)
         if (!s.x64) return 0;
         Emulator::Cpu c = s.e.saveCpu();
         c.ip = s.ptr(c.reg[RSP]), c.reg[RSP] += 8;  // çağıranın çerçevesinden başla
         if (!s.unwindTo(a[0], a[1], a[2], a[3], c, s.e.flags(), SIZE_MAX)) s.e.interrupt();
         return s.jumped = true, 0;
       }},
      {"RtlCaptureContext", 1, NESTER_FN {
         Emulator::Cpu c = s.e.saveCpu();
         c.ip = s.ptr(c.reg[RSP]), c.reg[RSP] += (u64)s.p;
         return s.saveContext(a[0], c), 0;
       }},
      {"RtlLookupFunctionEntry", 3, NESTER_FN {
         u64 base = 0;
         seh64::Function f;
         if (!s.x64 || !s.function(a[0], base, f)) return 0;
         return s.setPtr(a[1], base), f.at;
       }},
      {"AddVectoredExceptionHandler|RtlAddVectoredExceptionHandler", 2, NESTER_FN {
         const u64 h = s.nextVeh += 0x30;
         s.veh.insert(a[0] ? s.veh.begin() : s.veh.end(), {h, a[1]});
         return h;
       }},
      {"RemoveVectoredExceptionHandler|RtlRemoveVectoredExceptionHandler", 1, NESTER_FN { return std::erase_if(s.veh, [&](auto& v) { return v.first == a[0]; }) != 0; }},
      {"AddVectoredContinueHandler|RtlAddVectoredContinueHandler", 2, NESTER_FN { return s.nextVeh += 0x30; }},
      {"SetUnhandledExceptionFilter|RtlSetUnhandledExceptionFilter", 1, NESTER_FN {
         const u64 old = s.unhandled;
         return s.unhandled = a[0], old;
       }},
      {"UnhandledExceptionFilter", 1, NESTER_FN { return 1; }},
      {"SetErrorMode", 1, NESTER_FN { return 0; }},
      {"SetThreadErrorMode", 2, NESTER_FN { return s.set<u32>(a[1], 0), 1; }},
      {"GetErrorMode", 0, NESTER_FN { return 0; }},
      {"GetLastError|RtlGetLastWin32Error", 0, NESTER_FN { return s.error(); }},
      {"SetLastError|RtlSetLastWin32Error|RestoreLastError", 1, NESTER_FN { return s.error((u32)a[0]), 0; }},
      {"RtlNtStatusToDosError|LsaNtStatusToWinError", 1, NESTER_FN { return a[0] ? 317 : 0; }},

      // ---- dosyalar ----
      {"CreateFileA|CreateFileW", 7, NESTER_FN {
         u32 err = 0;
         const u64 h = s.open(s.wide ? s.e.readWide(a[0]) : toWide(s.text(a[0], false)), (u32)a[4], err);
         return s.fail(err, h);
       }},
      {"NtOpenFile", 6, openNt},
      {"NtCreateFile", 11, openNt},
      {"ReadFile", 5, NESTER_FN {
         auto* h = s.get(a[0], H::File);
         u64 got = 0;
         if (!h) return s.fail(6);
         if (!s.readAt(*h, a[1], a[2] & 0xFFFFFFFF, got)) return s.fail(998);
         return s.set<u32>(a[3], (u32)got), 1;
       }},
      {"NtReadFile", 9, NESTER_FN {
         auto* h = s.get(a[0], H::File);
         u64 got = 0;
         if (!h) return kBadHandle;
         if (a[7] && s.e.get<i64>(a[7]) >= 0) h->pos = s.e.get<u64>(a[7]);
         if (!s.readAt(*h, a[5], a[6] & 0xFFFFFFFF, got)) return kAccess;
         return s.set<u32>(a[4], got ? 0 : 0xC0000011), s.setPtr(a[4] + (u64)s.p, got), got ? 0 : 0xC0000011;
       }},
      {"WriteFile", 5, NESTER_FN {
         if (a[0] < 0x20) return s.set<u32>(a[3], (u32)a[2]), 1;  // konsol
         auto* h = s.get(a[0], H::File);
         if (!h) return s.fail(6);
         return s.writeAt(*h, a[1], a[2] & 0xFFFFFFFF) ? (s.set<u32>(a[3], (u32)a[2]), 1) : s.fail(998);
       }},
      {"SetFilePointer", 4, NESTER_FN {
         auto* h = s.get(a[0], H::File);
         if (!h) return s.fail(6, 0xFFFFFFFF);
         i64 d = a[2] ? (i64)((u64)s.e.get<u32>(a[2]) << 32 | (u32)a[1]) : (i64)(i32)a[1];
         if ((u32)a[3] == 1) d += (i64)h->pos;
         if ((u32)a[3] == 2) d += (i64)s.w.files[(size_t)h->file].data->size();
         if (d < 0) return s.fail(131, 0xFFFFFFFF);
         h->pos = (u64)d, s.error(0), s.set<u32>(a[2], (u32)(d >> 32));
         return (u32)d;
       }},
      {"SetFilePointerEx", 5, NESTER_FN {
         auto* h = s.get(a[0], H::File);
         if (!h) return s.fail(6);
         const int k = s.x64 ? 0 : 1;  // x86: 64 bitlik uzaklık iki argüman kaplar
         i64 d = s.x64 ? (i64)a[1] : (i64)(a[1] | a[2] << 32);
         const u32 how = (u32)a[3 + k];
         if (how == 1) d += (i64)h->pos;
         if (how == 2) d += (i64)s.w.files[(size_t)h->file].data->size();
         if (d < 0) return s.fail(131);
         return h->pos = (u64)d, s.set<u64>(a[2 + k], (u64)d), 1;
       }},
      {"GetFileSize", 2, NESTER_FN {
         auto* h = s.get(a[0], H::File);
         return h ? (s.set<u32>(a[1], 0), s.w.files[(size_t)h->file].data->size()) : s.fail(6, 0xFFFFFFFF);
       }},
      {"GetFileSizeEx", 2, NESTER_FN {
         auto* h = s.get(a[0], H::File);
         return h ? (s.set<u64>(a[1], s.w.files[(size_t)h->file].data->size()), 1) : s.fail(6);
       }},
      {"NtQueryInformationFile", 5, NESTER_FN {
         auto* h = s.get(a[0], H::File);
         if (!h) return kBadHandle;
         const u64 n = s.w.files[(size_t)h->file].data->size();
         if ((u32)a[4] == 5) return s.set<u64>(a[2], up(n, 0x1000)), s.set<u64>(a[2] + 8, n), s.set<u32>(a[2] + 16, 1), s.set<u32>(a[2] + 20, 0), 0;
         if ((u32)a[4] == 14) return s.set<u64>(a[2], h->pos), 0;
         return kBadClass;
       }},
      {"SetEndOfFile|FlushFileBuffers", 1, NESTER_FN { return 1; }},
      {"GetFileType", 1, NESTER_FN { return a[0] < 0x20 ? 2 : 1; }},
      {"CreateFileMappingA|CreateFileMappingW", 6, NESTER_FN {
         H h;
         h.kind = H::Section;
         if (auto* f = s.get(a[0], H::File)) h.file = f->file;
         h.size = (a[3] & 0xFFFFFFFF) << 32 | (a[4] & 0xFFFFFFFF), h.image = (a[2] & 0x1000000) != 0;
         return s.error(0), s.handle(h);
       }},
      {"OpenFileMappingA|OpenFileMappingW|OpenMutexA|OpenMutexW|OpenEventA|OpenEventW|OpenSemaphoreA|OpenSemaphoreW", 3, NESTER_FN { return s.fail(2); }},
      {"MapViewOfFile|MapViewOfFileEx", 5, NESTER_FN {
         auto* h = s.get(a[0], H::Section);
         return h ? s.view(*h, 0, (a[2] & 0xFFFFFFFF) << 32 | (a[3] & 0xFFFFFFFF), a[4], 4) : s.fail(6);
       }},
      {"UnmapViewOfFile", 1, NESTER_FN { return (u64)s.vfree(a[0], 0, 0x8000); }},
      {"NtCreateSection", 7, NESTER_FN {
         H h;
         h.kind = H::Section;
         if (auto* f = s.get(a[6], H::File)) h.file = f->file;
         if (a[3]) h.size = s.e.get<u64>(a[3]);
         h.image = (a[5] & 0x1000000) != 0;
         return s.setPtr(a[0], s.handle(h)), 0;
       }},
      {"NtOpenSection", 3, NESTER_FN {
         const int f = s.fileOf(s.unicode(s.ptr(a[2] + (u64)s.p * 2)));
         if (f < 0) return kNotFound;
         H h;
         h.kind = H::Section, h.file = f, h.image = true;
         return s.setPtr(a[0], s.handle(h)), 0;
       }},
      {"NtMapViewOfSection", 10, NESTER_FN {
         auto* h = s.get(a[0], H::Section);
         if (!h) return kBadHandle;
         const u64 r = s.view(*h, s.ptr(a[2]), a[5] ? s.e.get<u64>(a[5]) : 0, s.ptr(a[6]), (u32)a[9]);
         if (!r) return kNoMemory;
         auto* q = s.owner(r);
         return s.setPtr(a[2], r), s.setPtr(a[6], q ? q->size : 0), 0;
       }},
      {"NtUnmapViewOfSection", 2, NESTER_FN { return s.vfree(a[1], 0, 0x8000) ? 0 : kNotMapped; }},
      {"GetFileAttributesA|GetFileAttributesW", 1, NESTER_FN {
         const std::wstring q = s.wide ? s.e.readWide(a[0]) : toWide(s.text(a[0], false));
         return s.fileOf(q) >= 0 ? 0x20 : s.fail(2, 0xFFFFFFFF);
       }},
      {"DeleteFileA|DeleteFileW", 1, NESTER_FN { return 1; }},
      {"CreateDirectoryA|CreateDirectoryW|SetFileAttributesA|SetFileAttributesW|SetEnvironmentVariableA|SetEnvironmentVariableW", 2, NESTER_FN { return 1; }},
      {"SetCurrentDirectoryA|SetCurrentDirectoryW|RemoveDirectoryA|RemoveDirectoryW|SetDllDirectoryA|SetDllDirectoryW", 1, NESTER_FN { return 1; }},
      {"MoveFileA|MoveFileW", 2, NESTER_FN { return 1; }},
      {"CopyFileA|CopyFileW|MoveFileExA|MoveFileExW", 3, NESTER_FN { return 1; }},
      {"FindFirstFileA|FindFirstFileW", 2, NESTER_FN { return s.fail(2, ~0ull); }},
      {"FindNextFileA|FindNextFileW", 2, NESTER_FN { return s.fail(18); }},
      {"FindClose", 1, NESTER_FN { return 1; }},
      {"GetTempPathA|GetTempPathW", 2, NESTER_FN { return s.give(a[1], L"C:\\Users\\Deniz\\AppData\\Local\\Temp\\", a[0] & 0xFFFFFFFF); }},
      {"GetTempFileNameA|GetTempFileNameW", 4, NESTER_FN { return s.put(a[3], L"C:\\Users\\Deniz\\AppData\\Local\\Temp\\tmp4A1C.tmp", 260, s.wide), 0x4A1C; }},
      {"GetSystemDirectoryA|GetSystemDirectoryW", 2, NESTER_FN { return s.give(a[0], L"C:\\Windows\\system32", a[1] & 0xFFFFFFFF); }},
      {"GetWindowsDirectoryA|GetWindowsDirectoryW|GetSystemWindowsDirectoryA|GetSystemWindowsDirectoryW", 2, NESTER_FN { return s.give(a[0], L"C:\\Windows", a[1] & 0xFFFFFFFF); }},
      {"GetCurrentDirectoryA|GetCurrentDirectoryW", 2, NESTER_FN { return s.give(a[1], s.dir, a[0] & 0xFFFFFFFF); }},
      {"GetFullPathNameA|GetFullPathNameW", 4, NESTER_FN {
         const std::wstring q = s.full(s.wide ? s.e.readWide(a[0]) : toWide(s.text(a[0], false)));
         if (a[3]) s.setPtr(a[3], a[2] + (q.find_last_of(L'\\') + 1) * (s.wide ? 2 : 1));
         return s.give(a[2], q, a[1] & 0xFFFFFFFF);
       }},
      {"GetLongPathNameA|GetLongPathNameW|GetShortPathNameA|GetShortPathNameW", 3, NESTER_FN {
         const std::wstring q = s.wide ? s.e.readWide(a[0]) : toWide(s.text(a[0], false));
         return s.give(a[1], q, a[2] & 0xFFFFFFFF);
       }},
      {"GetDriveTypeA|GetDriveTypeW", 1, NESTER_FN { return 3; }},
      {"GetLogicalDrives", 0, NESTER_FN { return 0xC; }},
      {"GetVolumeInformationA|GetVolumeInformationW", 8, NESTER_FN {
         s.put(a[1], L"Windows", (size_t)a[2], s.wide), s.set<u32>(a[3], 0x6A3F1C82), s.set<u32>(a[4], 255), s.set<u32>(a[5], 0x3E72EFF);
         return s.put(a[6], L"NTFS", (size_t)a[7], s.wide), 1;
       }},
      {"GetDiskFreeSpaceExA|GetDiskFreeSpaceExW", 4, NESTER_FN { return s.set<u64>(a[1], 0x2B80000000), s.set<u64>(a[2], 0x7700000000), s.set<u64>(a[3], 0x2B80000000), 1; }},
      {"DeviceIoControl", 8, NESTER_FN { return s.fail(1); }},

      // ---- sistem bilgisi ----
      {"GetSystemInfo|GetNativeSystemInfo", 1, NESTER_FN {
         u8 z[48]{};
         s.e.write(a[0], z, s.x64 ? 48 : 36);
         s.set<u16>(a[0], s.x64 ? 9 : 0), s.set<u32>(a[0] + 4, 0x1000);
         if (s.x64) s.set<u64>(a[0] + 8, 0x10000), s.set<u64>(a[0] + 16, 0x7FFF'FFFE'FFFF), s.set<u64>(a[0] + 24, 0xFF), s.set<u32>(a[0] + 32, 8), s.set<u32>(a[0] + 36, 8664), s.set<u32>(a[0] + 40, 0x10000), s.set<u16>(a[0] + 44, 6), s.set<u16>(a[0] + 46, 0x9E0A);
         else s.set<u32>(a[0] + 8, 0x10000), s.set<u32>(a[0] + 12, 0x7FFEFFFF), s.set<u32>(a[0] + 16, 0xFF), s.set<u32>(a[0] + 20, 8), s.set<u32>(a[0] + 24, 586), s.set<u32>(a[0] + 28, 0x10000), s.set<u16>(a[0] + 32, 6), s.set<u16>(a[0] + 34, 0x9E0A);
         return 0;
       }},
      {"GetVersion", 0, NESTER_FN { return s.build << 16 | 10; }},
      {"GetVersionExA|GetVersionExW", 1, NESTER_FN { return queryVersion(s, a[0]); }},
      {"RtlGetVersion", 1, NESTER_FN { return queryVersion(s, a[0]), 0; }},
      {"RtlGetNtVersionNumbers", 3, NESTER_FN { return s.set<u32>(a[0], 10), s.set<u32>(a[1], 0), s.set<u32>(a[2], s.build | 0xF0000000), 0; }},
      {"VerifyVersionInfoA|VerifyVersionInfoW", 4, NESTER_FN { return 1; }},
      {"RtlVerifyVersionInfo", 4, NESTER_FN { return 0; }},
      {"VerSetConditionMask", 4, NESTER_FN { return a[0]; }},
      {"IsWow64Process", 2, NESTER_FN { return s.set<u32>(a[1], 0), 1; }},
      {"IsWow64Process2", 3, NESTER_FN { return s.set<u16>(a[1], 0), s.set<u16>(a[2], s.x64 ? 0x8664 : 0x14C), 1; }},
      {"IsProcessorFeaturePresent|RtlIsProcessorFeaturePresent", 1, NESTER_FN { return a[0] == 6 || a[0] == 7 || a[0] == 8 || a[0] == 10 || a[0] == 12 || a[0] == 13 || a[0] == 14; }},
      {"GetTickCount|timeGetTime", 0, NESTER_FN { return (u32)(0x02F4A1C8 + s.nano() / 1'000'000); }},
      {"GetTickCount64", 0, NESTER_FN { return 0x02F4A1C8 + s.nano() / 1'000'000; }},
      {"QueryPerformanceCounter|RtlQueryPerformanceCounter", 1, NESTER_FN { return s.set<u64>(a[0], 0x7341C0A2F1 + s.nano() / 100), 1; }},
      {"QueryPerformanceFrequency|RtlQueryPerformanceFrequency", 1, NESTER_FN { return s.set<u64>(a[0], 10'000'000), 1; }},
      {"NtQueryPerformanceCounter", 2, NESTER_FN { return s.set<u64>(a[0], 0x7341C0A2F1 + s.nano() / 100), s.set<u64>(a[1], 10'000'000), 0; }},
      {"GetSystemTimeAsFileTime|GetSystemTimePreciseAsFileTime", 1, NESTER_FN { return s.set<u64>(a[0], s.fileTime()), 0; }},
      {"NtQuerySystemTime", 1, NESTER_FN { return s.set<u64>(a[0], s.fileTime()), 0; }},
      {"GetSystemTime", 1, NESTER_FN { return s.systemTime(a[0], s.fileTime()), 0; }},
      {"GetLocalTime", 1, NESTER_FN { return s.systemTime(a[0], s.fileTime() + 3ull * 36'000'000'000), 0; }},
      {"FileTimeToSystemTime", 2, NESTER_FN { return s.systemTime(a[1], s.e.get<u64>(a[0])), 1; }},
      {"FileTimeToLocalFileTime", 2, NESTER_FN { return s.set<u64>(a[1], s.e.get<u64>(a[0]) + 3ull * 36'000'000'000), 1; }},
      {"SystemTimeToFileTime", 2, NESTER_FN {
         SYSTEMTIME y{};
         FILETIME f{};
         s.e.read(a[0], &y, sizeof y);
         if (!SystemTimeToFileTime(&y, &f)) return s.fail(87);
         return s.set<u64>(a[1], (u64)f.dwHighDateTime << 32 | f.dwLowDateTime), 1;
       }},
      {"GetTimeZoneInformation", 1, NESTER_FN {
         u8 z[172]{};
         return s.e.write(a[0], z, sizeof z), s.set<i32>(a[0], -180), 0;
       }},
      {"GetComputerNameA|GetComputerNameW", 2, NESTER_FN { return s.put(a[0], L"DESKTOP-7K2M9QF", s.e.get<u32>(a[1]), s.wide), s.set<u32>(a[1], 15), 1; }},
      {"GetComputerNameExA|GetComputerNameExW", 3, NESTER_FN { return s.put(a[1], L"DESKTOP-7K2M9QF", s.e.get<u32>(a[2]), s.wide), s.set<u32>(a[2], 15), 1; }},
      {"GetUserNameA|GetUserNameW", 2, NESTER_FN { return s.put(a[0], L"Deniz", s.e.get<u32>(a[1]), s.wide), s.set<u32>(a[1], 6), 1; }},
      {"GetSystemFirmwareTable", 4, NESTER_FN {
         if ((u32)a[0] != 'RSMB') return s.fail(1168);
         const auto b = I::smbios();
         if ((a[3] & 0xFFFFFFFF) >= b.size()) s.e.write(a[2], b.data(), b.size());
         return b.size();
       }},
      {"EnumSystemFirmwareTables", 3, NESTER_FN {
         if ((a[2] & 0xFFFFFFFF) >= 4) s.set<u32>(a[1], 0);
         return 4;
       }},
      {"GetACP", 0, NESTER_FN { return 1254; }},
      {"GetOEMCP", 0, NESTER_FN { return 857; }},
      {"GetCPInfo", 2, NESTER_FN {
         u8 z[20]{};
         return s.e.write(a[1], z, 18), s.set<u32>(a[1], 1), s.set<u8>(a[1] + 4, '?'), 1;
       }},
      {"IsValidCodePage", 1, NESTER_FN { return 1; }},
      {"GetUserDefaultLCID|GetSystemDefaultLCID|GetThreadLocale", 0, NESTER_FN { return 0x41F; }},
      {"GetUserDefaultLangID|GetSystemDefaultLangID|GetUserDefaultUILanguage|GetSystemDefaultUILanguage", 0, NESTER_FN { return 0x41F; }},
      {"GetCommandLineA", 0, NESTER_FN { return s.cmdA; }},
      {"GetCommandLineW", 0, NESTER_FN { return s.cmdW; }},
      {"GetStartupInfoA|GetStartupInfoW", 1, NESTER_FN {
         u8 z[104]{};
         return s.e.write(a[0], z, s.x64 ? 104 : 68), s.set<u32>(a[0], s.x64 ? 104 : 68), 0;
       }},
      {"GetEnvironmentStringsW", 0, NESTER_FN { return s.envW; }},
      {"GetEnvironmentStrings|GetEnvironmentStringsA", 0, NESTER_FN { return s.envA; }},
      {"FreeEnvironmentStringsA|FreeEnvironmentStringsW", 1, NESTER_FN { return 1; }},
      {"GetEnvironmentVariableA|GetEnvironmentVariableW", 3, NESTER_FN {
         const std::wstring q = lower(s.wide ? s.e.readWide(a[0]) : toWide(s.text(a[0], false)));
         auto it = s.env.find(q);
         return it == s.env.end() ? s.fail(203) : s.give(a[1], it->second, a[2] & 0xFFFFFFFF);
       }},
      {"ExpandEnvironmentStringsA|ExpandEnvironmentStringsW", 3, NESTER_FN {
         std::wstring q = s.wide ? s.e.readWide(a[0]) : toWide(s.text(a[0], false));
         for (size_t i = 0; (i = q.find(L'%', i)) != q.npos;) {
           const size_t j = q.find(L'%', i + 1);
           if (j == q.npos) break;
           auto it = s.env.find(lower(q.substr(i + 1, j - i - 1)));
           if (it == s.env.end()) { i = j; continue; }
           q.replace(i, j - i + 1, it->second), i += it->second.size();
         }
         const u64 n = q.size() + 1;
         if (n <= (a[2] & 0xFFFFFFFF)) s.put(a[1], q, (size_t)n, s.wide);
         return n;
       }},
      {"GetStdHandle", 1, NESTER_FN { return (u32)a[0] == 0xFFFFFFF6 ? 0x10 : (u32)a[0] == 0xFFFFFFF5 ? 0x14 : 0x18; }},
      {"SetStdHandle|SetConsoleMode|SetConsoleCtrlHandler", 2, NESTER_FN { return 1; }},
      {"SetConsoleTitleA|SetConsoleTitleW", 1, NESTER_FN { return 1; }},
      {"GetConsoleMode", 2, NESTER_FN { return s.set<u32>(a[1], 3), 1; }},
      {"AllocConsole|FreeConsole", 0, NESTER_FN { return 1; }},
      {"GetConsoleWindow", 0, NESTER_FN { return 0; }},
      {"WriteConsoleA|WriteConsoleW", 5, NESTER_FN { return s.set<u32>(a[3], (u32)a[2]), 1; }},

      // ---- eşitleme ----
      {"InitializeCriticalSection|EnterCriticalSection|LeaveCriticalSection|DeleteCriticalSection|InitializeSRWLock|AcquireSRWLockExclusive|ReleaseSRWLockExclusive|AcquireSRWLockShared|ReleaseSRWLockShared|"
       "WakeAllConditionVariable|WakeConditionVariable|InitializeConditionVariable|RtlEnterCriticalSection|RtlLeaveCriticalSection|RtlInitializeCriticalSection|RtlDeleteCriticalSection|RtlAcquireSRWLockExclusive|"
       "RtlReleaseSRWLockExclusive|RtlAcquireSRWLockShared|RtlReleaseSRWLockShared|InitializeSListHead|RtlInitializeSListHead|InterlockedFlushSList|RtlInterlockedFlushSList|RtlAcquirePebLock|RtlReleasePebLock", 1, NESTER_FN { return 0; }},
      {"TryEnterCriticalSection|TryAcquireSRWLockExclusive|RtlTryEnterCriticalSection|RtlTryAcquireSRWLockExclusive", 1, NESTER_FN { return 1; }},
      {"InitializeCriticalSectionAndSpinCount", 2, NESTER_FN { return 1; }},
      {"RtlInitializeCriticalSectionAndSpinCount", 2, NESTER_FN { return 0; }},
      {"InitializeCriticalSectionEx", 3, NESTER_FN { return 1; }},
      {"SetCriticalSectionSpinCount", 2, NESTER_FN { return 0; }},
      {"InitOnceExecuteOnce", 4, NESTER_FN {
         if (s.e.get<u32>(a[0]) == 2) return 1;
         u64 r = 0;
         if (!s.invoke(a[1], {a[0], a[2], a[3]}, r)) return s.jumped = true, 0;
         return s.set<u32>(a[0], 2), r;
       }},
      {"CreateMutexA|CreateMutexW", 3, NESTER_FN { return s.error(0), s.handle({}); }},
      {"CreateMutexExA|CreateMutexExW|CreateEventExA|CreateEventExW|CreateEventA|CreateEventW|CreateSemaphoreA|CreateSemaphoreW", 4, NESTER_FN { return s.error(0), s.handle({}); }},
      {"NtCreateEvent", 5, NESTER_FN { return s.setPtr(a[0], s.handle({})), 0; }},
      {"NtCreateMutant", 4, NESTER_FN { return s.setPtr(a[0], s.handle({})), 0; }},
      {"SetEvent|ResetEvent|ReleaseMutex", 1, NESTER_FN { return 1; }},
      {"ReleaseSemaphore", 3, NESTER_FN { return 1; }},
      {"EncodePointer|DecodePointer|RtlEncodePointer|RtlDecodePointer|EncodeSystemPointer|DecodeSystemPointer", 1, NESTER_FN { return a[0]; }},
      {"InterlockedIncrement", 1, NESTER_FN { const u32 v = s.e.get<u32>(a[0]) + 1; return s.set<u32>(a[0], v), v; }},
      {"InterlockedDecrement", 1, NESTER_FN { const u32 v = s.e.get<u32>(a[0]) - 1; return s.set<u32>(a[0], v), v; }},
      {"InterlockedExchange", 2, NESTER_FN { const u32 v = s.e.get<u32>(a[0]); return s.set<u32>(a[0], (u32)a[1]), v; }},
      {"InterlockedExchangeAdd", 2, NESTER_FN { const u32 v = s.e.get<u32>(a[0]); return s.set<u32>(a[0], v + (u32)a[1]), v; }},
      {"InterlockedCompareExchange", 3, NESTER_FN {
         const u32 v = s.e.get<u32>(a[0]);
         if (v == (u32)a[2]) s.set<u32>(a[0], (u32)a[1]);
         return v;
       }},

      // ---- metin ----
      {"lstrlenA|lstrlenW", 1, NESTER_FN { return !a[0] ? 0 : s.wide ? s.e.readWide(a[0], 0x100000).size() : s.e.readString(a[0], 0x100000).size(); }},
      {"lstrcpyA|lstrcpyW", 2, NESTER_FN { return s.copy(a[0], a[1], s.wide ? s.e.readWide(a[1], 0x100000).size() * 2 + 2 : s.e.readString(a[1], 0x100000).size() + 1), a[0]; }},
      {"lstrcatA|lstrcatW", 2, NESTER_FN {
         const u64 z = s.wide ? 2 : 1, n = s.wide ? s.e.readWide(a[0], 0x100000).size() : s.e.readString(a[0], 0x100000).size();
         return s.copy(a[0] + n * z, a[1], (s.wide ? s.e.readWide(a[1], 0x100000).size() : s.e.readString(a[1], 0x100000).size()) * z + z), a[0];
       }},
      {"lstrcpynA|lstrcpynW", 3, NESTER_FN {
         const std::wstring q = s.wide ? s.e.readWide(a[1]) : toWide(s.text(a[1], false));
         return s.put(a[0], q, (size_t)(a[2] & 0x7FFFFFFF), s.wide), a[0];
       }},
      {"lstrcmpA|lstrcmpW", 2, NESTER_FN { const int c = s.text(a[0]).compare(s.text(a[1])); return (u64)(i64)(c < 0 ? -1 : c > 0); }},
      {"lstrcmpiA|lstrcmpiW", 2, NESTER_FN { const int c = lower(s.text(a[0])).compare(lower(s.text(a[1]))); return (u64)(i64)(c < 0 ? -1 : c > 0); }},
      {"MultiByteToWideChar", 6, NESTER_FN {
         const i32 n = (i32)a[3];
         std::string b;
         if (n < 0) b = s.e.readString(a[2], 0x100000), b += '\0';
         else b.resize((size_t)std::min(n, 0x1000000)), s.e.read(a[2], b.data(), b.size());
         std::wstring r;
         if ((u32)a[0] == 65001) r = toWide(b);
         else
           for (unsigned char c : b) r += (wchar_t)c;
         const i32 cap = (i32)a[5];
         if (cap <= 0) return r.size();
         if ((size_t)cap < r.size()) return s.fail(122);
         return s.e.write(a[4], r.data(), r.size() * 2), r.size();
       }},
      {"WideCharToMultiByte", 8, NESTER_FN {
         const i32 n = (i32)a[3];
         std::wstring b;
         if (n < 0) b = s.e.readWide(a[2], 0x100000), b += L'\0';
         else b.resize((size_t)std::min(n, 0x800000)), s.e.read(a[2], b.data(), b.size() * 2);
         std::string r;
         if ((u32)a[0] == 65001) r = toUtf8(b);
         else
           for (wchar_t c : b) r += c < 0x100 ? (char)c : '?';
         const i32 cap = (i32)a[5];
         if (cap <= 0) return r.size();
         if ((size_t)cap < r.size()) return s.fail(122);
         return s.e.write(a[4], r.data(), r.size()), r.size();
       }},
      {"RtlInitUnicodeString", 2, NESTER_FN { return s.setUnicode(a[0], a[1], s.e.readWide(a[1]).size()), 0; }},
      {"RtlInitAnsiString|RtlInitString", 2, NESTER_FN {
         const size_t n = s.e.readString(a[1]).size();
         return s.set<u16>(a[0], (u16)n), s.set<u16>(a[0] + 2, (u16)(n + 1)), s.setPtr(a[0] + (u64)s.p, a[1]), 0;
       }},
      {"RtlAnsiStringToUnicodeString", 3, NESTER_FN {
         const std::wstring q = toWide(s.ansi(a[1]));
         u64 b = s.ptr(a[0] + (u64)s.p);
         if (a[2] & 0xFF) b = s.halloc(q.size() * 2 + 2);
         return s.put(b, q, q.size() + 1, true), s.setUnicode(a[0], b, q.size()), 0;
       }},
      {"RtlUnicodeStringToAnsiString", 3, NESTER_FN {
         const std::wstring q = s.unicode(a[1]);
         u64 b = s.ptr(a[0] + (u64)s.p);
         if (a[2] & 0xFF) b = s.halloc(q.size() + 1);
         return s.put(b, q, q.size() + 1, false), s.set<u16>(a[0], (u16)q.size()), s.set<u16>(a[0] + 2, (u16)(q.size() + 1)), s.setPtr(a[0] + (u64)s.p, b), 0;
       }},
      {"RtlFreeUnicodeString|RtlFreeAnsiString", 1, NESTER_FN { return 0; }},
      {"CharUpperA|CharUpperW|CharLowerA|CharLowerW", 1, NESTER_FN {
         const bool upper = s.fn->name[4] == 'U';
         auto turn = [&](u32 c) { return upper ? (c >= 'a' && c <= 'z' ? c - 32 : c) : (c >= 'A' && c <= 'Z' ? c + 32 : c); };
         if (a[0] < 0x10000) return turn((u32)a[0]);
         std::wstring q = s.wide ? s.e.readWide(a[0]) : toWide(s.text(a[0], false));
         for (wchar_t& c : q) c = (wchar_t)turn(c);
         return s.put(a[0], q, q.size() + 1, s.wide), a[0];
       }},
      {"wsprintfA|wsprintfW", -2, NESTER_FN { const std::wstring q = toWide(s.formatStack(a[1], s.wide, 2)); return s.put(a[0], q, 1025, s.wide); }},
      {"wvsprintfA|wvsprintfW", 3, NESTER_FN { const std::wstring q = toWide(s.formatList(a[1], s.wide, a[2])); return s.put(a[0], q, 1025, s.wide); }},
      {"CompareStringA|CompareStringW", 6, NESTER_FN {
         auto get = [&](u64 at, i32 n) {
           std::string q = s.text(at);
           if (n >= 0 && (size_t)n < q.size()) q.resize((size_t)n);
           return a[1] & 1 ? lower(q) : q;
         };
         const int c = get(a[2], (i32)a[3]).compare(get(a[4], (i32)a[5]));
         return c < 0 ? 1 : c > 0 ? 3 : 2;
       }},

      // ---- pencere, kayıt defteri, güvenlik ----
      {"MessageBoxA|MessageBoxW", 4, NESTER_FN {
         if (s.w.messages.size() < 200) s.w.messages.push_back((a[2] ? s.text(a[2]) + ": " : std::string()) + s.text(a[1]));
         return (a[3] & 0xF) == 4 ? 6 : 1;
       }},
      {"FindWindowA|FindWindowW", 2, NESTER_FN { return 0; }},
      {"FindWindowExA|FindWindowExW", 4, NESTER_FN { return 0; }},
      {"EnumWindows", 2, NESTER_FN { return 1; }},
      {"EnumThreadWindows|EnumChildWindows", 3, NESTER_FN { return 1; }},
      {"GetForegroundWindow|GetDesktopWindow|GetShellWindow|GetActiveWindow", 0, NESTER_FN { return 0x10010; }},
      {"GetWindowThreadProcessId", 2, NESTER_FN { return s.set<u32>(a[1], 0x1A2C), 0x1A30; }},
      {"GetWindowTextA|GetWindowTextW|GetClassNameA|GetClassNameW", 3, NESTER_FN { return s.put(a[1], L"Progman", (size_t)a[2], s.wide); }},
      {"GetSystemMetrics", 1, NESTER_FN { return a[0] == 0 ? 1920 : a[0] == 1 ? 1080 : 0; }},
      {"GetCursorPos", 1, NESTER_FN { return s.set<u32>(a[0], 700 + (u32)(s.nano() / 40'000'000 % 400)), s.set<u32>(a[0] + 4, 420 + (u32)(s.nano() / 70'000'000 % 200)), 1; }},
      {"GetAsyncKeyState|GetKeyState", 1, NESTER_FN { return 0; }},
      {"GetLastInputInfo", 1, NESTER_FN { return s.set<u32>(a[0] + 4, (u32)(0x02F4A1C8 + s.nano() / 1'000'000 - 300)), 1; }},
      {"BlockInput", 1, NESTER_FN { return 1; }},
      {"RegOpenKeyA|RegOpenKeyW", 3, openKey},
      {"RegOpenKeyExA|RegOpenKeyExW", 5, openKey},
      {"RegQueryValueExA|RegQueryValueExW", 6, openKey},
      {"RegGetValueA|RegGetValueW", 7, openKey},
      {"RegEnumKeyExA|RegEnumKeyExW|RegEnumValueA|RegEnumValueW", 8, NESTER_FN { return 259; }},
      {"RegCreateKeyExA|RegCreateKeyExW", 9, NESTER_FN { return s.setPtr(a[7], s.handle({})), s.set<u32>(a[8], 1), 0; }},
      {"RegSetValueExA|RegSetValueExW", 6, NESTER_FN { return 0; }},
      {"RegDeleteValueA|RegDeleteValueW", 2, NESTER_FN { return 0; }},
      {"RegCloseKey", 1, NESTER_FN { return 0; }},
      {"NtOpenKey", 3, NESTER_FN { return kNotFound; }},
      {"NtOpenKeyEx", 4, NESTER_FN { return kNotFound; }},
      {"NtQueryValueKey", 6, NESTER_FN { return kNotFound; }},
      {"OpenProcessToken", 3, NESTER_FN { return s.setPtr(a[2], s.handle({})), 1; }},
      {"NtOpenProcessToken", 3, NESTER_FN { return s.setPtr(a[2], s.handle({})), 0; }},
      {"OpenThreadToken", 4, NESTER_FN { return s.fail(1008); }},
      {"LookupPrivilegeValueA|LookupPrivilegeValueW", 3, NESTER_FN { return s.set<u64>(a[2], 20), 1; }},
      {"AdjustTokenPrivileges", 6, NESTER_FN { return s.error(1300), 1; }},
      {"GetTokenInformation", 5, NESTER_FN { return s.fail(87); }},
      {"NtOpenDirectoryObject", 3, NESTER_FN { return kNotFound; }},
      {"NtQueryDirectoryObject", 7, NESTER_FN { return 0x8000001A; }},

      // ---- C kitaplığı (paketleyici kendi CRT'siyle derlenmişse) ----
      {"malloc|_malloc_base|??2@YAPAXI@Z|??2@YAPEAX_K@Z|??_U@YAPAXI@Z|??_U@YAPEAX_K@Z", -1, NESTER_FN { return s.halloc(a[0]); }},
      {"free|_free_base|??3@YAXPAX@Z|??3@YAXPEAX@Z|??_V@YAXPAX@Z|??_V@YAXPEAX@Z", -1, NESTER_FN { return s.blocks.erase(a[0]), 0; }},
      {"calloc|_calloc_base", -2, NESTER_FN { return a[0] && a[1] > 0x04000000 / a[0] ? 0 : s.halloc(a[0] * a[1]); }},
      {"realloc|_realloc_base", -2, NESTER_FN { return s.hrealloc(a[0], a[1]); }},
      {"_msize", -1, NESTER_FN { return s.blocks.count(a[0]) ? s.blocks[a[0]] : 0; }},
      {"memcpy|memmove", -3, NESTER_FN { return s.copy(a[0], a[1], a[2]), a[0]; }},
      {"memcpy_s|memmove_s", -4, NESTER_FN { return s.copy(a[0], a[2], a[3]), 0; }},
      {"memset", -3, NESTER_FN {
         const std::vector<u8> z((size_t)std::min<u64>(a[2], 0x10000000), (u8)a[1]);
         return s.e.write(a[0], z.data(), z.size()), a[0];
       }},
      {"memcmp", -3, NESTER_FN {
         for (u64 i = 0; i < a[2]; i++)
           if (const int c = (int)s.e.get<u8>(a[0] + i) - (int)s.e.get<u8>(a[1] + i)) return (u64)(i64)(c < 0 ? -1 : 1);
         return 0;
       }},
      {"strlen", -1, NESTER_FN { return s.e.readString(a[0], 0x1000000).size(); }},
      {"wcslen", -1, NESTER_FN { return s.e.readWide(a[0], 0x1000000).size(); }},
      {"strcpy", -2, NESTER_FN { return s.copy(a[0], a[1], s.e.readString(a[1], 0x100000).size() + 1), a[0]; }},
      {"wcscpy", -2, NESTER_FN { return s.copy(a[0], a[1], s.e.readWide(a[1], 0x100000).size() * 2 + 2), a[0]; }},
      {"strcat", -2, NESTER_FN { return s.copy(a[0] + s.e.readString(a[0], 0x100000).size(), a[1], s.e.readString(a[1], 0x100000).size() + 1), a[0]; }},
      {"wcscat", -2, NESTER_FN { return s.copy(a[0] + s.e.readWide(a[0], 0x100000).size() * 2, a[1], s.e.readWide(a[1], 0x100000).size() * 2 + 2), a[0]; }},
      {"strcmp", -2, NESTER_FN { const int c = s.text(a[0], false).compare(s.text(a[1], false)); return (u64)(i64)(c < 0 ? -1 : c > 0); }},
      {"wcscmp", -2, NESTER_FN { const int c = s.text(a[0], true).compare(s.text(a[1], true)); return (u64)(i64)(c < 0 ? -1 : c > 0); }},
      {"_stricmp|stricmp|_strcmpi", -2, NESTER_FN { const int c = lower(s.text(a[0], false)).compare(lower(s.text(a[1], false))); return (u64)(i64)(c < 0 ? -1 : c > 0); }},
      {"_wcsicmp|wcsicmp", -2, NESTER_FN { const int c = lower(s.text(a[0], true)).compare(lower(s.text(a[1], true))); return (u64)(i64)(c < 0 ? -1 : c > 0); }},
      {"strncmp", -3, NESTER_FN { const int c = s.text(a[0], false, (size_t)a[2]).compare(s.text(a[1], false, (size_t)a[2])); return (u64)(i64)(c < 0 ? -1 : c > 0); }},
      {"strstr", -2, NESTER_FN { const size_t k = s.text(a[0], false).find(s.text(a[1], false)); return k == std::string::npos ? 0 : a[0] + k; }},
      {"strchr", -2, NESTER_FN { const size_t k = s.text(a[0], false).find((char)a[1]); return k == std::string::npos ? 0 : a[0] + k; }},
      {"strrchr", -2, NESTER_FN { const size_t k = s.text(a[0], false).rfind((char)a[1]); return k == std::string::npos ? 0 : a[0] + k; }},
      {"sprintf", -2, NESTER_FN { const std::wstring q = toWide(s.formatStack(a[1], false, 2)); return s.put(a[0], q, 0x10000, false); }},
      {"printf|puts|_cprintf", -1, NESTER_FN { return s.formatStack(a[0], false, 1).size(); }},
      {"rand", 0, NESTER_FN { return (s.seed = s.seed * 214013 + 2531011) >> 16 & 0x7FFF; }},
      {"srand", -1, NESTER_FN { return s.seed = (u32)a[0], 0; }},
      {"time|_time64|_time32", -1, NESTER_FN {
         const u64 v = s.fileTime() / 10'000'000 - 11'644'473'600ull;
         if (a[0]) s.fn->name == "_time64" || s.x64 ? s.set<u64>(a[0], v) : s.set<u32>(a[0], (u32)v);
         return v;
       }},
      {"clock", 0, NESTER_FN { return s.nano() / 1'000'000; }},
      {"exit|_exit|_Exit|abort|_cexit|quick_exit", -1, NESTER_FN {
         if (s.fn->name == "_cexit") return 0;
         return s.w.exited = true, s.w.exitCode = (u32)a[0], s.e.interrupt(), s.jumped = true, 0;
       }},
      {"_initterm", -2, NESTER_FN {
         u64 r = 0;
         for (u64 q = a[0]; q < a[1]; q += (u64)s.p)
           if (const u64 f = s.ptr(q); f && !s.invoke(f, {}, r)) return s.jumped = true, 0;
         return 0;
       }},
      {"_initterm_e", -2, NESTER_FN {
         u64 r = 0;
         for (u64 q = a[0]; q < a[1]; q += (u64)s.p)
           if (const u64 f = s.ptr(q)) {
             if (!s.invoke(f, {}, r)) return s.jumped = true, 0;
             if ((u32)r) return r;
           }
         return 0;
       }},
      {"__set_app_type|_set_app_type|_set_fmode|_configthreadlocale|_set_new_mode|__setusermatherr|_configure_narrow_argv|_configure_wide_argv|_initialize_narrow_environment|_initialize_wide_environment|_crt_atexit|"
       "_initialize_onexit_table|_register_thread_local_exe_atexit_callback|_lock|_unlock|_c_exit|__crtSetUnhandledExceptionFilter|_seh_filter_exe|_seh_filter_dll|_crt_at_quick_exit|_amsg_exit|setlocale|_fpreset|__setargv", -1,
       NESTER_FN { return 0; }},
      {"_register_onexit_function|_controlfp|_control87|signal|_set_invalid_parameter_handler", -2, NESTER_FN { return 0; }},
      {"_controlfp_s", -3, NESTER_FN { return 0; }},
      {"atexit|_onexit|__dllonexit", -1, NESTER_FN { return s.fn->name == "atexit" ? 0 : a[0]; }},
      {"__p__fmode|__p__commode|__p___argc|__p___argv|__p___wargv|_get_initial_narrow_environment|_get_initial_wide_environment|__p__acmdln|__p__wcmdln|__p__environ|_errno|__doserrno", 0, NESTER_FN {
         static const std::unordered_map<std::string, int> k = {{"__p__fmode", 0}, {"__p__commode", 1}, {"_errno", 2}, {"__doserrno", 3}};
         if (auto it = k.find(s.fn->name); it != k.end()) return s.crt + (u64)it->second * 8;
         if (s.fn->name == "__p___argc") return s.crt + 32;
         if (s.fn->name == "__p___argv") return s.crt + 40;
         if (s.fn->name == "__p___wargv") return s.crt + 48;
         if (s.fn->name == "__p__acmdln") return s.crt + 56;
         if (s.fn->name == "__p__wcmdln") return s.crt + 64;
         return s.crt + 80;
       }},
      {"_get_narrow_winmain_command_line", 0, NESTER_FN { return s.cmdA; }},
      {"_get_wide_winmain_command_line", 0, NESTER_FN { return s.cmdW; }},
      {"__getmainargs", -5, NESTER_FN { return s.set<u32>(a[0], 1), s.setPtr(a[1], s.ptr(s.crt + 40)), s.setPtr(a[2], s.crt + 80), 0; }},
      {"__wgetmainargs", -5, NESTER_FN { return s.set<u32>(a[0], 1), s.setPtr(a[1], s.ptr(s.crt + 48)), s.setPtr(a[2], s.crt + 80), 0; }},
  };
  n = std::size(t);
  return t;
}
#undef NESTER_FN

namespace {

const FakeWindows::Api* apiOf(const std::string& name, bool& wide) {
  static const std::unordered_map<std::string_view, const FakeWindows::Api*> map = [] {
    std::unordered_map<std::string_view, const FakeWindows::Api*> m;
    size_t n = 0;
    const FakeWindows::Api* t = apiTable(n);
    for (size_t i = 0; i < n; i++)
      for (std::string_view s = t[i].names; !s.empty();) {
        const size_t k = s.find('|');
        m.emplace(s.substr(0, k), &t[i]);
        if (k == s.npos) break;
        s.remove_prefix(k + 1);
      }
    return m;
  }();
  wide = !name.empty() && name.back() == 'W';
  std::string_view s = name;
  std::string t;
  if (s.starts_with("Zw")) t = "Nt" + name.substr(2), s = t;
  if (s.starts_with("_o_")) s.remove_prefix(3);
  auto it = map.find(s);
  return it == map.end() ? nullptr : it->second;
}

// PE başlığındaki dizin (bellek düzenindeki görüntüden)
std::pair<u32, u32> directory(std::span<const u8> m, int i) {
  auto get = [&](size_t at) {
    u32 v = 0;
    if (at + 4 <= m.size()) std::memcpy(&v, m.data() + at, 4);
    return v;
  };
  const size_t nt = get(0x3C);
  const bool x64 = (get(nt + 24) & 0xFFFF) == 0x20B;
  const size_t o = nt + 24 + (x64 ? 112 : 96) + (size_t)i * 8;
  return {get(o), get(o + 4)};
}

}  // namespace

// ---------------------------------------------------------------- kurulum

FakeWindows::FakeWindows(Emulator& e, const Image& img) : E(e), I(img), x64(img.x64), impl_(std::make_unique<Impl>(*this, e)) {
  Impl& s = *impl_;
  nextBase_ = x64 ? 0x7FFC'3A00'0000 : 0x76E0'0000;  // DLL'ler buradan aşağıya dizilir
  nextAlloc_ = x64 ? 0x0000'01F2'6000'0000 : 0x0200'0000;
  const u64 teb = E.teb(), peb = teb + 0x2000;
  auto keep = [&](u64 va, u64 n, u32 prot, u32 type) { s.region(va & ~0xFFFull, up(n, 0x1000), 0x1000, prot, type, va & ~0xFFFull); };
  keep(E.stackTop() - 0xFF000, 0x100000, 4, 0x20000), keep(teb, 0x4000, 4, 0x20000);
  const u64 heap = E.alloc(16) & ~0xFFFull;
  keep(heap, x64 ? 0x10000000 : 0x08000000, 4, 0x20000);
  E.map(kShared, 0x1000), keep(kShared, 0x1000, 2, 0x20000);
  auto wptr = [&](u64 at, u64 v) { s.setPtr(at, v); };

  // Yollar ve ortam
  std::string shown;
  for (char c : img.name) shown += (u8)c < 0x80 && c != '%' && c != '"' && c >= ' ' ? c : '_';
  if (shown.empty()) shown = img.dll ? "kitaplik.dll" : "program.exe";
  s.dir = L"C:\\Users\\Deniz\\Desktop";
  const std::wstring own = s.dir + L"\\" + toWide(shown);
  s.self = img.dll ? L"C:\\Windows\\System32\\rundll32.exe" : own;
  s.cmd = img.dll ? L"rundll32.exe \"" + own + L"\",#1" : L"\"" + own + L"\"";
  s.env = {{L"username", L"Deniz"}, {L"computername", L"DESKTOP-7K2M9QF"}, {L"userprofile", L"C:\\Users\\Deniz"}, {L"systemroot", L"C:\\Windows"}, {L"windir", L"C:\\Windows"}, {L"systemdrive", L"C:"},
           {L"temp", L"C:\\Users\\Deniz\\AppData\\Local\\Temp"}, {L"tmp", L"C:\\Users\\Deniz\\AppData\\Local\\Temp"}, {L"appdata", L"C:\\Users\\Deniz\\AppData\\Roaming"},
           {L"localappdata", L"C:\\Users\\Deniz\\AppData\\Local"}, {L"programfiles", L"C:\\Program Files"}, {L"programdata", L"C:\\ProgramData"}, {L"public", L"C:\\Users\\Public"},
           {L"comspec", L"C:\\Windows\\system32\\cmd.exe"}, {L"path", L"C:\\Windows\\system32;C:\\Windows"}, {L"os", L"Windows_NT"}, {L"number_of_processors", L"8"}, {L"homepath", L"\\Users\\Deniz"}, {L"homedrive", L"C:"}};
  std::wstring block;
  for (auto& [k, v] : s.env) {
    std::wstring q = k;
    for (wchar_t& c : q) c = (wchar_t)toupper(c);
    block += q + L"=" + v + L'\0';
  }
  s.envW = E.alloc(block.size() * 2 + 2), E.write(s.envW, block.data(), block.size() * 2);
  s.envA = E.alloc(block.size() + 1);
  for (size_t i = 0; i < block.size(); i++) E.put<u8>(s.envA + i, (u8)block[i]);
  s.cmdA = s.narrowText(s.cmd), s.cmdW = s.wideText(s.cmd);
  files.push_back({own, std::make_shared<std::vector<u8>>(img.file.empty() ? img.mem : img.file), false});

  // Zaman: dosyanın derlenmesinden bir ay sonrası (süreli denemeler dolmuş görünmesin)
  const u64 stamp = img.timestamp > 0x40000000 && img.timestamp < 0x80000000 ? img.timestamp + 30ull * 86400 : 0x6A000000;
  s.now = (stamp + 11'644'473'600ull) * 10'000'000;

  // Süreç bilgisi (PEB) ve yüklü modüller
  ldr_ = E.alloc(x64 ? 0x58 : 0x30);
  for (int i = 0; i < 3; i++) {
    const u64 h = ldr_ + (x64 ? 0x10 : 0xC) + (u64)i * (u64)s.p * 2;
    wptr(h, h), wptr(h + (u64)s.p, h);
  }
  s.set<u32>(ldr_, x64 ? 0x58 : 0x30), s.set<u8>(ldr_ + 4, 1), wptr(peb + (x64 ? 0x18 : 0xC), ldr_);
  auto target = std::make_unique<Module>();
  target->name = lower(shown), target->shown = shown, target->path = own, target->base = img.base, target->size = up(img.mem.size(), 0x1000), target->target = true;
  self_ = target.get();
  auto pages = [&](const Image& f, u64 base) {
    keep(base, std::max<u64>(f.sizeOfHeaders, 0x1000), 2, 0x1000000);
    for (auto& q : f.sections) {
      if (q.rva >= f.mem.size()) continue;
      const u32 prot = q.exec() ? (q.write() ? 0x40 : 0x20) : q.write() ? 4 : 2;
      s.region(base + (q.rva & ~0xFFFu), up(std::min<u64>(q.vsize + (q.rva & 0xFFF), f.mem.size() - q.rva), 0x1000), 0x1000, prot, 0x1000000, base);
    }
  };
  s.region(img.base, target->size, 0x1000, 2, 0x1000000, img.base);
  pages(img, img.base);
  mods_.push_back(std::move(target));
  if (!img.dll) enlist(*self_, false);
  if (img.dll) {  // DLL'i yükleyen süreç
    auto host = std::make_unique<Module>();
    host->name = "rundll32.exe", host->shown = "rundll32.exe", host->path = s.self, host->base = x64 ? 0x7FF6'1A3B'0000 : 0x00A1'0000;
    if (auto f = systemImage("rundll32.exe", x64)) host->mem = f->mem;
    else host->mem.resize(0x10000);
    host->size = up(host->mem.size(), 0x1000);
    while (!s.vacant(host->base, host->size)) host->base += 0x100000;
    keep(host->base, host->size, 0x20, 0x1000000);
    E.addModule(host->base, host->mem);
    wptr(peb + (x64 ? 0x10 : 8), host->base);
    enlist(*host, false);
    mods_.push_back(std::move(host));
  } else {
    wptr(peb + (x64 ? 0x10 : 8), img.base);
  }
  ntdll_ = load("ntdll.dll", true);
  if (auto f = systemImage("ntdll.dll", x64))
    for (auto& [k, v] : f->version)
      if (k == "FileVersion") {
        unsigned a = 0, b = 0, c = 0;
        if (sscanf(v.c_str(), "%u.%u.%u", &a, &b, &c) == 3 && c > 1000) s.build = c;
      }
  // Sistem çağrısı numaraları, ntdll'deki kapılardan: mov r10, rcx / mov eax, N (x86: mov eax, N)
  for (u32 i = 0; i < ntdll_->fns.size(); i++) {
    const Fn& f = ntdll_->fns[i];
    if (!f.name.starts_with("Nt") || f.name.starts_with("Ntdll") || (size_t)f.rva + 8 > ntdll_->mem.size()) continue;
    const u8* c = ntdll_->mem.data() + f.rva;
    u32 n = 0;
    if (x64 && c[0] == 0x4C && c[1] == 0x8B && c[2] == 0xD1 && c[3] == 0xB8) std::memcpy(&n, c + 4, 4), sys_[n] = i;
    if (!x64 && c[0] == 0xB8) std::memcpy(&n, c + 1, 4), sys_[n & 0xFFFF] = i;
  }
  load("kernel32.dll", true), load("kernelbase.dll", true);

  const u64 par = E.alloc(0x500);
  auto str = [&](u64 at, std::wstring_view t) { s.setUnicode(at, s.wideText(t), t.size()); };
  if (x64) {
    wptr(peb + 0x20, par), wptr(peb + 0x30, 0x5A0000), s.set<u32>(peb + 0x118, 10), s.set<u32>(peb + 0x11C, 0), s.set<u16>(peb + 0x120, (u16)s.build), s.set<u32>(peb + 0x124, 2);
    s.set<u32>(peb + 0x2C0, 1), wptr(teb + 0x58, 0);
    str(par + 0x38, s.dir + L"\\"), str(par + 0x60, s.self), str(par + 0x70, s.cmd), wptr(par + 0x80, s.envW);
  } else {
    wptr(peb + 0x10, par), wptr(peb + 0x18, 0x5A0000), s.set<u32>(peb + 0xA4, 10), s.set<u32>(peb + 0xA8, 0), s.set<u16>(peb + 0xAC, (u16)s.build), s.set<u32>(peb + 0xB0, 2);
    s.set<u32>(peb + 0x1D4, 1);
    str(par + 0x24, s.dir + L"\\"), str(par + 0x38, s.self), str(par + 0x40, s.cmd), wptr(par + 0x48, s.envW);
  }
  s.set<u32>(par, 0x500), s.set<u32>(par + 4, 0x500), s.set<u32>(par + 8, 1);
  E.map(0x5A0000, 0x1000), keep(0x5A0000, 0x1000, 4, 0x20000);

  // C kitaplığının değişkenleri
  s.crt = E.alloc(0x100);
  const u64 av = E.alloc(32), wv = E.alloc(32), ev = E.alloc(32);
  wptr(av, s.narrowText(s.self)), wptr(wv, s.wideText(s.self));
  s.set<u32>(s.crt + 32, 1), wptr(s.crt + 40, av), wptr(s.crt + 48, wv), wptr(s.crt + 56, s.cmdA), wptr(s.crt + 64, s.cmdW), wptr(s.crt + 80, ev);

  // Paylaşılan sayfa
  s.set<u32>(kShared + 4, 0x0FA00000), s.set<u16>(kShared + 0x2C, x64 ? 0x8664 : 0x14C), s.set<u16>(kShared + 0x2E, x64 ? 0x8664 : 0x14C);
  s.put(kShared + 0x30, L"C:\\Windows", 260, true);
  s.set<u32>(kShared + 0x260, s.build), s.set<u32>(kShared + 0x264, 1), s.set<u8>(kShared + 0x268, 1), s.set<u16>(kShared + 0x26A, x64 ? 9 : 0), s.set<u32>(kShared + 0x26C, 10);
  for (int i : {2, 3, 6, 7, 8, 10, 12, 13, 14, 17, 23}) s.set<u8>(kShared + 0x274 + (u64)i, 1);
  s.set<u32>(kShared + 0x2E8, 0x3F8000), s.set<u64>(kShared + 0x300, 10'000'000), s.set<u32>(kShared + 0x3C0, 8);
  tick();

  E.onExternal = [this](Emulator&, u64 ip) { return external(ip); };
  E.onSyscall = [this](Emulator&, u32 n) { return syscall(n); };
  E.onFault = [this](Emulator&, Emulator::Stop st, u64 at) { return fault(st, at); };
}
FakeWindows::~FakeWindows() {
  E.onExternal = {}, E.onSyscall = {}, E.onFault = {};
}

u64 FakeWindows::nano() const { return E.count + (u64)E.clock / 3; }

void FakeWindows::tick() {
  Impl& s = *impl_;
  const u64 t = nano() / 100, up1 = 0x1D8F'2A10'00 + t, now = s.now + t, ticks = up1 / 156250;
  auto triple = [&](u64 at, u64 v) { s.set<u32>(at + 8, (u32)(v >> 32)), s.set<u64>(at, v); };
  triple(kShared + 8, up1), triple(kShared + 0x14, now), triple(kShared + 0x320, ticks), s.set<u32>(kShared, (u32)ticks);
}

// Modülü PEB'deki üç listeye ekler
void FakeWindows::enlist(Module& m, bool) {
  Impl& s = *impl_;
  const u64 n = E.alloc(x64 ? 0x138 : 0xA8), p = (u64)s.p;
  auto link = [&](u64 head, u64 node) {
    const u64 back = s.ptr(head + p);
    s.setPtr(node, head), s.setPtr(node + p, back), s.setPtr(back, node), s.setPtr(head + p, node);
  };
  const u64 heads = ldr_ + (x64 ? 0x10 : 0xC);
  link(heads, n), link(heads + p * 2, n + p * 2);
  if (!m.target || I.dll) link(heads + p * 4, n + p * 4);
  else s.setPtr(n + p * 4, n + p * 4), s.setPtr(n + p * 5, n + p * 4);
  u32 entry = 0;
  std::span<const u8> mem = m.target ? std::span<const u8>(I.mem) : std::span<const u8>(m.mem);
  if (u32 nt = 0; mem.size() > 0x40) {
    std::memcpy(&nt, mem.data() + 0x3C, 4);
    if ((size_t)nt + 44 < mem.size()) std::memcpy(&entry, mem.data() + nt + 40, 4);
  }
  const u64 path = s.wideText(m.path);
  const size_t cut = m.path.find_last_of(L'\\') + 1;
  s.setPtr(n + p * 6, m.base), s.setPtr(n + p * 7, entry ? m.base + entry : 0), s.set<u32>(n + p * 8, (u32)m.size);
  s.setUnicode(n + p * 9, path, m.path.size()), s.setUnicode(n + p * 11, path + cut * 2, m.path.size() - cut);
  const u64 f = n + p * 13;
  s.set<u32>(f, m.target && !I.dll ? 0x22CC : 0xA2CC), s.set<u16>(f + 4, 0xFFFF), s.setPtr(f + 8, f + 8), s.setPtr(f + 8 + p, f + 8);
}

FakeWindows::Module* FakeWindows::find(std::string name) {
  name = dllName(std::move(name));
  if (const std::string h = apiSetHost(name); !h.empty()) name = h;
  for (auto& m : mods_)
    if (m->name == name) return m.get();
  return nullptr;
}
FakeWindows::Module* FakeWindows::at(u64 va) {
  for (auto& m : mods_)
    if (va >= m->base && va - m->base < m->size) return m.get();
  return nullptr;
}

FakeWindows::Module* FakeWindows::load(std::string name, bool make) {
  Impl& s = *impl_;
  const std::string asked = name;
  name = dllName(std::move(name));
  if (name.empty()) return nullptr;
  if (Module* m = find(name)) return m;
  if (const std::string h = apiSetHost(name); !h.empty()) name = h;
  auto file = systemImage(name, x64);
  if (file && (!file->dll || file->mem.size() > 0x08000000)) file = nullptr;
  if (!file && !make) return nullptr;
  auto m = std::make_unique<Module>();
  m->name = name, m->path = L"C:\\Windows\\System32\\" + toWide(name);
  const size_t k = asked.find_last_of("\\/");
  m->shown = lower(asked.substr(k == asked.npos ? 0 : k + 1)) == name ? asked.substr(k == asked.npos ? 0 : k + 1) : name;
  if (name == "kernel32.dll" || name == "user32.dll" || name == "advapi32.dll") {
    std::wstring q = toWide(name);
    for (size_t i = 0; i < q.size(); i++) q[i] = (wchar_t)toupper(q[i]);
    m->path = L"C:\\Windows\\System32\\" + q;
  }
  m->made = !file;
  if (file) m->mem = file->mem, buildExports(*m, *file);
  else {  // boş ama başlığı düzgün bir DLL
    m->mem.resize(0x2000 + kMadeSlots * kSlot);
    buildExports(*m, I);
  }
  m->size = up(m->mem.size(), 0x1000);
  u64 b = (nextBase_ - m->size) & ~0xFFFFull;
  while (!s.vacant(b, m->size)) {
    b -= 0x100000;
    if (b < 0x10000000 || b > nextBase_) return nullptr;
  }
  nextBase_ = b - (x64 ? 0x230000 : 0x10000);
  m->base = b;
  if (file) {
    const u64 delta = b - file->base;
    for (u32 r : file->relocs) {
      if ((size_t)r + (size_t)s.p > m->mem.size()) continue;
      u64 v = 0;
      std::memcpy(&v, &m->mem[r], (size_t)s.p), v += delta, std::memcpy(&m->mem[r], &v, (size_t)s.p);
    }
  }
  // Başlıkta yüklendiği adres yazılı olur
  u32 nt = 0;
  std::memcpy(&nt, &m->mem[0x3C], 4);
  std::memcpy(&m->mem[nt + (x64 ? 0x30 : 0x34)], &b, (size_t)s.p);
  s.region(b, m->size, 0x1000, 2, 0x1000000, b);
  if (file)
    for (auto& q : file->sections)
      if (q.rva < m->size) s.region(b + (q.rva & ~0xFFFu), up(std::min<u64>(std::max(1u, q.vsize), m->size - q.rva), 0x1000), 0x1000, q.exec() ? 0x20 : q.write() ? 4 : 2, 0x1000000, b);
  E.addModule(b, m->mem);
  enlist(*m, true);
  mods_.push_back(std::move(m));
  return mods_.back().get();
}

// Her dışa aktarmaya kendine ait bir adres verir: iki ad aynı fonksiyonu gösterse de (memcpy / memmove) ya da başka
// bir DLL'e yönlendirilse de programın tablosuna hangi adı yazdığı sonradan kesin olarak bilinir.
// ntdll olduğu gibi kalır: koruyucular onun içinden sistem çağrısı numaralarını okur.
void FakeWindows::buildExports(Module& m, const Image& f) {
  auto put = [&](size_t at, u32 v) { std::memcpy(&m.mem[at], &v, 4); };
  auto add = [&](std::string name, u32 ordinal, u32 rva) {
    const u32 i = (u32)m.fns.size();
    if (!name.empty()) m.byName.emplace(name, i);
    if (ordinal) m.byOrdinal.emplace(ordinal, i);
    m.byRva.emplace(rva, i);
    m.fns.push_back({name.empty() ? std::format("#{}", ordinal) : std::move(name), ordinal, rva});
  };
  const u8 still[] = {0x48, 0x8B, 0xFF};  // mov rdi, rdi: kopyalanıp başka yerde yürütülse de bir şey değiştirmez
  auto fill = [&](size_t from, size_t to) {
    const size_t z = x64 ? 3 : 2;
    for (size_t i = from; i < to; i++) m.mem[i] = still[(i - from) % kSlot % z + (x64 ? 0 : 1)];
  };
  if (m.made) {
    auto& h = m.mem;
    h[0] = 'M', h[1] = 'Z', put(0x3C, 0x80), h[0x80] = 'P', h[0x81] = 'E';
    const u32 opt = x64 ? 0xF0 : 0xE0;
    put(0x84, (x64 ? 0x8664u : 0x14Cu) | 1u << 16), put(0x94, opt | 0x2022u << 16);
    put(0x98, x64 ? 0x20B : 0x10B), put(0x98 + 32, 0x1000), put(0x98 + 36, 0x200), put(0x98 + 56, (u32)h.size()), put(0x98 + 60, 0x1000), put(0x98 + (x64 ? 108 : 92), 16);
    const size_t sec = 0x98 + opt;
    std::memcpy(&h[sec], ".text", 5), put(sec + 8, (u32)h.size() - 0x1000), put(sec + 12, 0x1000), put(sec + 16, (u32)h.size() - 0x1000), put(sec + 20, 0x1000), put(sec + 36, 0x60000020);
    fill(0x2000, h.size());
    return;
  }
  if (m.name == "ntdll.dll") {
    for (auto& e : f.exports) add(e.name, e.ordinal, (u32)(e.va - f.base));
    return;
  }
  u32 lo = 0xFFFFFFFF, hi = 0;
  size_t chars = 0, named = 0;
  for (auto& e : f.exports) lo = std::min(lo, e.ordinal), hi = std::max(hi, e.ordinal), chars += e.name.size() + 1, named += !e.name.empty();
  if (f.exports.empty() || hi - lo > 0xFFFF) return;
  const u32 plain = hi - lo + 1, count = plain + (u32)named;  // ikinci adlar tablonun sonuna eklenir
  const u32 slots = (u32)up(m.mem.size(), 0x1000);
  const u32 dir = slots + (u32)up((f.exports.size() + kSpare) * kSlot, 0x1000);
  const u32 funcs = dir + 40, names = funcs + count * 4, ords = names + (u32)named * 4, text = (ords + (u32)named * 2 + 3) & ~3u;
  m.mem.resize((size_t)up(text + chars + m.name.size() + 1, 0x1000));
  fill(slots, slots + (f.exports.size() + kSpare) * kSlot);
  std::vector<std::pair<std::string, u32>> list;  // ad, tablodaki sıra
  std::vector<bool> used(count);
  u32 next = plain, at = slots;
  for (auto& e : f.exports) {
    u32 rva = (u32)(e.va - f.base), k = e.ordinal - lo;
    if (!f.isCode(e.va) && e.forwarder.empty()) {}  // değişken: yeri değişmez
    else rva = at, at += kSlot;
    if (used[k]) k = next++;
    used[k] = true, put(funcs + (size_t)k * 4, rva);
    if (!e.name.empty()) list.push_back({e.name, k});
    add(e.name, k < plain ? e.ordinal : 0, rva);
  }
  std::sort(list.begin(), list.end());
  u32 t = text;
  for (size_t i = 0; i < list.size(); i++) {
    put(names + i * 4, t), std::memcpy(&m.mem[t], list[i].first.c_str(), list[i].first.size() + 1), t += (u32)list[i].first.size() + 1;
    const u16 o = (u16)list[i].second;
    std::memcpy(&m.mem[ords + i * 2], &o, 2);
  }
  std::memcpy(&m.mem[t], m.name.c_str(), m.name.size() + 1);
  put(dir + 12, t), put(dir + 16, lo), put(dir + 20, next), put(dir + 24, (u32)list.size()), put(dir + 28, funcs), put(dir + 32, names), put(dir + 36, ords);
  u32 nt = 0;
  std::memcpy(&nt, &m.mem[0x3C], 4);
  put(nt + 24 + (x64 ? 112 : 96), dir), put(nt + 24 + (x64 ? 116 : 100), t + (u32)m.name.size() + 1 - dir), put(nt + 24 + 56, (u32)m.mem.size());
  for (u32 i = 0; i < kSpare; i++) m.byRva.emplace(at + i * kSlot, 0xFFFFFFFF);  // sonradan istenecekler için boş yuvalar
}

u64 FakeWindows::proc(Module& m, const std::string& name, bool make) {
  if (auto it = m.byName.find(name); it != m.byName.end()) return m.base + m.fns[it->second].rva;
  if (m.target) {
    for (auto& e : I.exports)
      if (e.name == name) return e.va;
    return 0;
  }
  if (!make || name.empty()) return 0;
  u32 rva = 0;
  if (m.made) {
    if (m.fns.size() >= kMadeSlots) return 0;
    rva = 0x2000 + (u32)m.fns.size() * kSlot;
  } else {
    for (auto& [r, i] : m.byRva)
      if (i == 0xFFFFFFFF && (!rva || r < rva)) rva = r;
    if (!rva) return 0;
  }
  const u32 i = (u32)m.fns.size();
  m.byRva[rva] = i, m.byName[name] = i, m.fns.push_back({name, 0, rva});
  return m.base + rva;
}
u64 FakeWindows::proc(Module& m, u32 ordinal) {
  if (m.target) {
    for (auto& e : I.exports)
      if (e.ordinal == ordinal) return e.va;
    return 0;
  }
  if (auto it = m.byOrdinal.find(ordinal); it != m.byOrdinal.end()) return m.base + m.fns[it->second].rva;
  if (!m.made) return 0;
  const u64 r = proc(m, std::format("#{}", ordinal), true);
  if (r) m.byOrdinal[ordinal] = (u32)m.fns.size() - 1, m.fns.back().ordinal = ordinal;
  return r;
}

const FakeWindows::Fn* FakeWindows::fnAt(u64 va, Module** mod) {
  Module* m = at(va);
  if (!m || m->target) return nullptr;
  if (mod) *mod = m;
  const u32 rva = (u32)(va - m->base);
  auto it = m->byRva.find(rva);
  // Yuvanın ortasına atlanmışsa ilk komutları kopyalayıp kendisi yürütmüştür
  if (it == m->byRva.end() && m != ntdll_) it = m->byRva.find(rva & ~(kSlot - 1));
  if (it == m->byRva.end() && m == ntdll_)
    for (u32 k = 1; k < 24 && it == m->byRva.end(); k++)
      if (auto q = m->byRva.find(rva - k); q != m->byRva.end() && m->fns[q->second].name.starts_with("Nt")) it = q;
  if (it == m->byRva.end() || it->second >= m->fns.size()) return nullptr;
  const Fn& f = m->fns[it->second];
  if (f.name.starts_with("Zw"))  // Nt ve Zw adları ntdll'de aynı adresi paylaşır
    if (auto q = m->byName.find("Nt" + f.name.substr(2)); q != m->byName.end()) return &m->fns[q->second];
  return &f;
}

void FakeWindows::bind() {
  Impl& s = *impl_;
  for (auto& i : I.imports) {
    if (i.delay) {  // gecikmeli: hücrenin dosyadaki değeri (yükleyici koda gider) kalır
      if (const u8* q = I.at(i.iat, (size_t)s.p)) E.write(i.iat, q, (size_t)s.p);
      continue;
    }
    Module* m = load(i.dll, true);
    if (!m) continue;
    u64 a = 0;
    if (i.byOrdinal) a = proc(*m, i.ordinal);
    if (!a && !i.name.empty() && i.name[0] != '#') a = proc(*m, i.name);
    if (!a) a = proc(*m, i.name.empty() ? std::format("#{}", i.ordinal) : i.name);
    s.setPtr(i.iat, a);
  }
  if (I.dll) enlist(*self_, true);
  if (auto [rva, size] = directory(I.mem, 9); rva && size && I.contains(I.base + rva, 40)) {  // iş parçacığına özel veri
    const u64 at = I.base + rva, p = (u64)s.p, from = s.ptr(at), to = s.ptr(at + p), index = s.ptr(at + p * 2), zero = E.get<u32>(at + p * 4);
    if (to >= from && to - from + zero < 0x1000000) {
      const u64 block = E.alloc((size_t)(to - from + zero + 16)), array = E.alloc(64 * 8);
      if (to > from) s.copy(block, from, to - from);
      s.setPtr(array, block), s.setPtr(E.teb() + (x64 ? 0x58 : 0x2C), array), s.set<u32>(index, 0);
    }
  }
  E.clearWritten();
}

// ---------------------------------------------------------------- çağrılar

static std::string plainText(Emulator& e, u64 at) {  // yazdırılabilir bir metin gösteriyorsa kendisi
  if (at < 0x10000) return {};
  std::string a = e.readString(at, 260);
  std::wstring w = e.readWide(at, 260);
  auto good = [](auto& s) { return s.size() >= 3 && std::all_of(s.begin(), s.end(), [](auto c) { return (u32)c >= 0x20 && (u32)c < 0x7F; }); };
  if (good(w)) return toUtf8(w);
  return good(a) ? a : std::string();
}

bool FakeWindows::external(u64 ip) {
  Impl& s = *impl_;
  Module* m = nullptr;
  const Fn* f = fnAt(ip, &m);
  if (!f) {
    if (m) trouble = std::format("{} içinde dışa verilmeyen bir adrese atlandı ({}+{:X})", m->shown, m->name, ip - m->base);
    return false;
  }
  u64 a[12]{};
  bool wide = false;
  const Api* api = apiOf(f->name, wide);
  const ApiProto* proto = api ? nullptr : findApi(f->name);
  int n = api ? std::abs(api->args) : 0, pops = n;
  if (proto) {
    pops = 0;
    for (auto& q : proto->params) pops += x64 ? 1 : std::max(1, (q.size(false) + 3) / 4);
    n = std::min(pops, 12);
  }
  for (int i = 0; i < std::max(n, 4); i++) a[i] = E.arg(i);
  const u64 from = s.ptr(E.reg[RSP]);
  total++;
  if (onCall && !onCall(*m, *f, from)) return false;
  size_t slot = calls.size();
  if (slot < kMaxCalls) {
    Call c{m->shown, f->name, {}, from, 0, E.count, api != nullptr};
    for (int i = 0; i < std::min(std::max(n, 1), 4); i++) {
      const std::string t = plainText(E, a[i]);
      if (i) c.text += ", ";
      c.text += t.empty() ? std::format("{:X}", a[i] & maskOf(s.p)) : "\"" + t + "\"";
    }
    calls.push_back(std::move(c));
  }
  if (!api && !proto && !x64) {
    trouble = std::format("{} taklit edilmiyor ve argüman sayısı bilinmiyor", f->name);
    return false;
  }
  u64 r = 0;
  if (api) {
    const auto keep = std::tuple(s.fn, s.mod, s.wide, s.from);
    const Fn named = *f;  // geri çağrılar yeni fonksiyon ekleyebilir
    s.fn = &named, s.mod = m, s.wide = wide, s.from = from, s.jumped = false;
    r = api->fn(s, a);
    std::tie(s.fn, s.mod, s.wide, s.from) = keep;
    if (slot < calls.size()) calls[slot].result = r;
    if (s.jumped) return s.jumped = false, true;
  } else if (f->name.starts_with("Nt") || f->name.starts_with("Zw")) {
    r = kNotImplemented;
  } else if (proto) {
    const std::string& c = proto->ret.code;
    const bool next = f->name.ends_with("Next") || f->name.ends_with("NextA") || f->name.ends_with("NextW");
    if (next && c == "b4") s.error(18), r = 0;  // sayım bitti: yalancı TRUE sonsuz döngü kurar
    else r = c == "b4" ? 1 : c == "h" ? 0x1234 : 0;
    if (slot < calls.size()) calls[slot].result = r;
  }
  const bool caller = x64 || (api && api->args < 0) || (proto && proto->conv != 's');
  if (!x64 && r >> 32) E.reg[RDX] = r >> 32;
  E.ret(r & maskOf(s.p), caller ? 0 : pops);
  return true;
}

bool FakeWindows::syscall(u32 number) {
  Impl& s = *impl_;
  auto it = sys_.find(x64 ? number : number & 0xFFFF);
  if (it == sys_.end()) {
    trouble = std::format("bilinmeyen sistem çağrısı {:X}", number);
    return false;
  }
  const Fn f = ntdll_->fns[it->second];
  u64 a[12]{};
  if (x64) {
    a[0] = E.reg[R10], a[1] = E.reg[RDX], a[2] = E.reg[R8], a[3] = E.reg[R9];
    for (int i = 4; i < 12; i++) a[i] = E.arg(i);
  } else {
    for (int i = 0; i < 12; i++) a[i] = E.get<u32>(E.reg[RDX] + 4ull * (u64)i);
  }
  total++;
  if (onCall && !onCall(*ntdll_, f, E.ip)) return false;
  bool wide = false;
  const Api* api = apiOf(f.name, wide);
  if (calls.size() < kMaxCalls) {
    std::string t = std::format("syscall {:X}: {:X}, {:X}, {:X}, {:X}", number, a[0], a[1], a[2], a[3]);
    if (f.name == "NtOpenFile" || f.name == "NtCreateFile" || f.name.starts_with("NtOpenSection") || f.name.starts_with("NtOpenKey"))
      if (const auto n = s.unicode(s.ptr(a[2] + (u64)s.p * 2)); !n.empty()) t += ", \"" + toUtf8(n) + "\"";
    calls.push_back({"ntdll.dll", f.name, std::move(t), E.ip, 0, E.count, api != nullptr});
  }
  const size_t slot = calls.size() - 1;
  u64 r = kNotImplemented;
  if (api) {
    s.fn = &f, s.mod = ntdll_, s.wide = false, s.from = E.ip, s.jumped = false;
    r = api->fn(s, a), s.fn = nullptr;
  }
  if (slot < calls.size()) calls[slot].result = r;
  if (s.jumped) return s.jumped = false, true;
  E.reg[RAX] = (u32)r;
  if (x64) E.reg[RCX] = E.ip, E.reg[R11] = E.flags();
  return true;
}

// ---------------------------------------------------------------- istisnalar

void FakeWindows::Impl::saveContext(u64 at, const Emulator::Cpu& c) const {
  std::vector<u8> z(x64 ? 1232 : 716);
  auto put = [&](size_t o, u64 v, size_t n) { std::memcpy(&z[o], &v, n); };
  const u64 fl = e.flags();
  if (x64) {
    put(0x30, 0x10001F, 4), put(0x34, c.mxcsr, 4), put(0x38, 0x33, 2), put(0x3A, 0x2B, 2), put(0x3C, 0x2B, 2), put(0x3E, 0x53, 2), put(0x40, 0x2B, 2), put(0x42, 0x2B, 2), put(0x44, fl, 4);
    for (size_t i = 0; i < 16; i++) put(0x78 + i * 8, c.reg[i], 8);
    put(0xF8, c.ip, 8), put(0x100, c.fcw, 2), put(0x118, c.mxcsr, 4);
    for (size_t i = 0; i < 16; i++) std::memcpy(&z[0x1A0 + i * 16], c.xmm[i].b, 16);
  } else {
    static const u8 order[] = {RDI, RSI, RBX, RDX, RCX, RAX, RBP};
    put(0, 0x1003F, 4), put(0x1C, c.fcw, 2), put(0x8C, 0x2B, 4), put(0x90, 0x53, 4), put(0x94, 0x2B, 4), put(0x98, 0x2B, 4);
    for (size_t i = 0; i < 7; i++) put(0x9C + i * 4, c.reg[order[i]], 4);
    put(0xB8, c.ip, 4), put(0xBC, 0x23, 4), put(0xC0, fl, 4), put(0xC4, c.reg[RSP], 4), put(0xC8, 0x2B, 4);
    put(0xCC, c.fcw, 2), put(0xE4, c.mxcsr, 4);
    for (size_t i = 0; i < 8; i++) std::memcpy(&z[0xCC + 160 + i * 16], c.xmm[i].b, 16);
  }
  e.write(at, z.data(), z.size());
}
Emulator::Cpu FakeWindows::Impl::readContext(u64 at, u64& fl) const {
  Emulator::Cpu c = e.saveCpu();
  if (x64) {
    for (size_t i = 0; i < 16; i++) c.reg[i] = e.get<u64>(at + 0x78 + i * 8);
    c.ip = e.get<u64>(at + 0xF8), fl = e.get<u32>(at + 0x44), c.mxcsr = e.get<u32>(at + 0x34);
    for (size_t i = 0; i < 16; i++) e.read(at + 0x1A0 + i * 16, c.xmm[i].b, 16);
  } else {
    static const u8 order[] = {RDI, RSI, RBX, RDX, RCX, RAX, RBP};
    for (size_t i = 0; i < 7; i++) c.reg[order[i]] = e.get<u32>(at + 0x9C + i * 4);
    c.reg[RSP] = e.get<u32>(at + 0xC4), c.ip = e.get<u32>(at + 0xB8), fl = e.get<u32>(at + 0xC0);
    for (size_t i = 0; i < 8; i++) e.read(at + 0xCC + 160 + i * 16, c.xmm[i].b, 16);
  }
  return c;
}
void FakeWindows::Impl::loadContext(u64 at) const {
  u64 fl = 0;
  const Emulator::Cpu c = readContext(at, fl);
  e.loadCpu(c), e.setFlags(fl), e.trap(fl >> 8 & 1);
}

bool FakeWindows::fault(Emulator::Stop st, u64 at) {
  Impl& s = *impl_;
  u64 info[2]{};
  size_t n = 0;
  u32 code = 0xC000001D;
  switch (st) {
    case Emulator::Stop::BadMemory:
      code = E.faultGuard ? kGuard : kAccess, n = 2;
      info[0] = E.faultWrite ? 1 : E.fault == at && !E.mapped(at) ? 8 : 0, info[1] = E.fault;
      break;
    case Emulator::Stop::Divide: code = 0xC0000094; break;
    case Emulator::Stop::Halt:
      if (E.why == "int3") code = kBreakpoint, n = 1;
      else if (E.why == "single-step") code = kSingleStep;
      else if (E.why == "int1") code = kSingleStep, E.ip = at + 1;
      else if (E.why == "hlt") code = 0xC0000096;
      else if (E.why.starts_with("int")) {
        if (E.get<u8>(at + 1) == 0x2D) code = kBreakpoint, E.ip = at + 2, n = 1;
        else code = kAccess, n = 2, info[1] = ~0ull;
      }
      break;
    default: break;
  }
  (void)s;
  return raise(code, at, {info, n});
}

bool FakeWindows::raise(u32 code, u64 at, std::span<const u64> info) {
  Impl& s = *impl_;
  if (s.depth >= 200) return trouble = "istisna işleyicileri iç içe girdi", false;
  const Emulator::Cpu before = E.saveCpu();
  const u64 p = (u64)s.p, ctx = (E.reg[RSP] - 0x800) & ~0x3Full, rec = ctx - 0x100, ptrs = rec - 0x40;
  const u64 ctx2 = (ptrs - 0x500) & ~0x3Full, dc = ctx2 - 0x80;  // x64: geri sarılmış bağlam ve DISPATCHER_CONTEXT
  if (!E.mapped(dc - 0x400, ctx + 0x500 - (dc - 0x400))) return false;
  s.saveContext(ctx, before);
  u8 z[0x140]{};
  E.write(ptrs, z, sizeof z);
  s.set<u32>(rec, code), s.setPtr(rec + 8 + p, at), s.set<u32>(rec + 8 + p * 2, (u32)info.size());
  for (size_t i = 0; i < info.size(); i++) s.setPtr(rec + 8 + p * 3 + i * p, info[i]);
  s.setPtr(ptrs, rec), s.setPtr(ptrs + p, ctx);
  s.depth++;
  struct Leave {
    int& d;
    ~Leave() { d--; }
  } leave{s.depth};
  E.reg[RSP] = dc - 0x40;
  u64 r = 0;
  if (calls.size() < kMaxCalls) calls.push_back({"", "istisna", std::format("{:08X}{}", code, info.size() > 1 ? std::format(", adres {:X}", info[1]) : ""), at, 0, E.count, true});
  const auto handlers = s.veh;
  for (auto& [h, f] : handlers) {
    if (!s.invoke(f, {ptrs}, r)) return false;
    if ((i32)r == -1) return s.loadContext(ctx), true;
  }
  if (x64) {  // .pdata ile çerçeve çerçeve
    if (const int h = s.frames(rec, ctx, ctx2, dc)) return h > 0;
  } else {  // fs:[0] zinciri
    u64 frame = E.get<u32>(E.teb());
    for (int i = 0; i < 256 && frame && frame != 0xFFFFFFFF; i++) {
      const u64 next = E.get<u32>(frame), f = E.get<u32>(frame + 4);
      if (!E.mapped(frame, 8) || !E.mapped(f)) break;
      if (!s.invoke(f, {rec, frame, ctx, ptrs + 0x10}, r)) return false;
      if ((u32)r == 0) return s.loadContext(ctx), true;
      frame = next;
    }
  }
  if (s.unhandled) {
    if (!s.invoke(s.unhandled, {ptrs}, r)) return false;
    if ((i32)r == -1) return s.loadContext(ctx), true;
  }
  E.loadCpu(before);
  if (trouble.empty()) trouble = std::format("karşılanmayan istisna {:08X} ({:X})", code, at);
  return false;
}

// ---------------------------------------------------------------- x64 çerçeve tabanlı istisnalar

bool FakeWindows::Impl::function(u64 ip, u64& base, seh64::Function& f) {
  const Module* m = w.at(ip);
  if (!m) return false;  // modül dışı (ayrılmış bellek): yaprak işlev sayılır
  base = m->base;
  u32 rva = 0, size = 0;
  if (!seh64::directory(e, base, rva, size) && m->target) std::tie(rva, size) = w.I.directory(3);  // başlık silinmiş olabilir
  return seh64::lookup(e, base, rva, size, ip, f);
}

// Bir çerçeve geri sarar; işlev kaydı yoksa yaprak işlevdir (dönüş adresi yığının tepesinde). false: yığın okunamıyor
bool FakeWindows::Impl::frame(Emulator::Cpu& c, u32 type, u64& base, seh64::Function& f, seh64::Unwound& u) {
  u = {}, f = {}, base = 0;
  if (function(c.ip, base, f)) return seh64::unwind(e, base, f, c, type, u);
  if ((c.reg[RSP] & 7) || !e.mapped(c.reg[RSP], 8)) return false;
  u.frame = c.reg[RSP];
  c.ip = e.get<u64>(c.reg[RSP]), c.reg[RSP] += 8;
  return true;
}

void FakeWindows::Impl::dispatcherContext(u64 dc, u64 pc, u64 base, const seh64::Function& f, const seh64::Unwound& u, u64 target, u64 ctx) {
  u8 z[0x50]{};
  e.write(dc, z, sizeof z);
  set<u64>(dc, pc), set<u64>(dc + 0x08, base), set<u64>(dc + 0x10, f.at), set<u64>(dc + 0x18, u.frame);
  set<u64>(dc + 0x20, target), set<u64>(dc + 0x28, ctx), set<u64>(dc + 0x30, u.handler), set<u64>(dc + 0x38, u.data);
}

// RtlDispatchException'ın çerçeve bölümü. 1: işlendi (bağlam yüklendi), 0: işleyen yok, -1: yürütme durdu
int FakeWindows::Impl::frames(u64 rec, u64 ctx, u64 ctx2, u64 dc) {
  u64 fl = 0;
  Emulator::Cpu c = readContext(ctx, fl);
  dispatching.push_back({rec, ctx});
  const size_t level = dispatching.size() - 1;
  struct Pop {
    std::vector<Dispatch>& v;
    ~Pop() { v.pop_back(); }
  } pop{dispatching};
  for (int n = 0; n < 1024; n++) {
    if (c.ip == kLastRet || !c.ip) return 0;  // iç içe çağrının sınırı: ötesi bu dağıtımın değil
    const u64 pc = c.ip, sp = c.reg[RSP];
    u64 base = 0;
    seh64::Function f;
    seh64::Unwound u;
    if (!frame(c, seh64::kEHandler, base, f, u)) return 0;
    if (u.handler) {
      if ((u.frame & 7) || !e.mapped(u.frame, 8)) return 0;
      saveContext(ctx2, c);
      dispatcherContext(dc, pc, base, f, u, 0, ctx2);
      u64 r = 0;
      if (!invoke(u.handler, {rec, u.frame, ctx, dc}, r)) {
        if (!unwound) return -1;
        if (unwound->level != level) return e.interrupt(), -1;  // daha dıştaki dağıtıma
        e.loadCpu(unwound->cpu), e.setFlags(unwound->flags), e.trap(false);
        unwound.reset();
        return 1;
      }
      switch ((u32)r) {
        case 0:  // ExceptionContinueExecution
          if (e.get<u32>(rec + 4) & 1) return w.trouble = std::format("sürdürülemez istisna {:08X} sürdürülmek istendi", e.get<u32>(rec)), -1;
          loadContext(ctx);
          return 1;
        case 1: break;  // ExceptionContinueSearch
        case 2: break;  // ExceptionNestedException: aramaya devam
        default: return w.trouble = std::format("istisna işleyicisi {:X} geçersiz sonuç döndürdü: {:X}", u.handler, r), -1;
      }
    }
    if (c.reg[RSP] <= sp) return 0;  // yığın ilerlemiyor: zincir bozuk
  }
  return 0;
}

// RtlUnwindEx: c'den target çerçevesine dek geri sarar, aradaki sonlandırma işleyicilerini çağırır ve targetIp'den sürdürür.
// level: c'nin ait olduğu dağıtım; SIZE_MAX ise c programın şu anki bağlamıdır ve sonuç doğrudan yüklenir.
bool FakeWindows::Impl::unwindTo(u64 target, u64 targetIp, u64 rec, u64 retval, Emulator::Cpu c, u64 fl, size_t level) {
  if (!target) return w.trouble = "hedefsiz (çıkış) geri sarma desteklenmiyor", false;
  const u64 sp0 = e.reg[RSP], area = (sp0 - 0x1000) & ~0x3Full, ctx2 = area, dc = area - 0x80, own = area + 0x500;
  if (!e.mapped(dc - 0x100, 0x1100)) return w.trouble = "geri sarma için yığın yok", false;
  if (!rec) {
    u8 z[0x98]{};
    e.write(own, z, sizeof z);
    set<u32>(own, 0xC0000027), set<u64>(own + 0x10, targetIp), rec = own;  // STATUS_UNWIND
  }
  set<u32>(rec + 4, (e.get<u32>(rec + 4) | 2) & ~0x20u);  // EXCEPTION_UNWINDING
  for (int n = 0; n < 1024; n++) {
    if (c.ip == kLastRet) {  // geri çağrının sınırı: zincir dağıtılan istisnanın bağlamından sürer
      if (level != SIZE_MAX || dispatching.empty()) return w.trouble = std::format("geri sarmada hedef çerçeve {:X} bulunamadı", target), false;
      level = dispatching.size() - 1;
      c = readContext(dispatching.back().ctx, fl);
      continue;
    }
    const Emulator::Cpu prev = c;
    const u64 pc = c.ip;
    u64 base = 0;
    seh64::Function f;
    seh64::Unwound u;
    if (!frame(c, seh64::kUHandler, base, f, u)) return w.trouble = std::format("geri sarmada yığın okunamadı ({:X})", pc), false;
    const bool last = u.frame == target;
    if (last) set<u32>(rec + 4, e.get<u32>(rec + 4) | 0x20);  // EXCEPTION_TARGET_UNWIND
    if (u.handler) {
      saveContext(ctx2, prev);
      dispatcherContext(dc, pc, base, f, u, targetIp, ctx2);
      e.reg[RSP] = dc - 0x40;
      u64 r = 0;
      const bool ok = invoke(u.handler, {rec, u.frame, ctx2, dc}, r);
      e.reg[RSP] = sp0;
      if (!ok) return false;
    }
    if (last) {
      c = prev, c.ip = targetIp, c.reg[RAX] = retval;
      if (level == SIZE_MAX) return e.loadCpu(c), e.setFlags(fl), e.trap(false), true;
      unwound = Unwound{c, fl, level};
      e.interrupt();
      return true;
    }
    if (u.frame > target || c.reg[RSP] <= prev.reg[RSP]) return w.trouble = std::format("geri sarmada hedef çerçeve {:X} aşıldı ({:X})", target, u.frame), false;
  }
  return w.trouble = "geri sarma çok derin", false;
}

// __C_specific_handler: MSVC'nin __try / __except / __finally kapsam tablosu
u64 FakeWindows::Impl::specificHandler(u64 rec, u64 frame, u64 ctx, u64 dc) {
  const u32 flags = e.get<u32>(rec + 4);
  const u64 base = e.get<u64>(dc + 8), pc = e.get<u64>(dc) - base, data = e.get<u64>(dc + 0x38);
  const u32 count = e.get<u32>(data);
  if (count > 0x10000) return 1;
  struct Scope {
    u32 begin, end, handler, target;
  };
  auto scope = [&](u32 i) {
    Scope r{};
    e.read(data + 4 + i * 16ull, &r, sizeof r);
    return r;
  };
  const u64 sp0 = e.reg[RSP], area = (sp0 - 0x200) & ~0xFull;
  if (!(flags & 0x66)) {  // dağıtım: uygun __except filtresini ara
    for (u32 i = e.get<u32>(dc + 0x48); i < count; i++) {
      const Scope sc = scope(i);
      if (pc < sc.begin || pc >= sc.end || !sc.target) continue;
      i64 v = 1;
      if (sc.handler != 1) {  // EXCEPTION_EXECUTE_HANDLER sabiti değilse filtre işlevi
        set<u64>(area, rec), set<u64>(area + 8, ctx);  // EXCEPTION_POINTERS
        e.reg[RSP] = area - 0x40;
        u64 r = 0;
        const bool ok = invoke(base + sc.handler, {area, frame}, r);
        e.reg[RSP] = sp0;
        if (!ok) return jumped = true, 0;
        v = (i32)r;
      }
      if (v < 0) return 0;  // EXCEPTION_CONTINUE_EXECUTION
      if (v > 0) {
        if (dispatching.empty()) return w.trouble = "__C_specific_handler istisna dağıtımı dışında çağrıldı", e.interrupt(), jumped = true, 0;
        u64 fl = 0;
        const Emulator::Cpu c = readContext(dispatching.back().ctx, fl);
        if (!unwindTo(frame, base + sc.target, rec, e.get<u32>(rec), c, fl, dispatching.size() - 1)) e.interrupt();
        return jumped = true, 0;
      }
    }
    return 1;
  }
  const u64 targetPc = e.get<u64>(dc + 0x20) - base;  // geri sarma: __finally bloklarını çalıştır
  for (u32 i = e.get<u32>(dc + 0x48); i < count; i++) {
    const Scope sc = scope(i);
    if (pc < sc.begin || pc >= sc.end) continue;
    if (flags & 0x20) {
      u32 t = 0;
      for (; t < count; t++) {
        const Scope o = scope(t);
        if (targetPc >= o.begin && targetPc < o.end && o.target == sc.target && o.handler == sc.handler) break;
      }
      if (t != count) break;
    }
    if (sc.target) {
      if (targetPc == sc.target && (flags & 0x20)) break;
    } else {
      set<u32>(dc + 0x48, i + 1);
      e.reg[RSP] = area - 0x40;
      u64 r = 0;
      const bool ok = invoke(base + sc.handler, {1, frame}, r);
      e.reg[RSP] = sp0;
      if (!ok) return jumped = true, 0;
    }
  }
  return 1;
}

}  // namespace nester

