#include "nester/secrets.h"

#include <atomic>
#include <mutex>

#include "nester/emu.h"

namespace nester {
using namespace x86;

const char* hiddenKindName(HiddenString::Kind k) {
  static const char* const n[] = {"yığında kuruluyor", "çözücü fonksiyon", "yerinde çözülüyor", "xor'lanmış veri"};
  return n[(size_t)k];
}

namespace {

// ---------------------------------------------------------------- metin ölçütü

// 0: metin değil, 1: olabilir, 2: belirgin biçimde metin
int readable(std::string_view s) {
  if (s.size() < 3) return 0;
  size_t letters = 0, digits = 0, other = 0, flips = 0, high = 0, same = 0;
  bool lower = false, was = false, vowel = false;
  for (size_t i = 0; i < s.size(); i++) {
    const u8 c = (u8)s[i];
    if (c < 0x20 && c != '\n' && c != '\r' && c != '\t') return 0;
    if (c == 0x7F) return 0;
    same += i && s[i] == s[i - 1];
    if (c >= 0x80) { high++; continue; }
    const bool lo = c >= 'a' && c <= 'z', up = c >= 'A' && c <= 'Z';
    if (lo || up) {
      letters++;
      if (was && lo && !lower) {} else if (was && up && lower) flips++;
      lower = lo, was = true;
      vowel |= std::string_view("aeiouAEIOU").find((char)c) != std::string_view::npos;
    } else {
      was = false;
      if (c >= '0' && c <= '9') digits++;
      else if (c != ' ' && c != '.' && c != '\\' && c != '/' && c != '_' && c != '-' && c != ':') other++;
    }
  }
  if (same + 1 >= s.size()) return 0;
  if (high * 3 > s.size()) return 0;
  for (const char* k : {"://", ".dll", ".exe", ".com", "%s", "%d", "\\\\", "SOFTWARE", "Software", "HTTP", "http"})
    if (s.find(k) != s.npos) return 2;
  if (s.size() >= 4 && vowel && letters * 10 >= s.size() * 6 && other * 8 <= s.size() && flips * 4 <= letters) return 2;
  if (s.size() >= 8 && letters + digits >= s.size() * 7 / 10 && other * 6 <= s.size() && flips * 3 <= letters) return 2;
  return other * 3 <= s.size() ? 1 : 0;
}

// Bayt dizisinin içindeki okunur parçalar
struct Piece {
  size_t at = 0;
  std::string text;
  bool wide = false, ended = false;  // ended: sıfırla bitiyor
};
std::vector<Piece> pieces(std::span<const u8> b, size_t minLen) {
  std::vector<Piece> r;
  auto plain = [](u32 c) { return (c >= 0x20 && c < 0x7F) || c == '\n' || c == '\r' || c == '\t'; };
  for (size_t i = 0; i < b.size();) {
    size_t n = 0;
    while (i + n < b.size() && plain(b[i + n])) n++;
    // char16: her ikinci bayt sıfır
    size_t w = 0;
    while (i + 2 * w + 1 < b.size() && plain(b[i + 2 * w]) && !b[i + 2 * w + 1]) w++;
    if (w >= minLen && w > n) {
      Piece p{i, {}, true, i + 2 * w + 1 < b.size() && !b[i + 2 * w] && !b[i + 2 * w + 1]};
      for (size_t k = 0; k < w; k++) p.text += (char)b[i + 2 * k];
      r.push_back(std::move(p));
      i += 2 * w;
    } else if (n >= minLen) {
      r.push_back({i, std::string((const char*)&b[i], n), false, i + n < b.size() && !b[i + n]});
      i += n;
    } else {
      i += std::max<size_t>(n, 1);
    }
  }
  return r;
}

// ---------------------------------------------------------------- yürütücü

// Bir çağrının emülatörde nasıl karşılanacağı. Yalnız bellek, metin ve kilit işleri vardır; hepsi emülatörün kendi
// belleğinde olur, bilgisayara dokunan hiçbir API karşılanmaz.
struct Stub {
  enum Kind : u8 { None, Const, Arg, Alloc, Calloc, Realloc, Copy, Set, Zero, Len, StrCopy, StrCat, Dup, ToWide, ToNarrow, Protect };
  Kind kind = None;
  u8 a = 0, b = 0, c = 0;  // argüman sıraları
  bool wide = false;
  u32 value = 0;           // Const ve Copy: dönüş değeri (Copy'de 0: hedefin adresi)
};
const Stub* stubOf(std::string_view n) {
  static const std::unordered_map<std::string_view, Stub> k = [] {
    std::unordered_map<std::string_view, Stub> m;
    auto put = [&](std::initializer_list<const char*> names, Stub s) {
      for (const char* q : names) m[q] = s;
    };
    using S = Stub;
    put({"malloc", "_malloc_base", "operator new", "operator new[]", "CoTaskMemAlloc"}, {S::Alloc, 0});
    put({"HeapAlloc", "RtlAllocateHeap"}, {S::Alloc, 2});
    put({"LocalAlloc", "GlobalAlloc", "VirtualAlloc"}, {S::Alloc, 1});
    put({"calloc", "_calloc_base"}, {S::Calloc, 0, 1});
    put({"realloc", "_realloc_base", "LocalReAlloc", "GlobalReAlloc"}, {S::Realloc, 0, 1});
    put({"HeapReAlloc", "RtlReAllocateHeap"}, {S::Realloc, 2, 3});
    put({"free", "_free_base", "operator delete", "operator delete[]", "LocalFree", "GlobalFree", "CoTaskMemFree", "SysFreeString", "GetLastError", "SetLastError", "TlsGetValue", "FlsGetValue"}, {S::Const});
    put({"HeapFree", "RtlFreeHeap", "VirtualFree", "TlsSetValue", "FlsSetValue", "TryEnterCriticalSection", "InitializeCriticalSectionAndSpinCount", "InitializeCriticalSectionEx"}, {S::Const, 0, 0, 0, false, 1});
    put({"EnterCriticalSection", "LeaveCriticalSection", "InitializeCriticalSection", "DeleteCriticalSection", "InitializeSRWLock", "AcquireSRWLockExclusive", "ReleaseSRWLockExclusive", "AcquireSRWLockShared", "ReleaseSRWLockShared", "WakeAllConditionVariable", "WakeConditionVariable"}, {S::Const});
    put({"GetProcessHeap"}, {S::Const, 0, 0, 0, false, 0x5A0000});
    put({"GetCurrentThreadId"}, {S::Const, 0, 0, 0, false, 0x2A10});
    put({"GetCurrentProcessId"}, {S::Const, 0, 0, 0, false, 0x1F34});
    put({"LocalLock", "GlobalLock", "EncodePointer", "DecodePointer"}, {S::Arg, 0});
    put({"LocalUnlock", "GlobalUnlock"}, {S::Const, 0, 0, 0, false, 1});
    put({"memcpy", "memmove", "RtlMoveMemory", "RtlCopyMemory"}, {S::Copy, 0, 1, 2});
    put({"memcpy_s", "memmove_s"}, {S::Copy, 0, 2, 3, false, 1});
    put({"memset"}, {S::Set, 0, 1, 2});
    put({"RtlFillMemory"}, {S::Set, 0, 2, 1});
    put({"RtlZeroMemory", "SecureZeroMemory"}, {S::Zero, 0, 1});
    put({"strlen", "lstrlenA"}, {S::Len, 0});
    put({"wcslen", "lstrlenW"}, {S::Len, 0, 0, 0, true});
    put({"strcpy", "lstrcpyA"}, {S::StrCopy, 0, 1});
    put({"wcscpy", "lstrcpyW"}, {S::StrCopy, 0, 1, 0, true});
    put({"strcat", "lstrcatA"}, {S::StrCat, 0, 1});
    put({"wcscat", "lstrcatW"}, {S::StrCat, 0, 1, 0, true});
    put({"_strdup", "StrDupA"}, {S::Dup, 0});
    put({"_wcsdup", "StrDupW", "SysAllocString"}, {S::Dup, 0, 0, 0, true});
    put({"MultiByteToWideChar"}, {S::ToWide});
    put({"WideCharToMultiByte"}, {S::ToNarrow});
    put({"VirtualProtect"}, {S::Protect});
    return m;
  }();
  auto it = k.find(n);
  return it == k.end() ? nullptr : &it->second;
}

// Programdaki kitaplık fonksiyonları ve içe aktarmalar için karşılıklar; bir kez kurulur, bütün yürütücüler paylaşır
struct Stubs {
  std::unordered_map<u64, const Stub*> fn;
  struct Imp {
    const Stub* s = nullptr;
    int pops = 0;  // x86 stdcall: çağrılanın yığından attığı argüman
  };
  std::vector<Imp> imp;
  explicit Stubs(const Program& P) {
    for (auto& f : P.funcs)
      if (f.library || f.helper)
        if (const Stub* s = stubOf(P.symbol(f.va))) fn[f.va] = s;
    for (auto& i : P.img->imports) {
      Imp q;
      const std::string n = i.name[0] == '?' ? demangle(i.name) : i.name;
      q.s = stubOf(n);
      if (!P.img->x64)
        if (const ApiProto* a = findApi(i.name); a && a->conv == 's')
          for (auto& x : a->params) q.pops += std::max(1, (x.size(false) + 3) / 4);
      imp.push_back(q);
    }
  }
};

// Emülatörde tek fonksiyon yürütür
struct Runner {
  const Program& P;
  const Image& I;
  const Stubs& T;
  Emulator E;
  bool skipApis = false;  // karşılığı olmayan API'ler 0 döndürmüş gibi geçilir
  std::function<void(u64 target, i32 import)> onCall;  // başka bir fonksiyona girildi
  u64 self = 0;
  u64 stubFrom = 0;  // karşılanan çağrının döneceği adres (yalnız karşılanırken)

