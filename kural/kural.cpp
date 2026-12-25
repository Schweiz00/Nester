// Detect It Easy kurallarını çalıştırır. Kurallar JavaScript; sordukları PE bilgilerini buradaki işlevler verir.
// İncelenen dosya güvenilmezdir: her okuma sınır denetimli, betiğin süresi ve belleği sınırlı.
#include <windows.h>
#include <bcrypt.h>

#include <chrono>
#include <cmath>
#include <mutex>

#include "imza.h"
#include "nester/rules.h"
#include "nester/x86.h"
#include "pe.h"
extern "C" {
#include "quickjs.h"
}

namespace nester::kural {
namespace {

using Clock = std::chrono::steady_clock;
constexpr double kLimit = 8;  // saniye

struct Rule {
  std::string name, text;
  int priority = 0;
};
struct Rules {
  std::map<std::string, std::string, std::less<>> scripts;  // "_init", "PE/_init", "zlib" ...
  std::vector<Rule> pe;
  std::string err;
};

// kurallar.dat: her betik için ad boyu, metin boyu (u32), ad, metin
const Rules& rules() {
  static const Rules r = [] {
    Rules v;
    std::vector<u8> f;
    if (!readFile(moduleDir() + L"\\data\\kurallar.dat", f, v.err)) return v;
    for (size_t p = 0; p + 8 <= f.size();) {
      u32 a = 0, b = 0;
      std::memcpy(&a, &f[p], 4), std::memcpy(&b, &f[p + 4], 4), p += 8;
      if (a > f.size() - p || b > f.size() - p - a) return v.err = "data\\kurallar.dat bozuk", v;
      std::string name((const char*)&f[p], a), text((const char*)f.data() + p + a, b);
      p += (size_t)a + b;
      if (!name.starts_with("PE/") || !name.ends_with(".sg")) {
        v.scripts.emplace(std::move(name), std::move(text));
        continue;
      }
      Rule x{name.substr(3, name.size() - 6), std::move(text), 4};
      if (const size_t d = x.name.rfind('.'); d != std::string::npos && d + 1 < x.name.size() && x.name.find_first_not_of("0123456789", d + 1) == std::string::npos)
        x.priority = atoi(x.name.c_str() + d + 1), x.name.resize(d);
      v.pe.push_back(std::move(x));
    }
    std::stable_sort(v.pe.begin(), v.pe.end(), [](const Rule& a, const Rule& b) { return a.priority != b.priority ? a.priority < b.priority : a.name < b.name; });
    if (v.pe.empty()) v.err = "data\\kurallar.dat boş";
    return v;
  }();
  return r;
}

struct Host {
  Clock::time_point start = Clock::now();  // önce: ayrıştırma da süreye girsin
  Pe pe;
  Net net;
  Places places;
  const std::atomic<bool>* cancel;
  RuleRun& out;
  bool stopAll = false;
  std::unordered_map<std::string, Pattern> patterns;