  Runner(const Program& p, const Stubs& t) : P(p), I(*p.img), T(t), E(*p.img) {
    E.trackReads = true;
    E.onImport = [this](Emulator& e, u32 i) {
      if (onCall) onCall(0, (i32)i);
      if (T.imp[i].s) return answer(e, *T.imp[i].s, T.imp[i].pops);
      if (!skipApis) return false;
      e.ret(0, T.imp[i].pops);
      return true;
    };
    E.onBlock = [this](Emulator& e, u64 b) {
      if (auto it = T.fn.find(b); it != T.fn.end()) return answer(e, *it->second, 0);
      if (onCall && b != self && P.functionIndex(b) >= 0) onCall(b, -1);
      return true;
    };
  }

  static constexpr u64 kMax = 0x1000000;
  bool copy(Emulator& e, u64 to, u64 from, u64 n) {
    if (n > kMax) return false;
    std::vector<u8> t((size_t)n);
    return e.read(from, t.data(), t.size()) && e.write(to, t.data(), t.size());
  }
  static u64 textLen(Emulator& e, u64 a, bool wide) { return wide ? e.readWide(a, 0x100000).size() : e.readString(a, 0x100000).size(); }

  bool answer(Emulator& e, const Stub& s, int pops) {
    stubFrom = e.x64() ? e.get<u64>(e.reg[RSP]) : e.get<u32>(e.reg[RSP]);
    const bool ok = perform(e, s, pops);
    stubFrom = 0;
    return ok;
  }
  bool perform(Emulator& e, const Stub& s, int pops) {
    const u64 a = e.arg(s.a), b = e.arg(s.b), c = e.arg(s.c), z = s.wide ? 2 : 1;
    u64 r = 0;
    switch (s.kind) {
      case Stub::Const: r = s.value; break;
      case Stub::Arg: r = a; break;
      case Stub::Alloc: r = e.alloc((size_t)std::min<u64>(a, kMax)); break;
      case Stub::Calloc: r = a > kMax || b > kMax ? 0 : e.alloc((size_t)std::min<u64>(a * b, kMax)); break;
      case Stub::Realloc: {
        const size_t n = (size_t)std::min<u64>(b, kMax);
        r = e.alloc(n);
        std::vector<u8> t(std::min<size_t>(n, 0x10000));
        size_t k = 0;
        while (a && k < t.size() && e.mapped(a + k) && e.read(a + k, &t[k], 1)) k++;
        e.write(r, t.data(), k);
        break;
      }
      case Stub::Copy:
        if (!copy(e, a, b, c)) return false;
        r = s.value ? 0 : a;
        break;
      case Stub::Set: case Stub::Zero: {
        const u64 n = s.kind == Stub::Zero ? b : c;
        if (n > kMax) return false;
        const std::vector<u8> t((size_t)n, s.kind == Stub::Zero ? (u8)0 : (u8)b);
        if (!e.write(a, t.data(), t.size())) return false;
        r = a;
        break;
      }
      case Stub::Len: r = a ? textLen(e, a, s.wide) : 0; break;
      case Stub::StrCopy:
        if (!copy(e, a, b, (textLen(e, b, s.wide) + 1) * z)) return false;
        r = a;
        break;
      case Stub::StrCat:
        if (!copy(e, a + textLen(e, a, s.wide) * z, b, (textLen(e, b, s.wide) + 1) * z)) return false;
        r = a;
        break;
      case Stub::Dup: {
        const u64 n = (textLen(e, a, s.wide) + 1) * z;
        r = e.alloc((size_t)std::min<u64>(n, kMax));
        if (!copy(e, r, a, n)) return false;
        break;
      }
      case Stub::ToWide: case Stub::ToNarrow: {
        const bool up = s.kind == Stub::ToWide;
        const u64 src = e.arg(2), dst = e.arg(4);
        const i32 n = (i32)e.arg(3), room = (i32)e.arg(5);
        std::string t;
        std::wstring w;
        if (n < 0) {
          if (up) t = e.readString(src, 0x100000), t += '\0';
          else w = e.readWide(src, 0x100000), w += L'\0';
        } else {
          if ((u64)n > kMax) return false;
          t.resize(up ? (size_t)n : 0), w.resize(up ? 0 : (size_t)n);
          if (up ? !e.read(src, t.data(), t.size()) : !e.read(src, w.data(), w.size() * 2)) return false;
        }
        up ? (void)(w = toWide(t)) : (void)(t = toUtf8(w));
        const size_t k = up ? w.size() : t.size();
        if (room > 0) {
          if (k > (size_t)room) break;  // sığmıyor: 0 döner
          if (!e.write(dst, up ? (const void*)w.data() : (const void*)t.data(), k * (up ? 2 : 1))) return false;
        }
        r = k;
        break;
      }
      case Stub::Protect: {
        const u32 old = 4;
        if (const u64 o = e.arg(3)) e.write(o, &old, 4);
        r = 1;
        break;
      }
      default: return false;
    }
    e.ret(r, pops);
    return true;
  }

  // Argümanları imzaya göre yerleştirip çağırır
  Emulator::Stop call(u64 fn, const Signature& s, const std::vector<u64>& args, u64 max) {
    self = fn;
    if (E.x64()) return E.call(fn, args, max, 0);
    if (s.conv != 'u') return E.call(fn, args, max, s.conv == 't' ? 1 : s.conv == 'f' ? 2 : 0);
    std::vector<u64> stack;
    for (size_t i = 0; i < args.size() && i < s.params.size(); i++) {
      if (s.params[i].kind == ParamInfo::Gpr) E.reg[s.params[i].where & 15] = args[i];
      else if (s.params[i].kind == ParamInfo::Stack) stack.push_back(args[i]);
    }
    return E.call(fn, stack, max, 0);
  }