  Host(const Image& I, const std::atomic<bool>* c, RuleRun& o) : pe(I), net(readNet(I)), cancel(c), out(o) {
    places.toFile = [this](u64 va) { return va >= pe.I.base ? pe.toOffset(va - pe.I.base) : -1; };
    places.toVa = [this](i64 at) { const i64 r = pe.toRva(at); return r < 0 ? -1 : (i64)pe.I.base + r; };
  }
  double elapsed() const { return std::chrono::duration<double>(Clock::now() - start).count(); }
  bool expired() {
    if (!stopAll && ((cancel && cancel->load(std::memory_order_relaxed)) || elapsed() > kLimit)) stopAll = out.cut = true;
    return stopAll;
  }
  const Pattern& pattern(const std::string& s) {
    auto [it, fresh] = patterns.try_emplace(s);
    if (fresh) it->second = parsePattern(s);
    return it->second;
  }
  bool match(const std::string& s, i64 at) {
    const Pattern& p = pattern(s);
    return p.ok && at >= 0 && (u64)at < pe.d.size() && matchPattern(p, pe.d, at, places);
  }
  i64 find(i64 at, i64 size, const std::string& s) {
    const Pattern& p = pattern(s);
    const i64 all = (i64)pe.d.size();
    if (!p.ok || at < 0 || at >= all) return -1;
    if (size < 0 || size > all - at) size = all - at;
    return findPattern(p, pe.d, at, size, places, [this] { return expired(); });
  }
};

struct Args {
  JSContext* c;
  Host& h;
  int n;
  JSValueConst* v;
  bool has(int k) const { return k < n && !JS_IsUndefined(v[k]); }
  i64 num(int k, i64 other = 0) const {
    double x = 0;
    if (!has(k) || JS_ToFloat64(c, &x, v[k])) return other;
    return std::isfinite(x) ? x >= 9.2e18 ? INT64_MAX : x <= -9.2e18 ? INT64_MIN : (i64)x : 0;
  }
  u64 big(int k) const {
    double x = 0;
    if (!has(k) || JS_ToFloat64(c, &x, v[k]) || !std::isfinite(x)) return 0;
    return x >= 18446744073709551615.0 ? ~0ull : x < 0 ? (u64)(i64)std::max(x, -9.2e18) : (u64)x;
  }
  bool flag(int k) const { return has(k) && JS_ToBool(c, v[k]) > 0; }
  std::string str(int k) const {
    std::string s;
    size_t len = 0;
    if (has(k))
      if (const char* p = JS_ToCStringLen(c, &len, v[k])) s.assign(p, len), JS_FreeCString(c, p);
    return s;
  }
  JSValue operator()(std::string_view s) const { return JS_NewStringLen(c, s.data(), s.size()); }
  JSValue operator()(const std::string& s) const { return (*this)(std::string_view(s)); }
  JSValue operator()(const char* s) const { return JS_NewString(c, s); }
  JSValue operator()(bool b) const { return JS_NewBool(c, b); }
  template <class T>
    requires(std::is_arithmetic_v<T> && !std::is_same_v<T, bool>)
  JSValue operator()(T x) const { return JS_NewNumber(c, (double)x); }
};
using Fn = JSValue (*)(const Args&);
struct Entry {
  const char* name;
  Fn fn;
};

std::string upper(std::string s) {
  for (char& c : s) if (c >= 'a' && c <= 'z') c -= 32;
  return s;
}
bool same(const std::string& a, const std::string& b) { return upper(a) == upper(b); }

std::string hexOf(std::span<const u8> d) {
  std::string s;
  for (const u8 b : d) s += "0123456789ABCDEF"[b >> 4], s += "0123456789ABCDEF"[b & 15];
  return s;
}
std::span<const u8> part(const Pe& p, i64 at, i64 n) {
  if (at < 0 || (u64)at >= p.d.size()) return {};
  const size_t most = p.d.size() - (size_t)at;
  return p.d.subspan((size_t)at, n < 0 ? most : std::min((size_t)n, most));
}
std::string md5Of(std::span<const u8> d) {
  u8 h[16]{};
  if (BCryptHash(BCRYPT_MD5_ALG_HANDLE, nullptr, 0, (PUCHAR)d.data(), (ULONG)std::min<size_t>(d.size(), ULONG_MAX), h, 16)) return {};
  std::string s;
  for (const u8 b : h) s += std::format("{:02x}", b);
  return s;
}
std::string versionValue(const Image& I, const std::string& key) {
  for (auto& [k, v] : I.version) if (k == key) return v;
  return {};
}
bool decodeAt(const Host& h, u64 va, x86::Insn& in) {
  const size_t n = h.pe.I.available(va);
  return n && x86::decode(h.pe.I.at(va), std::min<size_t>(n, 16), va, h.pe.I.x64, in);
}
const Pe::Sec* sec(const Args& a) {
  const i64 k = a.num(0);
  return k >= 0 && (u64)k < a.h.pe.sections.size() ? &a.h.pe.sections[(size_t)k] : nullptr;
}
const Pe::Res* res(const Args& a) {
  const i64 k = a.num(0);
  return k >= 0 && (u64)k < a.h.pe.resources.size() ? &a.h.pe.resources[(size_t)k] : nullptr;
}
JSValue dirSection(const Args& a, int dir) {
  const u32 rva = a.h.pe.I.directory(dir).first;
  return a(rva ? a.h.pe.sectionOf(rva) : -1);
}
JSValue header(const Args& a, bool optional) {
  struct Field { const char* name; int at, size; };
  static const Field file[] = {{"Machine", 4, 2}, {"NumberOfSections", 6, 2}, {"TimeDateStamp", 8, 4}, {"PointerToSymbolTable", 12, 4}, {"NumberOfSymbols", 16, 4}, {"SizeOfOptionalHeader", 20, 2}, {"Characteristics", 22, 2}};
  static const Field opt[] = {{"Magic", 0, 2}, {"MajorLinkerVersion", 2, 1}, {"MinorLinkerVersion", 3, 1}, {"SizeOfCode", 4, 4}, {"SizeOfInitializedData", 8, 4}, {"SizeOfUninitializedData", 12, 4},
      {"AddressOfEntryPoint", 16, 4}, {"BaseOfCode", 20, 4}, {"BaseOfData", 24, 4}, {"SectionAlignment", 32, 4}, {"FileAlignment", 36, 4}, {"MajorOperatingSystemVersion", 40, 2},
      {"MinorOperatingSystemVersion", 42, 2}, {"MajorImageVersion", 44, 2}, {"MinorImageVersion", 46, 2}, {"MajorSubsystemVersion", 48, 2}, {"MinorSubsystemVersion", 50, 2},
      {"Win32VersionValue", 52, 4}, {"SizeOfImage", 56, 4}, {"SizeOfHeaders", 60, 4}, {"CheckSum", 64, 4}, {"Subsystem", 68, 2}, {"DllCharacteristics", 70, 2}};
  const std::string s = a.str(0);
  const Pe& p = a.h.pe;
  if (optional && s == "ImageBase") return a(p.I.base);
  if (optional && s == "BaseOfData" && p.I.x64) return a(0);
  for (auto& f : optional ? std::span<const Field>(opt) : std::span<const Field>(file))
    if (s == f.name) return a(p.num((i64)(optional ? p.opt : p.nt) + f.at, f.size));
  return a(0);
}
JSValue eval(JSContext* c, const std::string& text, const char* name) { return JS_Eval(c, text.c_str(), text.size(), name, JS_EVAL_TYPE_GLOBAL); }

#define F(name) {#name, [](const Args& a) -> JSValue
#pragma warning(disable : 4100)  // her işlev değişkenlerini kullanmıyor
#define PE a.h.pe
#define IMG a.h.pe.I
const Entry kGlobal[] = {
    F(includeScript) {
      const std::string s = a.str(0);
      const auto it = rules().scripts.find(s);
      return it == rules().scripts.end() ? JS_ThrowReferenceError(a.c, "%s yok", s.c_str()) : eval(a.c, it->second, s.c_str());
    }},
    F(_log) { return JS_UNDEFINED; }},
    F(_setResult) {
      RuleHit r{a.str(0), a.str(1), a.str(2), a.str(3)};
      if (r.type.starts_with('~')) r.guess = true, r.type.erase(0, 1);
      if (a.h.out.hits.size() < 256) a.h.out.hits.push_back(std::move(r));
      return JS_UNDEFINED;
    }},
    F(_isResultPresent) {
      const std::string t = a.str(0), n = a.str(1);
      return a(std::any_of(a.h.out.hits.begin(), a.h.out.hits.end(), [&](const RuleHit& r) { return same(r.type, t) && same(r.name, n); }));
    }},
    F(_getNumberOfResults) {
      const std::string t = a.str(0);
      return a(std::count_if(a.h.out.hits.begin(), a.h.out.hits.end(), [&](const RuleHit& r) { return t.empty() || same(r.type, t); }));
    }},
    F(_removeResult) {
      const std::string t = a.str(0), n = a.str(1);
      std::erase_if(a.h.out.hits, [&](const RuleHit& r) { return same(r.type, t) && same(r.name, n); });
      return JS_UNDEFINED;
    }},
    F(_isStop) { return a(a.h.expired()); }},
    F(_encodingList) { return JS_UNDEFINED; }},
    F(_isConsoleMode) { return a(false); }},
    F(_isLiteMode) { return a(false); }},
    F(_isGuiMode) { return a(false); }},
    F(_isLibraryMode) { return a(true); }},
    F(_breakScan) { a.h.stopAll = true; return JS_UNDEFINED; }},
    F(_getEngineVersion) { return a("3.20"); }},
    F(_getOS) { return a("Windows"); }},
    F(_getQtVersion) { return a("6.0"); }},
};
const Entry kUtil[] = {
    F(shlu64) { const u64 n = a.big(1); return a(n > 63 ? 0ull : a.big(0) << n); }},
    F(shru64) { const u64 n = a.big(1); return a(n > 63 ? 0ull : a.big(0) >> n); }},
    F(shl64) { const u64 n = a.big(1); return a(n > 63 ? 0 : (i64)((u64)a.num(0) << n)); }},
    F(shr64) { return a(a.num(0) >> std::min<u64>(a.big(1), 63)); }},
    F(divu64) { const u64 n = a.big(1); return a(n ? a.big(0) / n : 0ull); }},
    F(div64) { const i64 n = a.num(1), v = a.num(0); return a(!n || (n == -1 && v == INT64_MIN) ? 0 : v / n); }},
    F(secondsToTimeStr) { const i64 s = a.num(0); return a(std::format("{:02}:{:02}:{:02}", s / 3600, s / 60 % 60, s % 60)); }},
};
const Entry kPe[] = {
    // Okuma
    F(getSize) { return a(PE.d.size()); }},
    F(readByte) { return a(PE.num(a.num(0), 1)); }},
    F(readSByte) { return a((i8)PE.num(a.num(0), 1)); }},
    F(readWord) { return a(PE.num(a.num(0), 2)); }},
    F(readSWord) { return a((i16)PE.num(a.num(0), 2)); }},
    F(readDword) { return a(PE.num(a.num(0), 4)); }},
    F(readSDword) { return a((i32)PE.num(a.num(0), 4)); }},
    F(readQword) { return a(PE.num(a.num(0), 8)); }},
    F(read_uint8) { return a(PE.num(a.num(0), 1)); }},
    F(read_int8) { return a((i8)PE.num(a.num(0), 1)); }},
    F(read_uint16) { return a(PE.num(a.num(0), 2, a.flag(1))); }},
    F(read_int16) { return a((i16)PE.num(a.num(0), 2, a.flag(1))); }},
    F(read_uint32) { return a(PE.num(a.num(0), 4, a.flag(1))); }},
    F(read_int32) { return a((i32)PE.num(a.num(0), 4, a.flag(1))); }},
    F(read_uint64) { return a(PE.num(a.num(0), 8, a.flag(1))); }},
    F(read_int64) { return a((i64)PE.num(a.num(0), 8, a.flag(1))); }},
    F(getString) { return a(PE.text(a.num(0), a.num(1, 50))); }},
    F(read_ansiString) { return a(PE.text(a.num(0), a.num(1, 50))); }},
    F(read_unicodeString) {
      std::wstring w;
      const i64 at = a.num(0), n = std::min<i64>(a.num(1, 50), 0xFFFF);
      for (i64 k = 0; k < n; k++) {
        const wchar_t c = (wchar_t)PE.num(at + k * 2, 2, a.flag(2));
        if (!c) break;
        w += c;
      }
      return a(toUtf8(w));
    }},
    F(readBytes) {
      const JSValue r = JS_NewArray(a.c);
      u32 k = 0;
      for (const u8 b : part(PE, a.num(0), std::clamp<i64>(a.num(1), 0, 0x100000))) JS_SetPropertyUint32(a.c, r, k++, JS_NewInt32(a.c, !b && a.flag(2) ? 0x20 : b));
      return r;
    }},
    F(cleanString) {
      std::wstring r;
      for (const wchar_t c : toWide(a.str(0)))
        if (iswalnum(c) || (iswpunct(c) && !wcschr(L"$+<=>^`|~", c))) r += c;
      return a(toUtf8(r));
    }},
    // Arama
    F(compare) { return a(a.h.match(a.str(0), a.num(1))); }},
    F(compareEP) { return a(PE.ep >= 0 && a.h.match(a.str(0), PE.ep + a.num(1))); }},
    F(compareOverlay) { return a(IMG.overlaySize && a.h.match(a.str(0), (i64)IMG.overlayOffset + a.num(1))); }},
    F(compareEP_NET) { return a(a.h.net.entry >= 0 && a.h.match(a.str(0), a.h.net.entry + a.num(1))); }},
    F(findSignature) { return a(a.h.find(a.num(0), a.num(1), a.str(2))); }},
    F(isSignaturePresent) { return a(a.h.find(a.num(0), a.num(1), a.str(2)) >= 0); }},
    F(isSignatureInSectionPresent) { const auto* s = sec(a); return a(s && s->size && a.h.find(s->off, s->size, a.str(1)) >= 0); }},
    F(findSignatureInBlob_NET) { return a(a.h.net.blobSize ? a.h.find(a.h.net.blobAt, a.h.net.blobSize, a.str(0)) : -1); }},
    F(isSignatureInBlobPresent_NET) { return a(a.h.net.blobSize && a.h.find(a.h.net.blobAt, a.h.net.blobSize, a.str(0)) >= 0); }},
    F(findString) {
      std::string s;
      for (const wchar_t c : toWide(a.str(2))) s += (char)c;
      const auto d = part(PE, a.num(0), a.num(1));
      const size_t k = s.empty() ? std::string_view::npos : std::string_view((const char*)d.data(), d.size()).find(s);
      return a(k == std::string_view::npos ? -1 : a.num(0) + (i64)k);
    }},
    F(findByte) {
      const auto d = part(PE, a.num(0), a.num(1));
      const auto it = std::find(d.begin(), d.end(), (u8)a.num(2));
      return a(it == d.end() ? -1 : a.num(0) + (it - d.begin()));
    }},
    F(findDword) {
      const u32 v = (u32)a.big(2);
      const auto d = part(PE, a.num(0), a.num(1));
      const size_t k = std::string_view((const char*)d.data(), d.size()).find(std::string_view((const char*)&v, 4));
      return a(k == std::string_view::npos ? -1 : a.num(0) + (i64)k);
    }},
    F(getSignature) { return a(hexOf(part(PE, a.num(0), std::clamp<i64>(a.num(1), 0, 0x10000)))); }},
    F(getEPSignature) { return a(PE.ep < 0 ? std::string() : hexOf(part(PE, PE.ep + a.num(0), std::clamp<i64>(a.num(1), 0, 0x10000)))); }},
    F(calculateEntropy) { return a(entropyOf(part(PE, a.num(0), a.num(1, -1)))); }},
    F(calculateMD5) { return a(md5Of(part(PE, a.num(0), a.num(1, -1)))); }},
    // Adresler
    F(OffsetToRVA) { return a(PE.toRva(a.num(0))); }},
    F(OffsetToVA) { return a(a.h.places.toVa(a.num(0))); }},
    F(RVAToOffset) { const i64 v = a.num(0); return a(v < 0 ? -1 : PE.toOffset((u64)v)); }},
    F(VAToOffset) { return a(a.h.places.toFile(a.big(0))); }},
    F(getImageBase) { return a(IMG.base); }},
    F(getAddressOfEntryPoint) { return a(IMG.entryRva); }},
    F(getEntryPointOffset) { return a(PE.ep); }},
    F(getEntryPointSection) { return a(IMG.entryRva ? PE.sectionOf(IMG.entryRva) : -1); }},
    F(getDisasmString) { x86::Insn in; return a(decodeAt(a.h, a.big(0), in) ? upper(x86::format(in)) : std::string()); }},
    F(getDisasmLength) { x86::Insn in; return a(decodeAt(a.h, a.big(0), in) ? in.len : 0); }},
    F(getDisasmNextAddress) {  // akışı izler: koşulsuz atlama ve çağrıda hedefe gider
      x86::Insn in;
      if (!decodeAt(a.h, a.big(0), in)) return a(a.big(0) + 1);
      const u64 to = in.flow == x86::Flow::Jump || in.flow == x86::Flow::Call ? in.target() : 0;
      return a(to ? to : in.next());
    }},
    // Başlık
    F(is64) { return a(IMG.x64); }},
    F(is32) { return a(!IMG.x64); }},
    F(isDll) { return a(IMG.dll); }},
    F(isConsole) { return a(IMG.subsystem == 3); }},
    F(isDriver) { return a(IMG.subsystem == 1 && std::none_of(PE.libs.begin(), PE.libs.end(), [](auto& l) { return same(l.name, "ntdll.dll"); })); }},
    F(isNet) { return a(IMG.directory(14).first != 0); }},
    F(isSigned) { return a(IMG.directory(4).first != 0); }},
    F(isSignedFile) { return a(IMG.directory(4).first != 0); }},
    F(isTLSPresent) { return a(IMG.directory(9).first != 0); }},
    F(isImportPresent) { return a(IMG.directory(1).first != 0); }},
    F(isResourcesPresent) { return a(IMG.directory(2).first != 0); }},
    F(isRichSignaturePresent) { return a(!IMG.rich.empty()); }},
    F(isDosStubPresent) { return a(PE.nt > 0x40); }},
    F(getDosStubOffset) { return a(0x40); }},
    F(getDosStubSize) { return a(PE.nt > 0x40 ? PE.nt - 0x40 : 0); }},
    F(getImageFileHeader) { return header(a, false); }},
    F(getImageOptionalHeader) { return header(a, true); }},
    F(getMajorLinkerVersion) { return a(IMG.linkMajor); }},
    F(getMinorLinkerVersion) { return a(IMG.linkMinor); }},
    F(getCompilerVersion) { return a(std::format("{}.{}", IMG.linkMajor, IMG.linkMinor)); }},
    F(getSizeOfCode) { return a(PE.num(PE.opt + 4, 4)); }},
    F(getSizeOfUninitializedData) { return a(PE.num(PE.opt + 12, 4)); }},
    F(calculateSizeOfHeaders) { return a(IMG.sizeOfHeaders); }},
    F(getGeneralOptions) { return a(std::string(IMG.dll ? "DLL" : "EXE") + (IMG.x64 ? "64" : "32")); }},
    F(getOperationSystemName) { return a("Windows"); }},
    F(getOperationSystemVersion) { return a(std::format("{}.{}", PE.num(PE.opt + 40, 2), PE.num(PE.opt + 42, 2))); }},
    F(getOperationSystemOptions) { return a(IMG.x64 ? "AMD64, 64-bit" : "I386, 32-bit"); }},
    F(getManifest) { return a(IMG.manifest); }},
    F(getNumberOfRichIDs) { return a(IMG.rich.size()); }},
    F(getRichID) { const u64 k = (u64)a.num(0); return a(k < IMG.rich.size() ? IMG.rich[k].product : 0); }},
    F(getRichVersion) { const u64 k = (u64)a.num(0); return a(k < IMG.rich.size() ? IMG.rich[k].build : 0); }},
    F(getRichCount) { const u64 k = (u64)a.num(0); return a(k < IMG.rich.size() ? IMG.rich[k].count : 0); }},
    F(isOverlayPresent) { return a(IMG.overlaySize != 0); }},
    F(getOverlayOffset) { return a(IMG.overlaySize ? (i64)IMG.overlayOffset : -1); }},
    F(getOverlaySize) { return a(IMG.overlaySize); }},
    F(getNumberOfDebugDataRecords) { return a(PE.debug.size()); }},
    F(getDebugDataOffset) { const u64 k = (u64)a.num(0); return a(k < PE.debug.size() ? (i64)PE.debug[k][1] : -1); }},
    F(getDebugDataSize) { const u64 k = (u64)a.num(0); return a(k < PE.debug.size() ? PE.debug[k][2] : 0); }},
    F(getDebugDataType) {
      static const char* names[] = {"UNKNOWN", "COFF", "CODEVIEW", "FPO", "MISC", "EXCEPTION", "FIXUP", "OMAP_TO_SRC", "OMAP_FROM_SRC", "BORLAND", "RESERVED10", "CLSID", "VC_FEATURE", "POGO", "ILTCG", "MPX", "REPRO"};
      const u64 k = (u64)a.num(0);
      if (k >= PE.debug.size()) return a("");
      const u32 t = PE.debug[k][0];
      return a(t < std::size(names) ? names[t] : t == 20 ? "EX_DLLCHARACTERISTICS" : "UNKNOWN");
    }},
    // Bölümler
    F(getNumberOfSections) { return a(PE.sections.size()); }},
    F(getSectionName) { const auto* s = sec(a); return a(s ? s->name : std::string()); }},
    F(getSectionVirtualSize) { const auto* s = sec(a); return a(s ? s->vsize : 0); }},
    F(getSectionVirtualAddress) { const auto* s = sec(a); return a(s ? s->rva : 0); }},
    F(getSectionFileSize) { const auto* s = sec(a); return a(s ? s->size : 0); }},
    F(getSectionFileOffset) { const auto* s = sec(a); return a(s ? s->off : 0); }},
    F(getSectionCharacteristics) { const auto* s = sec(a); return a(s ? s->flags : 0); }},
    F(isSectionNamePresent) { const std::string n = a.str(0); return a(std::any_of(PE.sections.begin(), PE.sections.end(), [&](auto& s) { return s.name == n; })); }},
    F(getSectionNumber) {
      const std::string n = a.str(0);
      for (size_t k = 0; k < PE.sections.size(); k++) if (PE.sections[k].name == n) return a(k);
      return a(-1);
    }},
    F(getSectionNameCollision) {
      const std::string x = a.str(0), y = a.str(1);
      for (auto& s : PE.sections)
        if (s.name.size() > x.size() && s.name.ends_with(x)) {
          const std::string base = s.name.substr(0, s.name.size() - x.size());
          if (std::any_of(PE.sections.begin(), PE.sections.end(), [&](auto& t) { return t.name == base + y; })) return a(base);
        }
      return a("");
    }},
    F(getImportSection) { return dirSection(a, 1); }},
    F(getExportSection) { return dirSection(a, 0); }},
    F(getResourceSection) { return dirSection(a, 2); }},
    F(getRelocsSection) { return dirSection(a, 5); }},
    // Alınan ve verilen işlevler
    F(getNumberOfImports) { return a(PE.libs.size()); }},
    F(getImportLibraryName) { const u64 k = (u64)a.num(0); return a(k < PE.libs.size() ? PE.libs[k].name : std::string()); }},
    F(getNumberOfImportThunks) { const u64 k = (u64)a.num(0); return a(k < PE.libs.size() ? PE.libs[k].functions.size() : 0); }},
    F(getImportFunctionName) {
      const u64 k = (u64)a.num(0), f = (u64)a.num(1);
      return a(k < PE.libs.size() && f < PE.libs[k].functions.size() ? PE.libs[k].functions[f] : std::string());
    }},
    F(isLibraryPresent) { const std::string n = a.str(0); return a(std::any_of(PE.libs.begin(), PE.libs.end(), [&](auto& l) { return same(l.name, n); })); }},
    F(isLibraryFunctionPresent) {
      const std::string n = a.str(0), f = a.str(1);
      return a(std::any_of(PE.libs.begin(), PE.libs.end(), [&](auto& l) { return same(l.name, n) && std::find(l.functions.begin(), l.functions.end(), f) != l.functions.end(); }));
    }},
    F(isFunctionPresent) { const std::string f = a.str(0); return a(std::any_of(PE.libs.begin(), PE.libs.end(), [&](auto& l) { return std::find(l.functions.begin(), l.functions.end(), f) != l.functions.end(); })); }},
    F(isImportPositionHashPresent) {
      const i64 k = a.num(0);
      const u32 v = (u32)a.big(1);
      if (k < 0) return a(std::any_of(PE.libs.begin(), PE.libs.end(), [&](auto& l) { return l.hash == v; }));
      return a((u64)k < PE.libs.size() && PE.libs[(size_t)k].hash == v);
    }},
    F(getImportHash32) { return a(PE.hash32); }},
    F(getImportHash64) { return a(PE.hash64); }},
    F(getNumberOfExports) { return a(PE.exports.size()); }},
    F(getNumberOfExportFunctions) { return a(PE.exports.size()); }},
    F(getExportFunctionName) { const u64 k = (u64)a.num(0); return a(k < PE.exports.size() ? PE.exports[k] : std::string()); }},
    F(getNextNamedExportFunctionIndex) {
      for (size_t k = (size_t)std::max<i64>(-1, std::min<i64>(a.num(0), INT32_MAX)) + 1; k < PE.exports.size(); k++) if (!PE.exports[k].empty()) return a(k);
      return a(-1);
    }},
    // Kaynaklar
    F(getNumberOfResources) { return a(PE.resources.size()); }},
    F(getResourceIdByNumber) { const auto* r = res(a); return a(r ? r->id : 0); }},
    F(getResourceTypeByNumber) { const auto* r = res(a); return a(r ? r->type : 0); }},
    F(getResourceNameByNumber) { const auto* r = res(a); return a(!r ? std::string() : r->idName.empty() ? r->typeName : r->idName); }},
    F(getResourceOffsetByNumber) { const auto* r = res(a); return a(r ? r->off : -1); }},
    F(getResourceSizeByNumber) { const auto* r = res(a); return a(r ? r->size : 0); }},
    F(getResourceNameOffset) {
      const std::string n = a.str(0);
      for (auto& r : PE.resources) if (r.idName == n) return a(r.off);
      return a(-1);
    }},
    F(isResourceNamePresent) { const std::string n = a.str(0); return a(!n.empty() && std::any_of(PE.resources.begin(), PE.resources.end(), [&](auto& r) { return r.idName == n; })); }},
    F(isResourceGroupNamePresent) { const std::string n = a.str(0); return a(!n.empty() && std::any_of(PE.resources.begin(), PE.resources.end(), [&](auto& r) { return r.typeName == n; })); }},
    F(isResourceGroupIdPresent) { const u32 n = (u32)a.num(0); return a(std::any_of(PE.resources.begin(), PE.resources.end(), [&](auto& r) { return r.typeName.empty() && r.type == n; })); }},
    F(getVersionStringInfo) { return a(versionValue(IMG, a.str(0))); }},
    F(getFileVersion) { return a(versionValue(IMG, "FileVersion")); }},
    F(getFileVersionMS) { return a(PE.fixedVersion); }},
    F(getPEFileVersion) {
      // Yalnız incelenen dosyanın klasöründeki dosyalar: betik başka yere baktıramaz
      const std::wstring p = toWide(a.str(0));
      const size_t cut = p.find_last_of(L"/\\"), own = IMG.path.find_last_of(L"/\\");
      std::string err;
      if (cut == p.npos || own == IMG.path.npos || p.substr(0, cut) != IMG.path.substr(0, own)) return a("");
      const auto o = Image::load(p, err);
      return a(o ? versionValue(*o, "FileVersion") : std::string());
    }},
    // Dosya adı
    F(getFileDirectory) { const size_t k = IMG.path.find_last_of(L"/\\"); return a(k == std::wstring::npos ? std::string() : toUtf8(IMG.path.substr(0, k))); }},
    F(getFileBaseName) { return a(IMG.name.substr(0, IMG.name.find('.'))); }},
    F(getFileCompleteSuffix) { const size_t k = IMG.name.find('.'); return a(k == std::string::npos ? std::string() : IMG.name.substr(k + 1)); }},
    F(getFileSuffix) { const size_t k = IMG.name.rfind('.'); return a(k == std::string::npos ? std::string() : IMG.name.substr(k + 1)); }},
    // .NET
    F(getNETVersion) { return a(a.h.net.version); }},
    F(getNetModuleName) { return a(a.h.net.module); }},
    F(getNetAssemblyName) { return a(a.h.net.assembly); }},
    F(getNumberOfNetMethods) { return a(a.h.net.methods.empty() ? 0 : a.h.net.methods.size() - 1); }},
    F(isNetObjectPresent) { return a(a.h.net.strings.contains(a.str(0))); }},
    F(isNetUStringPresent) { return a(a.h.net.userStrings.contains(a.str(0))); }},
    F(isNetTypePresent) { return a(a.h.net.type(a.str(0), a.str(1))); }},
    F(isNetFieldPresent) { return a(a.h.net.field(a.str(0), a.str(1), a.str(2))); }},
    F(isNetGlobalCctorPresent) { return a(a.h.net.method("", "<Module>", ".cctor")); }},
    F(isNetMethodCalledBy) { return a(a.h.net.calls(IMG, (u32)a.num(1), (u32)a.num(0))); }},
    F(getNetUserString) { return a(a.h.net.userString(IMG, (u32)a.big(0)).value_or("")); }},
    F(getNetMethodInfo) {
      const i64 k = a.num(0);
      if (k < 1 || (u64)k >= a.h.net.methods.size()) return JS_NULL;
      const auto& m = a.h.net.methods[(size_t)k];
      const auto& t = a.h.net.types[m.owner];
      const JSValue o = JS_NewObject(a.c);
      auto put = [&](const char* n, JSValue v) { JS_SetPropertyStr(a.c, o, n, v); };
      put("owner", a(m.owner)), put("namespace", a(t.space)), put("typeName", a(t.name)), put("name", a(m.name)), put("signature", a(hexOf(m.signature)));
      put("flags", a(m.flags)), put("hasBody", a(m.body)), put("codeOffset", a(m.code)), put("codeSize", a(m.size)), put("hasExceptionHandlers", a(m.handlers));
      put("nameTruncated", a(false)), put("typeNameTruncated", a(false));
      return o;
    }},
    // Tarama biçimi
    F(isVerbose) { return a(true); }},
    F(isDeepScan) { return a(true); }},
    F(isHeuristicScan) { return a(false); }},
    F(isAggressiveScan) { return a(false); }},
    F(isOverlay) { return a(false); }},
    F(isResource) { return a(false); }},
    F(isFilePart) { return a(false); }},
};
#undef F
#undef PE
#undef IMG