  std::vector<u8> bytes(u64 va, size_t n) {
    std::vector<u8> v(n);
    size_t k = 0;
    E.trackReads = false;  // bizim baktığımız yerler programın okuması sayılmaz
    while (k < n) {
      const size_t c = std::min<size_t>(n - k, 4096 - ((va + k) & 4095));
      if (!E.mapped(va + k) || !E.read(va + k, &v[k], c)) break;
      k += c;
    }
    E.trackReads = true;
    v.resize(k);
    return v;
  }
  // Kodun dosyadan okuduğu açık metinler (küçük harfle): sonuç bunlardan kurulmuşsa gizlenmiş değildir
  std::vector<std::string> readText() const {
    std::vector<std::string> r;
    size_t total = 0;
    std::vector<Emulator::Range> v = E.readFromImage();
    for (size_t i = 0; i < v.size() && total < 0x10000; i++) {
      u64 a = v[i].va, e = a + v[i].size;
      while (i + 1 < v.size() && v[i + 1].va - e <= 8) e = v[++i].va + v[i].size;  // wchar_t metnin yalnız dolu baytları okunmuş olabilir
      const size_t n = (size_t)std::min<u64>(e - a + 1, 0x4000);
      const u8* p = I.at(a, n);
      if (!p) continue;
      for (auto& q : pieces({p, n}, 3)) {
        for (char& c : q.text) c = (char)std::tolower((u8)c);
        total += q.text.size(), r.push_back(std::move(q.text));
      }
    }
    return r;
  }
  // Adresteki sıfırla biten metin (char ya da wchar_t)
  std::optional<Piece> textAt(u64 va) {
    if (!va || !E.mapped(va)) return std::nullopt;
    const std::vector<u8> b = bytes(va, 1024);
    if (b.size() < 3) return std::nullopt;
    for (auto& p : pieces(b, 3))
      if (!p.at && p.ended) return p;
    return std::nullopt;
  }
};

// ---------------------------------------------------------------- basit anahtarlarla xor'lanmış veri

const std::vector<std::string>& cribs() {
  static const std::vector<std::string> k = {"This program cannot be run in DOS mode", "This program must be run under Win32", "https://", "http://", "kernel32", "KERNEL32", "ntdll.dll", "user32.dll", "advapi32", "ws2_32.dll", "wininet.dll", "winhttp.dll",
      "LoadLibrary", "GetProcAddress", "VirtualAlloc", "VirtualProtect", "CreateProcess", "CreateRemoteThread", "WriteProcessMemory", "InternetOpen", "SOFTWARE\\", "Software\\", "CurrentVersion", "\\AppData\\", "%APPDATA%", "%TEMP%", "cmd.exe", "powershell",
      "schtasks", "vssadmin", "explorer.exe", "svchost.exe", "Mozilla/", "User-Agent", "Content-Type", "password", "Password", "username", "bitcoin", "wallet.dat", "\\Google\\Chrome", "-----BEGIN ", "encrypted", "decrypt", "ransom"};
  return k;
}

struct BlobHit {
  size_t at = 0;
  std::string key;
  Piece text;
};
std::string hexKey(const std::vector<u8>& k) {
  std::string s;
  for (u8 c : k) s += std::format("{:02X}", c);
  return s;
}

std::vector<BlobHit> xorScan(std::span<const u8> d) {
  std::vector<BlobHit> all;
  std::mutex m;
  static const size_t lens[] = {1, 2, 4, 8, 16};
  struct Job { size_t len; bool wide; };
  std::vector<Job> jobs;
  for (size_t l : lens)
    for (bool w : {false, true})
      if (!w || l <= 4) jobs.push_back({l, w});
  parallelFor(jobs.size(), [&](size_t j) {
    const auto [L, wide] = jobs[j];
    if (d.size() < L + 16) return;
    std::vector<u8> df(d.size() - L);
    for (size_t i = 0; i < df.size(); i++) df[i] = (u8)(d[i] ^ d[i + L]);
    for (auto& c0 : cribs()) {
      std::string c;
      for (char q : c0) { c += q; if (wide) c += '\0'; }
      if (c.size() < L + 6) continue;
      std::string pat;
      for (size_t i = 0; i + L < c.size(); i++) pat += (char)(c[i] ^ c[i + L]);
      if (std::count(pat.begin(), pat.end(), '\0') * 2 > (ptrdiff_t)pat.size()) continue;
      const std::string_view hay((const char*)df.data(), df.size());
      for (size_t at = hay.find(pat); at != hay.npos; at = hay.find(pat, at + 1)) {
        std::vector<u8> key(L);
        bool zero = true;
        for (size_t i = 0; i < L; i++) key[(at + i) % L] = (u8)(d[at + i] ^ (u8)c[i]), zero &= !(d[at + i] ^ (u8)c[i]);
        if (zero) continue;  // zaten açık
        // Anahtar daha kısa bir anahtarın tekrarıysa o uzunlukta zaten bulundu
        // Yalnız 0x20 farkı: şifre değil, büyük / küçük harf
        if (std::all_of(key.begin(), key.end(), [](u8 q) { return !q || q == 0x20; })) continue;
        bool rep = false;
        for (size_t q = 1; q < L; q *= 2) {
          bool same = true;
          for (size_t i = q; i < L; i++) same &= key[i] == key[i - q];
          rep |= same;
        }
        if (rep) continue;
        // İki yana okunur olduğu sürece uzat
        auto dec = [&](size_t i) { return (u8)(d[i] ^ key[i % L]); };
        auto ok = [&](u8 q) { return (q >= 0x20 && q < 0x7F) || q == '\t' || q == '\r' || q == '\n'; };
        const size_t step = wide ? 2 : 1;
        size_t a = at, b = at + c.size();
        // Dosyadaki sıfırlar çözülünce anahtarın kendisi olur: art arda iki sıfır metnin değil, boşluğun parçasıdır
        auto pad = [&](size_t i, size_t j) { return !d[i] && !d[j]; };
        while (a >= step && at - a < 400 && ok(dec(a - step)) && (!wide || !dec(a - 1)) && !(a >= step + 1 && pad(a - step, a - step - 1))) a -= step;
        while (b + step <= d.size() && b - at < 2000 && ok(dec(b)) && (!wide || !dec(b + 1)) && !(b + step < d.size() && pad(b, b + step))) b += step;
        while (a < at && !d[a]) a += step;
        while (b > at + c.size() && !d[b - step]) b -= step;
        BlobHit h;
        h.at = a, h.key = hexKey([&] { std::vector<u8> k; for (size_t i = 0; i < L; i++) k.push_back(key[(a + i) % L]); return k; }());
        h.text.wide = wide;
        for (size_t i = a; i < b; i += step) h.text.text += (char)dec(i);
        std::lock_guard g(m);
        if (std::none_of(all.begin(), all.end(), [&](const BlobHit& x) { return x.at == h.at && x.text.text == h.text.text; })) all.push_back(std::move(h));
        if (all.size() > 5000) return;
      }
    }
  });
  std::sort(all.begin(), all.end(), [](auto& a, auto& b) { return a.at < b.at; });
  // Birbirinin içinde kalanlar: en uzunu kalır
  std::vector<BlobHit> r;
  for (auto& h : all) {
    const size_t e = h.at + h.text.text.size() * (h.text.wide ? 2 : 1);
    if (!r.empty()) {
      const size_t pe = r.back().at + r.back().text.text.size() * (r.back().text.wide ? 2 : 1);
      if (h.at < pe) {
        if (e - h.at > pe - r.back().at) r.back() = h;
        continue;
      }
    }
    r.push_back(h);
  }
  return r;
}

// PE başlığı geçerliyse dosyadaki uzunluğu
size_t peSize(std::span<const u8> b) {
  if (b.size() < 0x200 || b[0] != 'M' || b[1] != 'Z') return 0;
  auto rd = [&](size_t o, int n) { u32 v = 0; if (o + (size_t)n <= b.size()) std::memcpy(&v, &b[o], (size_t)n); return v; };
  const u32 pe = rd(0x3C, 4);
  if (pe < 0x40 || pe > 0x2000 || pe + 0x100 > b.size() || rd(pe, 4) != 0x4550) return 0;
  const u32 mach = rd(pe + 4, 2), ns = rd(pe + 6, 2), opt = rd(pe + 20, 2), magic = rd(pe + 24, 2);
  if ((mach != 0x14C && mach != 0x8664 && mach != 0xAA64 && mach != 0x1C4) || !ns || ns > 96 || (magic != 0x10B && magic != 0x20B)) return 0;
  size_t end = rd(pe + 84, 4);
  for (u32 i = 0; i < ns; i++) {
    const size_t s = pe + 24 + opt + i * 40;
    end = std::max<size_t>(end, (size_t)rd(s + 16, 4) + rd(s + 20, 4));
  }
  return std::min(end, b.size());
}

// ---------------------------------------------------------------- API adı özetleri

struct HashAlgo {
  const char* name;
  u32 (*fn)(const u8*, size_t, u32 seed);
};
u32 rotr(u32 v, int n) { return v >> n | v << (32 - n); }
u32 crcOf(const u8* p, size_t n, u32 poly) {
  u32 c = ~0u;
  for (size_t i = 0; i < n; i++) {
    c ^= p[i];
    for (int k = 0; k < 8; k++) c = c >> 1 ^ (c & 1 ? poly : 0);
  }
  return ~c;
}
const HashAlgo kAlgos[] = {
    {"ROR13", [](const u8* p, size_t n, u32) { u32 h = 0; for (size_t i = 0; i < n; i++) h = rotr(h, 13) + p[i]; return h; }},
    {"ROR13 xor", [](const u8* p, size_t n, u32) { u32 h = 0; for (size_t i = 0; i < n; i++) h = rotr(h, 13) ^ p[i]; return h; }},
    {"ROR7", [](const u8* p, size_t n, u32) { u32 h = 0; for (size_t i = 0; i < n; i++) h = rotr(h, 7) + p[i]; return h; }},
    {"ROR7 xor", [](const u8* p, size_t n, u32) { u32 h = 0; for (size_t i = 0; i < n; i++) h = rotr(h, 7) ^ p[i]; return h; }},
    {"ROL7 xor", [](const u8* p, size_t n, u32) { u32 h = 0; for (size_t i = 0; i < n; i++) h = rotr(h, 25) ^ p[i]; return h; }},
    {"ROL5", [](const u8* p, size_t n, u32) { u32 h = 0; for (size_t i = 0; i < n; i++) h = rotr(h, 27) + p[i]; return h; }},
    {"ROL5 xor", [](const u8* p, size_t n, u32) { u32 h = 0; for (size_t i = 0; i < n; i++) h = rotr(h, 27) ^ p[i]; return h; }},
    {"djb2", [](const u8* p, size_t n, u32) { u32 h = 5381; for (size_t i = 0; i < n; i++) h = h * 33 + p[i]; return h; }},
    {"djb2 xor", [](const u8* p, size_t n, u32) { u32 h = 5381; for (size_t i = 0; i < n; i++) h = h * 33 ^ p[i]; return h; }},
    {"sdbm", [](const u8* p, size_t n, u32) { u32 h = 0; for (size_t i = 0; i < n; i++) h = h * 65599 + p[i]; return h; }},
    {"FNV-1a", [](const u8* p, size_t n, u32) { u32 h = 0x811C9DC5; for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 0x01000193; return h; }},
    {"FNV-1", [](const u8* p, size_t n, u32) { u32 h = 0x811C9DC5; for (size_t i = 0; i < n; i++) h = (h * 0x01000193) ^ p[i]; return h; }},
    {"CRC-32", [](const u8* p, size_t n, u32) { return crcOf(p, n, 0xEDB88320); }},
    {"CRC-32C", [](const u8* p, size_t n, u32) { return crcOf(p, n, 0x82F63B78); }},
    {"Jenkins", [](const u8* p, size_t n, u32) { u32 h = 0; for (size_t i = 0; i < n; i++) h += p[i], h += h << 10, h ^= h >> 6; h += h << 3, h ^= h >> 11; return h + (h << 15); }},
    {"x31", [](const u8* p, size_t n, u32) { u32 h = 0; for (size_t i = 0; i < n; i++) h = h * 31 + p[i]; return h; }},
    {"x131", [](const u8* p, size_t n, u32) { u32 h = 0; for (size_t i = 0; i < n; i++) h = h * 131 + p[i]; return h; }},
};

struct HashTable {
  struct Row { u32 h, id; };
  std::vector<Row> rows;
  std::vector<std::string> algos;           // id >> 16
  std::vector<std::string> names;           // id & 0xFFFF
  HashTable() {
    names = apiNames();
    for (const char* d : {"kernel32.dll", "ntdll.dll", "kernelbase.dll", "user32.dll", "advapi32.dll", "ws2_32.dll", "wininet.dll", "winhttp.dll", "shell32.dll", "ole32.dll", "msvcrt.dll", "crypt32.dll", "urlmon.dll", "shlwapi.dll", "psapi.dll", "iphlpapi.dll", "gdi32.dll"}) names.push_back(d);
    if (names.size() > 0xFFFF) names.resize(0xFFFF);
    struct V { size_t a; int cs; bool nul, wide; };
    std::vector<V> vs;
    for (size_t a = 0; a < std::size(kAlgos); a++)
      for (int cs = 0; cs < 3; cs++)
        for (bool nul : {false, true}) vs.push_back({a, cs, nul, false});
    for (int cs = 0; cs < 3; cs++) vs.push_back({0, cs, true, true}), vs.push_back({0, cs, false, true});
    std::vector<std::vector<Row>> part(vs.size());
    static const char* const csName[] = {"", ", küçük harf", ", büyük harf"};
    for (auto& v : vs) algos.push_back(std::string(kAlgos[v.a].name) + csName[v.cs] + (v.nul ? ", sondaki sıfırla" : "") + (v.wide ? ", wchar_t" : ""));
    parallelFor(vs.size(), [&](size_t k) {
      const V& v = vs[k];
      std::vector<u8> b;
      part[k].reserve(names.size());
      for (size_t i = 0; i < names.size(); i++) {
        b.clear();
        for (char c : names[i]) {
          if (v.cs == 1 && c >= 'A' && c <= 'Z') c = (char)(c + 32);
          if (v.cs == 2 && c >= 'a' && c <= 'z') c = (char)(c - 32);
          b.push_back((u8)c);
          if (v.wide) b.push_back(0);
        }
        if (v.nul) b.insert(b.end(), v.wide ? 2 : 1, 0);
        part[k].push_back({kAlgos[v.a].fn(b.data(), b.size(), 0), (u32)(k << 16 | i)});
      }
    });
    // Kabuk kodlarında yaygın: DLL adının (wchar_t, büyük harf) özeti + fonksiyon adının özeti
    algos.push_back("ROR13, DLL + fonksiyon");
    const u32 combo = (u32)(algos.size() - 1) << 16;
    std::vector<Row> extra;
    for (const char* d : {"KERNEL32.DLL", "WS2_32.DLL", "WININET.DLL", "NTDLL.DLL", "USER32.DLL", "ADVAPI32.DLL", "WINHTTP.DLL", "URLMON.DLL"}) {
      u32 h = 0;
      for (const char* c = d; *c; c++) h = rotr(h, 13) + (u8)*c, h = rotr(h, 13);
      h = rotr(h, 13), h = rotr(h, 13);
      for (size_t i = 0; i < names.size(); i++) {
        std::string z = names[i] + '\0';
        extra.push_back({h + kAlgos[0].fn((const u8*)z.data(), z.size(), 0), combo | (u32)i});
      }
    }
    part.push_back(std::move(extra));
    for (auto& p : part) rows.insert(rows.end(), p.begin(), p.end());
    std::sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) { return a.h < b.h; });
  }
};

// ---------------------------------------------------------------- hepsi

struct Finder {
  const Program& P;
  const Signatures& S;
  const FunctionMap& M;
  const Image& I;
  Secrets& R;
  const Program::Progress& progress;
  const std::atomic<bool>* cancel;
  const Stubs stubs;
  std::unordered_set<std::string> plain;  // dosyada zaten açık duran metinler
  std::atomic<u64> insns{0};
  Finder(const Program& p, const Signatures& s, const FunctionMap& m, Secrets& r, const Program::Progress& pr, const std::atomic<bool>* c) : P(p), S(s), M(m), I(*p.img), R(r), progress(pr), cancel(c), stubs(p) {}

  bool stopped() const { return cancel && *cancel; }
  void say(float f, const std::string& t) const { if (progress) progress(f, t); }

  // Çağrı komutunun adresi: dönüş adresinden hemen önceki call
  u64 callBefore(u64 ret) const {
    Insn in;
    for (u64 n : {5, 6, 2, 3, 7, 4, 8})
      if (P.decode(ret - n, in) && in.flow == Flow::Call && in.next() == ret) return ret - n;
    return ret;
  }
  // end adresinde biten komut
  u64 before(u64 end) const {
    const Function* f = P.functionAt(end - 1);
    const int b = f ? f->blockAt(end - 1) : -1;
    if (b < 0) return callBefore(end);
    Insn in;
    for (u64 a = f->blocks[(size_t)b].start; a < end && P.decode(a, in); a = in.next())
      if (in.next() >= end) return a;
    return callBefore(end);
  }

  // Kitaplık dışındaki çağrılarla ulaşılan fonksiyonlar, yakından uzağa
  std::vector<u32> below(u32 f, int depth, size_t max) const {
    std::vector<u32> r{f};
    std::vector<int> d{0};
    for (size_t i = 0; i < r.size() && r.size() < max; i++) {
      if (d[i] >= depth) continue;
      for (auto& e : M.out(r[i]))
        if ((e.kind == EdgeKind::Call || e.kind == EdgeKind::Tail || e.kind == EdgeKind::Table || e.kind == EdgeKind::Virtual) && !P.funcs[e.to].library && !P.funcs[e.to].helper && std::find(r.begin(), r.end(), e.to) == r.end()) r.push_back(e.to), d.push_back(d[i] + 1);
    }
    return r;
  }

  // Bellek ve metin işleri dışında bir şey yapıyor mu? Kitaplığın kendi içinde kullandığı API'ler sayılmaz.
  bool busy(u32 f) const {
    static const std::set<std::string_view> fine = {"bellek", "metin", "matematik", "esitleme", "istisna", "modul"};
    auto bad = [&](const std::string& n) {
      if (n.empty() || stubOf(n)) return false;
      const ApiTag* t = apiTag(n);
      return t && !fine.count(t->id);
    };
    const std::vector<u32> v = below(f, 6, 65);
    if (v.size() > 64) return true;
    for (u32 k : v) {
      for (auto& c : M.info[k].calls)
        if (bad(c.name)) return true;
      for (u32 a : P.funcs[k].apis)
        if (bad(I.imports[a].name)) return true;
    }
    return false;
  }