template <const auto& Table>
JSValue call(JSContext* c, JSValueConst, int n, JSValueConst* v, int magic) {
  Host& h = *(Host*)JS_GetContextOpaque(c);
  try {
    return Table[magic].fn(Args{c, h, n, v});
  } catch (const std::exception& e) {
    return JS_ThrowInternalError(c, "%s", e.what());
  }
}
template <const auto& Table>
void add(JSContext* c, JSValueConst to) {
  for (int k = 0; k < (int)std::size(Table); k++) JS_SetPropertyStr(c, to, Table[k].name, JS_NewCFunctionMagic(c, call<Table>, Table[k].name, 0, JS_CFUNC_generic_magic, k));
}

void run(const Image& I, const std::atomic<bool>* cancel, RuleRun& out) {
  const Rules& R = rules();
  if (!R.err.empty()) return void(out.err = R.err);
  Host h(I, cancel, out);
  struct Engine {
    JSRuntime* r = JS_NewRuntime();
    JSContext* c = r ? JS_NewContext(r) : nullptr;
    ~Engine() {
      if (c) JS_FreeContext(c);
      if (r) JS_FreeRuntime(r);
    }
  } E;
  if (!E.c) return void(out.err = "Kural motoru başlamadı");
  JS_SetMemoryLimit(E.r, 256u << 20);
  JS_SetMaxStackSize(E.r, 400 << 10);
  JS_SetContextOpaque(E.c, &h);
  JS_SetInterruptHandler(E.r, [](JSContext*, void* p) { return (int)((Host*)p)->expired(); }, &h);

  auto done = [&](JSValue v, const std::string& name) {  // hata varsa kaydeder
    const bool bad = JS_IsException(v);
    if (bad) {
      const JSValue e = JS_GetException(E.c);
      const char* s = JS_ToCString(E.c, e);
      if (!h.stopAll) out.errors.push_back(name + ": " + (s ? s : "?"));
      if (s) JS_FreeCString(E.c, s);
      JS_FreeValue(E.c, e);
    }
    JS_FreeValue(E.c, v);
    return !bad;
  };
  const JSValue g = JS_GetGlobalObject(E.c), pe = JS_NewObject(E.c), util = JS_NewObject(E.c);
  add<kGlobal>(E.c, g), add<kPe>(E.c, pe), add<kUtil>(E.c, util);
  JS_SetPropertyStr(E.c, pe, "nEP", JS_NewNumber(E.c, (double)h.pe.ep));
  JS_SetPropertyStr(E.c, g, "Binary", JS_DupValue(E.c, pe));
  JS_SetPropertyStr(E.c, g, "PE", pe);
  JS_SetPropertyStr(E.c, g, "Util", util);

  auto script = [&](const char* n) {
    const auto it = R.scripts.find(std::string_view(n));
    return it != R.scripts.end() && done(eval(E.c, it->second, n), n);
  };
  const bool slow = GetEnvironmentVariableW(L"NESTER_SURE", nullptr, 0) != 0;
  std::vector<std::pair<double, std::string>> times;
  if (script("_init") && script("PE/_init")) {
    for (auto& x : R.pe) {
      if (h.expired()) break;
      const double t = h.elapsed();
      out.rules++;
      JS_SetPropertyStr(E.c, g, "detect", JS_UNDEFINED);
      if (done(eval(E.c, x.text, x.name.c_str()), x.name)) {
        const JSValue f = JS_GetPropertyStr(E.c, g, "detect");
        done(JS_Call(E.c, f, JS_UNDEFINED, 0, nullptr), x.name);
        JS_FreeValue(E.c, f);
      }
      if (slow) times.push_back({h.elapsed() - t, x.name});
    }
  } else {
    out.err = out.errors.empty() ? "Kurallar başlatılamadı" : out.errors.front();
  }
  JS_FreeValue(E.c, g);
  out.seconds = h.elapsed();
  std::erase_if(out.hits, [](const RuleHit& r) { return r.type == "dev-output"; });
  if (slow) {
    std::sort(times.rbegin(), times.rend());
    fprintf(stderr, "kurallar: %.2f sn\n", out.seconds);
    for (size_t k = 0; k < std::min<size_t>(8, times.size()); k++) fprintf(stderr, "  %.3f %s\n", times[k].first, times[k].second.c_str());
  }
}

}  // namespace
}  // namespace nester::kural

extern "C" __declspec(dllexport) void nesterRunRules(const nester::Image* I, const std::atomic<bool>* cancel, nester::RuleRun* out) {
  try {
    nester::kural::run(*I, cancel, *out);
  } catch (const std::exception& e) {
    out->err = e.what();
  }
}