  // Metin gerçekten hesaplanmış mı, yoksa okunan açık metinler mi birleştirilmiş (sprintf gibi)? Tekrarlar ve sayılar da sayılmaz.
  // Karakterleri 4 (ya da 8) arayla yineleyen dizi metin değil, art arda duran işaretçi ya da sayılardır: "37C+37eD37"
  static bool stepped(const std::string& t) {
    if (t.size() < 7) return false;
    for (size_t p : {(size_t)4, (size_t)8})
      for (size_t at = 0; at < p && t.size() >= p + 3; at++) {
        size_t n = 0, same = 0;
        for (size_t i = at; i + p < t.size(); i += p) n++, same += t[i] == t[i + p];
        const size_t need = p == 4 ? (t.size() >= 11 ? 2 : 1) : 2;
        if (n >= need && same == n && !std::isalpha((u8)t[at])) return true;
        // İki sütun birden değişmiyorsa harf olsa da işaretçidir
        if (n >= need && same == n)
          for (size_t b = at + 1; b < std::min(p, t.size() - p); b++) {
            size_t n2 = 0, s2 = 0;
            for (size_t i = b; i + p < t.size(); i += p) n2++, s2 += t[i] == t[i + p];
            if (n2 && s2 == n2 && b == at + 1) return true;
          }
      }
    // Alfabenin ardışık bir parçası (büyük/küçük harf tabloları)
    size_t run = 0;
    for (size_t i = 1; i < t.size(); i++) run += t[i] == t[i - 1] + 1;
    return run * 10 >= (t.size() - 1) * 9;
  }
  // Okunan bir biçim metninin ("No model %d!") doldurulmuş hâli: sabit parçaları aynı sırayla duruyor
  static bool formatted(std::string t, const std::vector<std::string>& src) {
    for (char& c : t) c = (char)std::tolower((u8)c);
    for (const std::string& s : src) {
      if (s.find('%') == s.npos) continue;
      size_t at = 0, fixed = 0, spec = 0;
      bool ok = true, open = false;
      std::string part;
      auto flush = [&] {
        if (part.empty()) return;
        const size_t q = t.find(part, at);
        ok &= q != t.npos && (open || q == 0 || part.size() >= 4);
        if (ok) at = q + part.size(), fixed += part.size();
        part.clear();
      };
      for (size_t i = 0; i < s.size() && ok; i++) {
        if (s[i] != '%' || i + 1 >= s.size()) {
          part += s[i];
          continue;
        }
        if (s[i + 1] == '%') {
          part += '%', i++;
          continue;
        }
        size_t k = i + 1;
        while (k < s.size() && std::strchr("0123456789-+ #.*hlLqjzti", s[k])) k++;
        if (k >= s.size() || !std::strchr("diouxxcsfegapn", s[k])) {
          part += s[i];
          continue;
        }
        flush(), open = true, spec++, i = k;
      }
      flush();
      if (ok && spec && (fixed >= 2 || spec >= 3)) return true;
    }
    return false;
  }
  static bool computed(std::string t, const std::vector<std::string>& src) {
    if (stepped(t) || formatted(t, src)) return false;
    for (const char* k : {"uespemos", "modnarod", "arenegyl", "setybdet", "expand 32-byte k", "expand 16-byte k"})  // SipHash, ChaCha20 başlangıç değerleri
      if (t.find(k) != t.npos) return false;
    for (char& c : t) c = (char)std::tolower((u8)c);
    const size_t n = std::min<size_t>(t.size(), 240);
    for (size_t p = 1; p <= 8 && 2 * p <= n; p++) {  // "AAAA", "\\x00\\x00"
      size_t same = 0;
      for (size_t i = p; i < n; i++) same += t[i] == t[i - p];
      if (same * 10 >= (n - p) * 9) return false;
    }
    if (std::all_of(t.begin(), t.end(), [](char c) { return std::isxdigit((u8)c) || c == '-' || c == ' ' || c == '.' || c == ':' || c == 'x'; }) && std::any_of(t.begin(), t.end(), [](char c) { return std::isdigit((u8)c); })) return false;
    std::vector<u8> old(n, 0);
    for (size_t i = 0; i + 3 <= n; i++) {
      size_t best = 0;
      const std::string_view head = std::string_view(t).substr(i, 3);
      for (const std::string& s : src)
        for (size_t q = s.find(head); q != s.npos; q = s.find(head, q + 1)) {
          size_t k = 3;
          while (i + k < n && q + k < s.size() && t[i + k] == s[q + k]) k++;
          best = std::max(best, k);
        }
      for (size_t k = 0; k < best; k++) old[i + k] = 1;
    }
    for (size_t i = 0; i < n;) {  // aynı karakterin tekrarı bilgi taşımaz
      size_t k = i + 1;
      while (k < n && t[k] == t[i]) k++;
      if (k - i >= 4) std::fill(old.begin() + (ptrdiff_t)i, old.begin() + (ptrdiff_t)k, (u8)1);
      i = k;
    }
    const size_t fresh = (size_t)std::count(old.begin(), old.end(), (u8)0);
    return fresh >= 3 && fresh * 10 >= n * 4;
  }

  // İngilizce, yol ve API adlarında sık geçen harf ikilileri: aynı metnin şifreli ve açık hâlini ayırt etmek için
  static int quality(const std::string& t) {
    static const std::string_view pairs = "th he in er an re on at en nd ti es or te of ed is it al ar st to nt ng se ha as ou io le ve co me de hi ri ro ic ne ea ra ce li ch ll be ma si om ur dl ex xe .d .e .c :/ // il el fi ow ws so ft wa ap da pa em ge et us ";
    int r = 0;
    for (size_t i = 0; i + 1 < t.size(); i++) {
      const char q[3] = {(char)std::tolower((u8)t[i]), (char)std::tolower((u8)t[i + 1]), ' '};
      r += pairs.find(std::string_view(q, 3)) != pairs.npos;
    }
    return r * 100 / (int)std::max<size_t>(t.size(), 1);
  }
  // Aralarında sabit bir xor ya da toplama farkı olan iki metin aynı metindir; okunaksız olanı şifreli hâlidir
  static void dropCipher(std::vector<HiddenString>& v) {
    std::vector<u8> gone(v.size(), 0);
    for (size_t i = 0; i < v.size(); i++)
      for (size_t j = i + 1; j < v.size(); j++) {
        const std::string &a = v[i].text, &b = v[j].text;
        if (gone[i] || gone[j] || a.size() != b.size() || a.size() < 4 || a == b) continue;
        bool x = true, d = true;
        for (size_t k = 1; k < a.size(); k++) x &= (u8)(a[k] ^ b[k]) == (u8)(a[0] ^ b[0]), d &= (u8)(a[k] - b[k]) == (u8)(a[0] - b[0]);
        if (x || d) gone[quality(a) >= quality(b) ? j : i] = 1;
      }
    size_t n = 0;
    for (size_t i = 0; i < v.size(); i++)
      if (!gone[i]) {
        if (n != i) v[n] = std::move(v[i]);
        n++;
      }
    v.resize(n);
  }
  // Aynı yerde bulunan daha uzun metnin yarım kalmış kopyası: büyüyen tampondan artakalan baş ya da orta parça.
  // İlk birkaç baytı başka veriyle (serbest bırakılan belleğin bağlantıları) ezilmiş olabilir.
  static void dropParts(std::vector<HiddenString>& v) {
    std::vector<u8> gone(v.size(), 0);
    for (size_t i = 0; i < v.size(); i++)
      for (size_t j = 0; j < v.size() && !gone[i]; j++) {
        const std::string &a = v[i].text, &b = v[j].text;
        if (i == j || gone[j] || a == b) continue;
        for (size_t k = 0; k <= 2 && k + 4 <= a.size() && !gone[i]; k++) {
          const std::string_view rest = std::string_view(a).substr(k);
          if (a.size() < b.size() && (!k || rest.size() >= 6) && b.find(rest) != b.npos) gone[i] = 1;
          // Uzun olan yalnız başındaki artık bayt yüzünden uzun
          if (k && k <= 2 && a.size() == b.size() + k && rest == b && !std::isalnum((u8)a[k - 1])) gone[i] = 1;
        }
      }
    size_t n = 0;
    for (size_t i = 0; i < v.size(); i++)
      if (!gone[i]) {
        if (n != i) v[n] = std::move(v[i]);
        n++;
      }
    v.resize(n);
  }
  // Okunaksız baytların arasında kalmış kısa parça: rastgele verideki (anahtar, tablo) rastlantı
  static bool amidNoise(const std::vector<u8>& b, const Piece& p) {
    const size_t len = p.text.size() * (p.wide ? 2 : 1), lo = p.at > 48 ? p.at - 48 : 0, hi = std::min(b.size(), p.at + len + 48);
    if (p.text.size() >= 16) return false;
    size_t n = 0, odd = 0;
    for (size_t i = lo; i < hi; i++)
      if (i < p.at || i >= p.at + len) n++, odd += b[i] && (b[i] < 0x20 || b[i] > 0x7E);
    return n >= 24 && odd * 10 >= n * 4;
  }
  // Döngü dışında da veri xor'layan kod: derleme sırasında şifrelenen metinler (xorstr gibi) böyle açılır
  bool mixes(const Function& f) const {
    Insn in;
    int n = 0;
    for (auto& b : f.blocks)
      for (u64 a = b.start; a < b.end && P.decode(a, in); a = in.next()) {
        const Operand &d = in.op[0], &s = in.nops > 2 ? in.op[2] : in.op[1];
        switch (in.mn) {
          case I_pxor: case I_xorps: case I_xorpd: case I_vpxord: case I_vpxorq:
            if (s.isMem() || !(s.reg == (in.nops > 2 ? in.op[1] : d).reg)) return true;
            break;
          case I_xor:
            if (d.isMem() && !d.absMem()) return true;
            if (s.isMem() || (s.isReg() && !(s.reg == d.reg)) || (s.isImm() && s.imm != -1 && s.imm != 1)) n++;
            break;
          default: break;
        }
      }
    return n >= 2;
  }

  // 1. Çözücü fonksiyonlar: çağrıldıkları sabit argümanlarla yürütülür
  void decoders() {
    struct Site { u32 caller; const CallUse* use; };
    std::map<u32, std::vector<Site>> sites;
    for (size_t i = 0; i < M.info.size(); i++) {
      if (P.funcs[i].library) continue;
      for (auto& c : M.info[i].calls) {
        if (!c.func || c.args.empty()) continue;
        int k = P.functionIndex(c.func);
        for (int g = 0; g < 4 && k >= 0 && P.funcs[(size_t)k].thunk; g++) k = P.functionIndex(P.funcs[(size_t)k].thunkTarget);
        if (k < 0 || (size_t)k == i) continue;
        if (std::none_of(c.args.begin(), c.args.end(), [](auto& a) { return a.known; })) continue;
        sites[(u32)k].push_back({(u32)i, &c});
      }
    }
    std::vector<std::pair<u32, std::vector<Site>*>> cand;
    for (auto& [k, v] : sites) {
      const Function& f = P.funcs[k];
      const FuncInfo& r = M.info[k];
      if (f.library || f.helper || f.thunk || f.insns > 6000 || r.kind == FuncKind::Startup) continue;
      bool loop = r.loops > 0;
      for (auto& e : M.out(k)) loop |= !P.funcs[e.to].library && M.info[e.to].loops > 0;
      if (loop && !busy(k)) cand.push_back({k, &v});
    }
    std::mutex m;
    std::atomic<size_t> done{0};
    parallelFor(cand.size(), [&](size_t q) {
      if (stopped()) return;
      const u32 k = cand[q].first;
      const Function& f = P.funcs[k];
      const Signature& sig = S.of(f.va);
      Runner r(P, stubs);
      DecoderInfo info;
      info.func = f.va;
      std::vector<HiddenString> found;
      std::set<std::string> distinct;
      size_t bad = 0, good = 0, weak = 0, copies = 0, tried = 0, fallbackHits = 0;
      for (auto& s : *cand[q].second) {
        if (++tried > 4000 || (bad >= 4 && !good && !weak) || stopped()) break;
        info.sites++;
        r.E.resetMemory(), r.E.resetCpu();
        std::vector<u64> args, buf;
        const size_t n = std::max(sig.params.size(), s.use->args.size());
        for (size_t i = 0; i < n; i++) {
          const bool known = i < s.use->args.size() && s.use->args[i].known;
          u64 v = known ? s.use->args[i].value : 0;
          if (!known) {  // değeri bilinmeyen işaretçi: boş bir tampon
            const std::string& t = i < s.use->args.size() ? s.use->args[i].text : std::string();
            const bool number = i < sig.params.size() && sig.params[i].size && sig.params[i].size < r.E.ptr();
            if (!number && t != "NULL") v = r.E.alloc(0x1000), buf.push_back(v);
          }
          args.push_back(v);
        }
        r.E.clearWritten();
        const u64 before = r.E.count;
        const Emulator::Stop e = r.call(f.va, sig, args, 600000);
        insns += r.E.count - before;
        if (e != Emulator::Stop::Return) { bad++; continue; }
        // Sonuç: dönen adres, verilen tamponlar, yazılan bellek
        std::vector<Piece> got;
        auto take = [&](const std::optional<Piece>& p) {
          if (p && std::none_of(got.begin(), got.end(), [&](auto& x) { return x.text == p->text; })) got.push_back(*p);
        };
        const u64 ret = r.E.reg[RAX] & maskOf(r.E.ptr());
        if (sig.retSize == r.E.ptr() && ret && r.E.wasWritten(ret, 3)) take(r.textAt(ret));
        for (u64 a : args)
          if (a > 0xFFFF && r.E.mapped(a) && r.E.wasWritten(a, 3)) take(r.textAt(a));
        bool fromFallback = false;
        if (got.empty()) {
          fromFallback = true;
          for (auto& w : r.E.written()) {
            if (w.size < 4) continue;
            for (auto& p : pieces(r.bytes(w.va, std::min<size_t>(w.size + 2, 0x4000)), 4))
              if (readable(p.text) == 2) take(p);
            if (got.size() >= 4) break;
          }
        }
        bool any = false;
        std::vector<std::string> src;
        std::vector<HiddenString> here;
        if (!got.empty()) src = r.readText();
        for (auto& p : got) {
          const int z = readable(p.text);
          if (!z) continue;
          if (!computed(p.text, src)) { copies++; continue; }
          any = true;
          HiddenString h;
          h.kind = HiddenString::Decoded, h.text = p.text, h.wide = p.wide, h.at = s.use->at, h.func = P.funcs[s.caller].va, h.decoder = f.va;
          here.push_back(std::move(h));
        }
        dropParts(here);
        for (auto& h : here) {
          readable(h.text) == 2 && h.text.size() >= 6 ? good++ : weak++;
          if (fromFallback) fallbackHits++;
          distinct.insert(h.text);
          if (h.text.size() > info.sample.size() && info.sample.size() < 12) info.sample = h.text;
          found.push_back(std::move(h));
        }
        info.solved += any;
      }
      if (progress) say(0.1f + 0.5f * (float)++done / (float)cand.size(), "Şifreli metinler çözülüyor");
      // Metin kopyalayan sıradan fonksiyonlar elenir
      if (!good && weak < 3) return;
      if (copies > (good + weak) * 2) return;
      // Birçok farklı çağrıda hep aynı genel bellek yazısı (örn. PRNG durumu): metin çözücü değil
      if (tried >= 3 && distinct.size() <= 1 && fallbackHits >= (good + weak)) return;
      std::lock_guard g(m);
      R.decoders.push_back(info);
      for (auto& h : found) R.strings.push_back(std::move(h));
    });
  }

  // 2. Fonksiyonun içinde çözülenler: fonksiyon baştan yürütülür, çağrılara verilen metinlere bakılır
  void inlined() {
    std::set<u64> done;
    for (auto& d : R.decoders) done.insert(d.func);
    std::vector<u32> cand;
    for (size_t i = 0; i < P.funcs.size(); i++) {
      const Function& f = P.funcs[i];
      const FuncInfo& r = M.info[i];
      if (f.library || f.helper || f.thunk || f.ehOwner || f.insns > 20000 || done.count(f.va)) continue;
      if (r.kind == FuncKind::Library || r.kind == FuncKind::Startup || r.kind == FuncKind::Empty) continue;
      bool go = r.loops || !r.builtStrings.empty();
      if (!go)
        for (auto& e : M.out((u32)i)) go |= M.info[e.to].xorLoop;
      if (go || mixes(f)) cand.push_back((u32)i);
    }
    std::mutex m;
    std::atomic<size_t> n{0};
    parallelFor(cand.size(), [&](size_t q) {
      if (stopped()) return;
      const Function& f = P.funcs[cand[q]];
      const Signature& sig = S.of(f.va);
      Runner r(P, stubs);
      r.skipApis = true;
      std::vector<HiddenString> found;
      std::vector<u64> place;  // bellekte bulunanların emülatördeki adresi
      std::set<std::string> seen;
      std::unordered_map<u64, size_t> grown;  // tampon -> found sırası: döngüde büyüyen metnin yalnız son hâli kalır
      auto add = [&](const Piece& p, u64 at, u64 buf) {
        if (readable(p.text) < 2 || p.text.size() < 5 || plain.count(p.text) || seen.count(p.text)) return;
        seen.insert(p.text);
        if (auto it = grown.find(buf); it != grown.end() && p.text.starts_with(found[it->second].text)) {
          found[it->second].text = p.text, found[it->second].at = at;
          return;
        }
        grown[buf] = found.size();
        HiddenString h;
        h.kind = HiddenString::Inline, h.text = p.text, h.wide = p.wide, h.at = at, h.func = f.va;
        found.push_back(std::move(h)), place.push_back(at == f.va ? buf : 0);
      };
      int apis = 0;
      u64 own = 0;  // bu fonksiyonun yaptığı son çağrının dönüş adresi
      r.onCall = [&](u64, i32 imp) {
        const u64 ret = r.E.x64() ? r.E.get<u64>(r.E.reg[RSP]) : r.E.get<u32>(r.E.reg[RSP]);
        if (imp >= 0 && ++apis > 400) r.E.interrupt();
        // Yalnız bu fonksiyonun kendi çağrıları
        if (P.functionContaining(ret) != (int)cand[q]) return;
        own = ret;
        if (!r.E.watch.empty()) return;
        for (int i = 0; i < 5; i++) {
          const u64 a = r.E.arg(i);
          if (a > 0xFFFF && r.E.mapped(a) && r.E.wasWritten(a, 3))
            if (auto p = r.textAt(a)) add(*p, callBefore(ret), a);
        }
      };
      auto go = [&] {
        std::vector<u64> args;
        for (auto& p : sig.params) args.push_back(p.size && p.size < r.E.ptr() ? 0 : r.E.alloc(0x1000));
        r.E.clearWritten();
        apis = 0, own = 0;
        r.call(f.va, sig, args, 400000);
        insns += r.E.count;
      };
      go();
      for (auto& w : r.E.written(true)) {
        if (w.size < 5) continue;
        const std::vector<u8> b = r.bytes(w.va, std::min<size_t>(w.size + 2, 0x4000));
        for (auto& p : pieces(b, 5))
          if ((p.ended || p.text.size() >= 8) && !amidNoise(b, p)) add(p, f.va, w.va + p.at);
      }
      if (!found.empty()) {
        const std::vector<std::string> src = r.readText();
        size_t k = 0;
        for (size_t i = 0; i < found.size(); i++)
          if (computed(found[i].text, src)) {
            if (k != i) found[k] = std::move(found[i]), place[k] = place[i];
            k++;
          }
        found.resize(k), place.resize(k);
      }
      // Bellekte bulunanları hangi komut yazmış? Yürütme her seferinde aynı olduğu için bir kez daha izlenerek bakılır.
      for (u64 a : place)
        if (a) r.E.watch.push_back(a);
      if (!r.E.watch.empty()) {
        std::sort(r.E.watch.begin(), r.E.watch.end());
        std::vector<std::pair<u64, u64>> who(r.E.watch.size());  // bu fonksiyondaki komut, yazan fonksiyon
        std::vector<u8> imm(who.size(), 0);  // yazan komutun değeri kodun içinde: çözülmüyor, yığında kuruluyor
        r.E.onWatch = [&](Emulator& e, size_t i) {
          const u64 end = r.stubFrom ? r.stubFrom : e.ip;
          const int w = P.functionContaining(end - 1);
          Insn in;
          imm[i] = !r.stubFrom && P.decode(before(end), in) && in.mn == I_mov && in.op[1].isImm();
          if (w >= 0) who[i] = {w == (int)cand[q] ? before(end) : own ? callBefore(own) : 0, P.funcs[(size_t)w].va};
        };
        r.E.resetMemory(), r.E.resetCpu();
        go();
        for (size_t i = 0; i < found.size(); i++) {
          if (!place[i]) continue;
          auto& [at, by] = who[(size_t)(std::lower_bound(r.E.watch.begin(), r.E.watch.end(), place[i]) - r.E.watch.begin())];
          if (at) found[i].at = at;
          if (by && by != f.va) found[i].decoder = by;
          else if (at && imm[(size_t)(std::lower_bound(r.E.watch.begin(), r.E.watch.end(), place[i]) - r.E.watch.begin())])
            found[i].kind = HiddenString::Built, found[i].weak = !letterByLetter(f.va, at, found[i].text.size());
        }
      }
      dropCipher(found), dropParts(found);
      if (progress) say(0.6f + 0.25f * (float)++n / (float)cand.size(), "Yerinde çözülen metinler aranıyor");
      if (found.empty()) return;
      std::lock_guard g(m);
      for (auto& h : found) R.strings.push_back(std::move(h));
    });
  }

  // Metin yığına tek tek karakterlerle mi yazılıyor? Derleyici kopyalarken 4-16 baytlık parçalar kullanır.
  bool letterByLetter(u64 func, u64 at, size_t len) const {
    const Function* f = P.functionAt(func);
    const int b = f ? f->blockAt(at) : -1;
    if (b < 0) return false;
    Insn in;
    size_t n = 0, seen = 0;
    for (u64 a = f->blocks[(size_t)b].start; a < f->blocks[(size_t)b].end && P.decode(a, in); a = in.next())
      if (in.mn == I_mov && in.op[0].isMem() && in.op[0].size <= 2 && in.op[1].isImm() && (u64)(in.op[1].imm & 0xFFFF) - 0x20 < 0x5F && ++seen) n++;
    return n >= 4 && n * 2 >= std::min<size_t>(len, 40);
  }

  // Metnin parçaları komutların ya da okudukları verinin içinde açıkça duruyor mu? Durmuyorsa hesaplanmıştır.
  bool visible(u64 func, u64 at, const std::string& t) const {
    const Function* f = P.functionAt(func);
    const int k = f ? f->blockAt(at) : -1;
    if (k < 0) return true;
    std::string all;
    Insn in;
    for (size_t b = (size_t)std::max(0, k - 2); b <= (size_t)k; b++)
      for (u64 a = f->blocks[b].start; a < f->blocks[b].end && P.decode(a, in); a = in.next())
        for (int i = 0; i < in.nops; i++) {
          const Operand& o = in.op[i];
          if (o.isImm()) all.append((const char*)&o.imm, std::max<size_t>(o.size, 4)), all += '\xFF';
          else if (const u64 m = o.isMem() ? o.absMem() : 0)
            if (const u8* p = I.at(m, 32)) all.append((const char*)p, 32), all += '\xFF';
        }
    const size_t n = std::min<size_t>(4, t.size());
    std::string wide;
    for (size_t i = 0; i < n; i++) wide += t[i], wide += '\0';
    return all.find(t.substr(0, n)) != all.npos || all.find(wide.substr(0, 4)) != all.npos;
  }

  // 3. Decompiler'ın gördüğü yığın metinleri
  void built() {
    std::map<std::pair<u64, std::string>, size_t> have;
    for (size_t i = 0; i < R.strings.size(); i++) have[{R.strings[i].func, R.strings[i].text}] = i;
    for (size_t i = 0; i < M.info.size(); i++) {
      if (P.funcs[i].library) continue;
      for (auto& [at, t] : M.info[i].builtStrings) {
        if (t.size() < 4 || readable(t) < 1) continue;
        // Yürütmede yeri bulunamamış olabilir
        if (auto it = have.find({P.funcs[i].va, t}); it != have.end()) {
          HiddenString& h = R.strings[it->second];
          if (h.kind == HiddenString::Inline && (letterByLetter(h.func, at, t.size()) || visible(h.func, at, t))) h.kind = HiddenString::Built, h.weak = !letterByLetter(h.func, at, t.size());
          if (h.at == h.func) h.at = at;
          continue;
        }
        HiddenString h;
        h.kind = HiddenString::Built, h.text = t, h.at = at, h.func = P.funcs[i].va;
        if (!letterByLetter(h.func, at, t.size())) visible(h.func, at, t) ? (void)(h.weak = true) : (void)(h.kind = HiddenString::Inline);
        h.weak |= plain.count(t) != 0;
        R.strings.push_back(std::move(h));
      }
    }
  }

  // 4. Dosyada xor'lanmış duran veriler ve gömülü EXE'ler
  void blobs() {
    const std::vector<u8>& d = I.file.empty() ? I.mem : I.file;
    auto vaOf = [&](size_t off) -> u64 {
      if (I.file.empty()) return I.base + off;
      for (auto& s : I.sections)
        if (off >= s.rawOff && off < (size_t)s.rawOff + s.rawSize) return I.base + s.rva + (off - s.rawOff);
      return 0;
    };
    auto embed = [&](size_t at, const std::string& key, std::vector<u8> data) {
      if (at && R.files.size() < 64 && std::none_of(R.files.begin(), R.files.end(), [&](auto& e) { return at >= e.offset && at < e.offset + e.data.size(); }))
        R.files.push_back({at, vaOf(at), key, std::move(data)});
    };
    for (size_t i = 0x200; i + 0x200 < d.size(); i++) {  // açık duranlar
      if (d[i] != 'M') continue;
      const u8* p = (const u8*)std::memchr(&d[i], 'M', d.size() - i - 0x200);
      if (!p) break;
      i = (size_t)(p - d.data());
      if (d[i + 1] != 'Z') continue;
      if (const size_t n = peSize({&d[i], d.size() - i})) embed(i, "", std::vector<u8>(d.begin() + (ptrdiff_t)i, d.begin() + (ptrdiff_t)(i + n))), i += n - 1;
    }
    for (auto& h : xorScan(d)) {
      std::vector<u8> key;
      for (size_t i = 0; i + 1 < h.key.size(); i += 2) key.push_back((u8)strtoul(h.key.substr(i, 2).c_str(), nullptr, 16));
      if (h.text.text.find("This program") != std::string::npos) {
        // DOS iletisinden geriye doğru MZ başlığı
        bool hit = false;
        for (size_t back = 0x2E; back <= 0x120 && back <= h.at && !hit; back++) {
          const size_t s = h.at - back;
          auto dec = [&](size_t i) { return (u8)(d[i] ^ key[(i + key.size() * 0x10000 - h.at % key.size()) % key.size()]); };
          if (dec(s) != 'M' || dec(s + 1) != 'Z') continue;
          std::vector<u8> x(std::min<size_t>(d.size() - s, 0x4000000));
          for (size_t i = 0; i < x.size(); i++) x[i] = dec(s + i);
          if (const size_t n = peSize(x)) x.resize(n), embed(s, h.key, std::move(x)), hit = true;
        }
        if (hit) continue;
      }
      HiddenString s;
      s.kind = HiddenString::Blob, s.text = h.text.text, s.wide = h.text.wide, s.at = vaOf(h.at), s.key = h.key;
      bool inside = false;
      for (auto& e : R.files) inside |= h.at >= e.offset && h.at < e.offset + e.data.size();
      if (!inside && readable(s.text)) R.strings.push_back(std::move(s));
    }
  }

  // 5. Kodda sayı olarak duran API adları
  void hashes() {
    std::map<u32, std::vector<u64>> consts;
    std::vector<std::vector<std::pair<u32, u64>>> found(P.funcs.size());
    parallelFor(P.funcs.size(), [&](size_t i) {
      const Function& f = P.funcs[i];
      if (f.library || f.helper || f.thunk) return;
      Insn in;
      for (auto& b : f.blocks)
        for (u64 a = b.start; a < b.end && P.decode(a, in); a = in.next())
          for (int k = 0; k < in.nops; k++) {
            const Operand& o = in.op[k];
            if (!o.isImm() || in.opsz < 4) continue;
            const u32 v = (u32)o.imm;
            if (v < 0x10000 || v > 0xFFFF0000 || I.contains(v) || (o.imm >> 32 && o.imm >> 32 != -1)) continue;
            found[i].push_back({v, a});
          }
    });
    for (auto& v : found)
      for (auto& [c, a] : v) consts[c].push_back(a);
    if (consts.empty()) return;
    static const HashTable T;
    std::map<u32, std::map<u32, u32>> hit;  // yöntem -> sayı -> ad
    for (auto& [c, at] : consts)
      for (auto it = std::lower_bound(T.rows.begin(), T.rows.end(), c, [](const HashTable::Row& r, u32 k) { return r.h < k; }); it != T.rows.end() && it->h == c; ++it) hit[it->id >> 16].try_emplace(c, it->id & 0xFFFF);
    // Rastlantı elenir: aynı yöntemle en az iki sayı tanınmalı; ya aynı fonksiyonda dururlar ya da üçten çokturlar,
    // ve çoğu programlarda gerçekten kullanılan API'lerdir (veritabanındaki binlerce ad arasında rastlantı kaçınılmaz)
    auto common = [&](u32 id) {
      CallUse u;
      u.name = T.names[id];
      return T.names[id].ends_with(".dll") || !describeCall(P, u).text.empty();
    };
    std::vector<std::pair<size_t, u32>> order;
    for (auto& [a, v] : hit) {
      if (v.size() < 2) continue;
      size_t good = 0;
      std::map<int, std::set<u32>> per;
      size_t most = 0;
      for (auto& [c, id] : v) {
        if (!common(id)) continue;
        good++;
        for (u64 at : consts[c]) {
          auto& s = per[P.functionContaining(at)];
          s.insert(c), most = std::max(most, s.size());
        }
      }
      if (good * 2 >= v.size() && (most >= 2 || good >= 3)) order.push_back({v.size(), a});
    }
    std::sort(order.rbegin(), order.rend());
    std::set<u32> used;
    for (auto& [n, a] : order) {
      size_t fresh = 0;
      for (auto& [c, id] : hit[a]) fresh += !used.count(c);
      if (fresh < 2) continue;
      for (auto& [c, id] : hit[a]) {
        if (!used.insert(c).second) continue;
        for (u64 at : consts[c]) {
          const int f = P.functionContaining(at);
          R.hashes.push_back({at, f < 0 ? 0 : P.funcs[(size_t)f].va, c, T.names[id], T.algos[a]});
        }
      }
    }
    // Programın kendi özet fonksiyonu: bütün adlarla çalıştırılıp koddaki sayılarla karşılaştırılır
    std::vector<u32> own;
    for (size_t i = 0; i < P.funcs.size(); i++) {
      const Function& f = P.funcs[i];
      const FuncInfo& r = M.info[i];
      const Signature& s = S.of(f.va);
      if (f.library || f.helper || f.thunk || !r.loops || f.insns > 600 || !r.tags.empty() || s.retSize != 4 || s.params.empty() || s.params.size() > 2 || s.params[0].isFloat || s.params[0].size != I.ptrSize()) continue;
      own.push_back((u32)i);
    }
    std::mutex m;
    parallelFor(own.size(), [&](size_t q) {
      if (stopped()) return;
      const Function& f = P.funcs[own[q]];
      const Signature& s = S.of(f.va);
      Runner r(P, stubs);
      const u64 buf = r.E.alloc(0x200);
      auto run = [&](const std::string& n, bool wide, u32& out) {
        r.E.resetCpu();
        const std::string z = n + '\0';
        const std::wstring w = toWide(z);
        wide ? r.E.write(buf, w.data(), w.size() * 2) : r.E.write(buf, z.data(), z.size());
        const std::vector<u64> a = s.params.size() > 1 ? std::vector<u64>{buf, n.size()} : std::vector<u64>{buf};
        const bool ok = r.call(f.va, s, a, 20000) == Emulator::Stop::Return;
        insns += r.E.count;
        out = (u32)r.E.reg[RAX];
        return ok;
      };
      for (bool wide : {false, true}) {
        u32 a = 0, b = 0, c = 0, d = 0;
        if (!run("LoadLibraryA", wide, a) || !run("GetProcAddress", wide, b) || !run("LoadLibraryA", wide, c) || !run("LoadLibraryB", wide, d)) return;
        if (a != c || a == b || a == d || (a < 0x10000 && b < 0x10000)) continue;
        std::vector<std::pair<u32, u32>> got;  // sayı, ad
        for (u32 i = 0; i < T.names.size(); i++) {
          u32 h = 0;
          if (!run(T.names[i], wide, h)) break;
          if (consts.count(h)) got.push_back({h, i});
        }
        if (got.empty()) continue;
        std::lock_guard g(m);
        for (auto& [h, i] : got) {
          if (used.count(h)) continue;
          for (u64 at : consts[h]) {
            const int k = P.functionContaining(at);
            R.hashes.push_back({at, k < 0 ? 0 : P.funcs[(size_t)k].va, h, T.names[i], "programın kendi özeti: " + P.functionName(f)});
          }
        }
        return;
      }
    });
    std::sort(R.hashes.begin(), R.hashes.end(), [](auto& a, auto& b) { return std::tie(a.at, a.name) < std::tie(b.at, b.name); });
  }

  void run() {
    for (auto& s : P.strings) plain.insert(s.text);
    say(0.05f, "Şifreli metinler çözülüyor");
    decoders();
    if (stopped()) return;
    inlined();
    if (stopped()) return;
    built();
    say(0.87f, "Xor'lanmış veriler aranıyor");
    blobs();
    if (stopped()) return;
    say(0.93f, "API özetleri aranıyor");
    hashes();
    // Çözücünün içinde görülen ara metinler yinelenmesin
    std::set<std::pair<u64, std::string>> seen;
    std::sort(R.strings.begin(), R.strings.end(), [](auto& a, auto& b) { return std::tie(a.at, a.kind, a.text) < std::tie(b.at, b.kind, b.text); });
    std::erase_if(R.strings, [&](const HiddenString& h) { return !seen.insert({h.at, h.text}).second; });
    // Ortak bir yardımcının açtığı metin, onu çağıran her fonksiyonda değil, bir kez yazılır
    std::map<std::string, std::pair<bool, std::set<u64>>> inl;  // metin -> kendisi açan var mı, açan fonksiyonlar
    for (auto& h : R.strings)
      if (h.kind != HiddenString::Blob) inl[h.text].first |= h.kind != HiddenString::Inline || !h.decoder;
    std::erase_if(R.strings, [&](HiddenString& h) {
      if (h.kind != HiddenString::Inline || !h.decoder) return false;
      auto& [self, by] = inl[h.text];
      return self || !by.insert(h.decoder).second;
    });
    // Aynı fonksiyonda hem yürütmede hem decompiler'da görülen metnin yarım hâlleri
    std::map<u64, std::vector<HiddenString>> per;
    for (auto& h : R.strings)
      if (h.kind == HiddenString::Inline || h.kind == HiddenString::Built) per[h.func].push_back(std::move(h));
    std::erase_if(R.strings, [](const HiddenString& h) { return h.kind == HiddenString::Inline || h.kind == HiddenString::Built; });
    for (auto& [fn, v] : per) {
      dropParts(v);
      for (auto& h : v) R.strings.push_back(std::move(h));
    }
    std::sort(R.strings.begin(), R.strings.end(), [](auto& a, auto& b) { return std::tie(a.at, a.kind, a.text) < std::tie(b.at, b.kind, b.text); });
    // Çözücünün verdiği metin, onu kullanan fonksiyonlarda ya da ham veride bir kez daha yazılmaz
    std::set<std::string> known;
    for (auto& h : R.strings)
      if (h.kind == HiddenString::Decoded) known.insert(h.text);
    std::erase_if(R.strings, [&](const HiddenString& h) { return h.kind == HiddenString::Inline && known.count(h.text); });
    for (auto& h : R.strings)
      if (h.kind != HiddenString::Blob) known.insert(h.text);
    std::erase_if(R.strings, [&](const HiddenString& h) { return h.kind == HiddenString::Blob && known.count(h.text); });
    std::sort(R.decoders.begin(), R.decoders.end(), [](auto& a, auto& b) { return a.solved > b.solved; });
    R.insns = insns;
  }
};
}  // namespace

std::unique_ptr<Secrets> Secrets::build(const Program& p, const Signatures& s, const FunctionMap& m, const Program::Progress& progress, const std::atomic<bool>* cancel) {
  auto r = std::make_unique<Secrets>();
  Finder f(p, s, m, *r, progress, cancel);
  f.run();
  if (cancel && *cancel) return nullptr;
  return r;
}

std::unordered_map<u64, std::string> Secrets::notes() const {
  std::unordered_map<u64, std::string> r;
  auto add = [&](u64 at, const std::string& t) {
    std::string& s = r[at];
    if (s.find(t) == s.npos && s.size() < 300) s += (s.empty() ? "" : ", ") + t;
  };
  for (auto& h : strings)
    if (h.kind != HiddenString::Blob && h.at != h.func) add(h.at, (h.wide ? "L\"" : "\"") + cEscape(h.text) + "\"");
  for (auto& h : hashes) add(h.at, h.name);
  return r;
}

}  // namespace nester
