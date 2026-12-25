// Bulgu türleri ve ek alanları:
//   yerine    modülün yerinde başka bir program var
//   gizli     dosyası olmayan program (PE)                     bit, dll, bolum, baslik=silinmis
//   kod       dosyası olmayan çalıştırılabilir bellek          koruma, esleme, desen (tanınan kod kalıbı sayısı), is=1 (iş parçacığı burada
//                                                              başlamış), kopru (kancanın geçtiği yer; vardığı modül)
//   acilmis   modülün kodu bellekte çözülmüş                   bolum (adresleri)
//   yama      modülün kodu değiştirilmiş                       degisen (bayt); arkasından Y satırları
//   iat       içe aktarılan işlevler başka yere bağlanmış      arkasından Y satırları
//   baslik    modülün başlığı değiştirilmiş                    ne
//   parca     iş parçacığı, dosyası olmayan koddan çalışıyor   is, neden, yigin
//   esleme    modülün adı bellekteki dosyanın adı değil        dosya
//   dosyasiz  modülün dosyası okunamadı
#include "uyarla.h"
#include "tara.h"

#include <algorithm>
#include <iterator>
#include <map>
#include <memory>
#include <set>

#include "postprocessors/results_dumper.h"
#include "satir.h"
#include "scanners/artefact_scanner.h"
#include "scanners/code_scanner.h"
#include "scanners/headers_scanner.h"
#include "scanners/iat_scanner.h"
#include "scanners/mapping_scanner.h"
#include "scanners/scanner.h"
#include "scanners/thread_scanner.h"
#include "scanners/workingset_scanner.h"
#include "utils/artefacts_util.h"
#include "utils/process_privilege.h"
#include "utils/process_util.h"
#include "utils/syscall_extractor.h"

// PE-sieve'in bütün tarayıcılarının kullandığı iki nesne; onda pe_sieve.cpp içinde dururlar
pesieve::PatternMatcher g_Matcher;
pesieve::SyscallTable g_SyscallTable;

namespace nester::sieve {
namespace {

using Type = pesieve::ProcessScanReport;
constexpr size_t kPatches = 400;            // bir modülde en çok gösterilen değişiklik
constexpr size_t kDump = 64u << 20;         // dökümü yazılan en büyük bellek parçası
constexpr uint64_t kRoom = 4ull * kDump;    // bir süreçten yazılan kod parçalarının toplamı
constexpr size_t kAreas = 64;               // kalıbı tanınmayan en çok bu kadar bellek parçası gösterilir

// Raporların dışarıya kapalı alanları
struct Patch : pesieve::PatchList::Patch {
  static DWORD start(const pesieve::PatchList::Patch& p) { return p.*&Patch::startRva; }
  static DWORD end(const pesieve::PatchList::Patch& p) { return p.*&Patch::endRva; }
  static pesieve::t_patch_type kind(const pesieve::PatchList::Patch& p) { return p.*&Patch::type; }
  static const std::string& func(const pesieve::PatchList::Patch& p) { return p.*&Patch::hooked_func; }
  static ULONGLONG to(const pesieve::PatchList::Patch& p) { return p.*&Patch::hookTargetVA; }
  static bool direct(const pesieve::PatchList::Patch& p) { return p.*&Patch::isDirect; }
};
struct Dumps : pesieve::ProcessDumpReport {
  static const std::vector<pesieve::ModuleDumpReport*>& list(const pesieve::ProcessDumpReport& r) { return r.*&Dumps::moduleReports; }
};

std::string text(const std::string& s) { return narrow(widen(s.substr(0, 1024), CP_ACP)); }
std::string fileOf(const std::string& p) { return p.substr(p.find_last_of("\\/") + 1); }

struct Finding {
  pesieve::ModuleScanReport* rep = nullptr;
  std::string kind;
  uint64_t at = 0, size = 0;
  std::string module;
  std::vector<std::string> more, patches;
  bool keep = false;  // dökümü alınacak
  std::string ext, dump;
};

std::string lower(std::string s) {
  for (char& c : s)
    if (c >= 'A' && c <= 'Z') c += 32;
  return s;
}

struct Scan {
  const Request& q;
  pesieve::ProcessScanReport& rep;
  HANDLE process;
  bool wide = false, dep = true;
  std::set<uint64_t> loaded;               // Windows'un yükleyicisinin bildiği modüller
  std::map<uint64_t, std::string> paths;   // modülün yeri -> dosyası
  std::map<uint64_t, uint64_t> bridges;    // kancanın atladığı ara yer -> vardığı yer
  std::string windows, own;                // klasörler, küçük harfle
  std::vector<Finding> found;

  Scan(const Request& r, pesieve::ProcessScanReport& p, HANDLE h) : q(r), rep(p), process(h), wide(pesieve::util::is_process_64bit(h)), dep(pesieve::util::is_DEP_enabled(h)) {
    std::vector<HMODULE> m(4096);
    DWORD need = 0;
    if (listModules(h, m.data(), (DWORD)(m.size() * sizeof m[0]), &need, LIST_MODULES_ALL))
      for (size_t i = 0; i < need / sizeof m[0]; i++) loaded.insert((uint64_t)(uintptr_t)m[i]);
    for (const auto* x : rep.moduleReports)
      if (x && !x->moduleFile.empty()) paths.try_emplace((uint64_t)(uintptr_t)x->module, text(x->moduleFile));
    wchar_t w[MAX_PATH] = L"";
    GetWindowsDirectoryW(w, MAX_PATH), windows = lower(narrow(w)) + "\\";
    own = lower(text(rep.mainImagePath)), own.resize(own.find_last_of('\\') + 1);
  }

  const std::string* module(uint64_t a) const {
    const pesieve::ScannedModule* m = rep.getModuleContaining(a);
    const auto i = m ? paths.find(m->getStart()) : paths.end();
    return i == paths.end() ? nullptr : &i->second;
  }
  // a adresindeki atlama komutu nereye gidiyor; atlama değilse 0
  uint64_t jump(uint64_t a, const uint8_t* b) const {
    auto at32 = [&](int k) { int32_t v; return memcpy(&v, b + k, 4), v; };
    auto at64 = [&](int k) { uint64_t v; return memcpy(&v, b + k, 8), v; };
    uint64_t to = 0;
    if (b[0] == 0xE9) to = a + 5 + at32(1);
    else if (b[0] == 0xEB) to = a + 2 + (int8_t)b[1];
    else if (b[0] == 0xFF && b[1] == 0x25) readMemory(process, (void*)(uintptr_t)(wide ? a + 6 + at32(2) : (uint32_t)at32(2)), &to, wide ? 8 : 4, nullptr);
    else if (wide && b[0] == 0x48 && (b[1] & 0xF8) == 0xB8 && b[10] == 0xFF && b[11] == (0xE0 | (b[1] & 7))) to = at64(2);
    else if (wide && b[0] == 0x49 && (b[1] & 0xF8) == 0xB8 && b[10] == 0x41 && b[11] == 0xFF && b[12] == (0xE0 | (b[1] & 7))) to = at64(2);
    else if (!wide && (b[0] & 0xF8) == 0xB8 && b[5] == 0xFF && b[6] == (0xE0 | (b[0] & 7))) to = (uint32_t)at32(1);
    else if (b[0] == 0x68 && b[5] == 0xC3) to = (uint32_t)at32(1);
    else if (wide && b[0] == 0x68 && at32(5) == 0x042444C7 && b[13] == 0xC3) to = (uint32_t)at32(1) | (uint64_t)(uint32_t)at32(9) << 32;
    return wide ? to : (uint32_t)to;
  }
  // Kancalar çoğu zaman önce bellekte ayrılmış küçük bir köprüye atlar; asıl hedef köprünün ucundadır
  uint64_t follow(uint64_t a) {
    std::vector<uint64_t> way;
    for (int i = 0; i < 8 && !module(a); i++) {
      uint8_t b[64] = {};
      size_t n = sizeof b;
      while (n > 8 && !readMemory(process, (void*)(uintptr_t)a, b, n, nullptr)) n /= 2;
      if (n <= 8) break;
      uint64_t to = jump(a, b);
      // Atlamadan önce birkaç yazmaç hazırlanmış olabilir: ancak bir modüle varıyorsa sayılır
      for (size_t k = 1; !to && k + 16 < n; k++)
        if (b[k] == 0xFF || b[k] == 0x48 || b[k] == 0x49)
          if (const uint64_t x = jump(a + k, b + k); x && module(x)) to = x;
      if (!to || to == a) break;
      way.push_back(a), a = to;
    }
    if (module(a))
      for (const uint64_t x : way) bridges[x] = a;
    return a;
  }
  // Çekirdek dosyası (ntoskrnl.exe, sürücüler) sıradan bir süreçte ancak veri olarak açılır, orada çalışmaz
  bool kernel(uint64_t at) const {
    auto native = [&](uint64_t m) {
      uint8_t h[4096];
      if (!readMemory(process, (void*)(uintptr_t)m, h, sizeof h, nullptr) || !peconv::get_nt_hdrs(h, sizeof h)) return false;
      return peconv::is64bit(h) ? peconv::get_nt_hdrs64(h)->OptionalHeader.Subsystem == IMAGE_SUBSYSTEM_NATIVE : peconv::get_nt_hdrs32(h)->OptionalHeader.Subsystem == IMAGE_SUBSYSTEM_NATIVE;
    };
    const auto main = std::find_if(paths.begin(), paths.end(), [&](auto& x) { return x.second == text(rep.mainImagePath); });
    return main != paths.end() && main->first != at && native(at) && !native(main->first);
  }
  std::string patch(uint64_t base, uint64_t rva, uint64_t size, const char* type, std::string func, uint64_t to) {
    // Kancanın ilk baytları işlevinkiyle aynı olabilir: değişiklik adından birkaç bayt sonra başlar
    for (uint64_t k = 1; func.empty() && k < 16 && rep.exportsMap; k++)
      if (const peconv::ExportedFunc* f = rep.exportsMap->find_export_by_va(base + rva - k)) func = f->nameToString();
    std::string where, side;
    if (to) to = follow(to);
    if (const std::string* m = to ? module(to) : nullptr) {
      const std::string l = lower(*m);
      where = fileOf(*m), side = l.starts_with(windows) ? "windows" : !own.empty() && l.starts_with(own) ? "kendi" : "baska";
      if (const peconv::ExportedFunc* f = rep.exportsMap ? rep.exportsMap->find_export_by_va(to) : nullptr) where += "!" + text(f->nameToString());
    }
    return line({"Y", hex(q.pid), hex(rva), hex(size), type, text(func), hex(to), where, side});
  }

  void code(pesieve::CodeScanReport& r, Finding f) {
    f.keep = true;
    std::string open;
    for (auto& [rva, s] : r.sectionToResult)
      if (s == pesieve::CodeScanReport::SECTION_UNPACKED) open += (open.empty() ? "" : " ") + hex(rva);
    if (!open.empty()) f.kind = "acilmis", f.more = {"bolum=" + open}, found.push_back(f);
    if (r.patchesList.patches.empty()) return;
    // Windows çekirdek dosyasını açarken birkaç baytlık yerlerini kendisi ayarlar
    if (std::all_of(r.patchesList.patches.begin(), r.patchesList.patches.end(), [](auto* p) { return Patch::end(*p) - Patch::start(*p) <= 8; }) && kernel(f.at)) return;
    f.kind = "yama", f.more.clear(), f.keep = false;
    uint64_t changed = 0;
    for (const auto* p : r.patchesList.patches) changed += Patch::end(*p) - Patch::start(*p);
    f.more.push_back("degisen=" + hex(changed)), f.more.push_back("sayi=" + hex(r.patchesList.patches.size()));
    for (const auto* p : r.patchesList.patches) {
      if (f.patches.size() >= kPatches) break;
      const pesieve::t_patch_type t = Patch::kind(*p);
      const bool hook = t == pesieve::HOOK_INLINE || t == pesieve::HOOK_ADDR_REPLACEMENT;
      uint64_t to = hook ? Patch::to(*p) : 0;
      if (to && !Patch::direct(*p)) {  // jmp [adres]: gidilen yer o adreste yazar
        uint64_t v = 0;
        if (readMemory(process, (void*)(uintptr_t)to, &v, wide ? 8 : 4, nullptr)) to = v;
      }
      f.patches.push_back(patch(f.at, Patch::start(*p), Patch::end(*p) - Patch::start(*p),
                                t == pesieve::HOOK_INLINE ? "kanca" : t == pesieve::HOOK_ADDR_REPLACEMENT ? "adres" : t == pesieve::PATCH_BREAKPOINT ? "int3" : t == pesieve::PATCH_PADDING ? "dolgu" : "kod",
                                Patch::func(*p), to));
    }
    found.push_back(std::move(f));
  }
  void imports(pesieve::IATScanReport& r, Finding f) {
    if (!loaded.count(f.at) || kernel(f.at)) return;  // çalışmak için açılmamış: içe aktarmaları hiç bağlanmadı
    f.kind = "iat";
    for (auto& [rva, to] : r.notCovered.thunkToAddr) {
      if (f.patches.size() >= kPatches) break;
      const auto n = r.storedFunc.thunkToFunc.find(rva);
      f.patches.push_back(patch(f.at, rva, 0, "iat", n != r.storedFunc.thunkToFunc.end() && n->second ? n->second->toString() : "", to));
    }
    found.push_back(std::move(f));
  }
  void thread(pesieve::ThreadScanReport& r, Finding f) {
    static const std::pair<pesieve::ThSusIndicator, const char*> names[] = {
        {pesieve::THI_SUS_START, "baslangic"}, {pesieve::THI_SUS_IP, "simdiki"}, {pesieve::THI_SUS_RET, "donus"},
        {pesieve::THI_SUS_CALLSTACK_SHC, "yigin"}, {pesieve::THI_SUS_CALLS_INTEGRITY, "cagri"}, {pesieve::THI_SUS_CALLSTACK_CORRUPT, "bozuk-yigin"}};
    std::string why, stack;
    // Çözülemeyen yığında dönüş adresi sanılan değer veri olabilir: çalıştırılamayan bellek kod değildir
    MEMORY_BASIC_INFORMATION m{};
    if (dep && r.susp_addr && VirtualQueryEx(process, (void*)(uintptr_t)r.susp_addr, &m, sizeof m) && !(m.Protect & 0xF0)) {
      why = "bozuk-yigin";
    } else {
      for (auto& [i, n] : names)
        if (r.indicators.count(i)) why += (why.empty() ? "" : " ") + std::string(n);
    }
    // Yalnız yığını tuhaf: gösterilecek yeri yoksa ya da program zaten kapanırken yakalandıysa bir şey anlatmaz
    if ((why == "cagri" || why == "bozuk-yigin" || why == "cagri bozuk-yigin") && (!r.susp_addr || q.ending)) return;
    size_t n = 0;
    for (const ULONGLONG a : r.cDetails.callStack) {
      if (n++ == 16) break;
      const auto s = r.addrToSymbol.find(a);
      stack += (stack.empty() ? "" : " ") + (s == r.addrToSymbol.end() || s->second.empty() ? hex(a) : s->second);
    }
    f.kind = "parca", f.at = r.susp_addr;
    f.more = {"is=" + hex(r.tid), "neden=" + why, "yigin=" + text(stack), "son=" + text(r.lastSyscall)};
    found.push_back(std::move(f));
  }
  void one(pesieve::ModuleScanReport& r) {
    const auto type = Type::getReportType(&r);
    const bool lost = type == Type::REPORT_UNREACHABLE_SCAN;
    if (r.status != pesieve::SCAN_SUSPICIOUS && !lost) return;
    Finding f;
    f.rep = &r, f.at = (uint64_t)(uintptr_t)r.module, f.size = r.moduleSize;
    switch (type) {
      case Type::REPORT_HEADERS_SCAN: {
        auto& h = (pesieve::HeadersScanReport&)r;
        if (h.isHdrReplaced()) { f.kind = "yerine", f.keep = true; break; }
        f.kind = "baslik";
        std::string what;
        for (const auto& [on, n] : std::initializer_list<std::pair<bool, const char*>>{{h.dosHdrModified, "dos"}, {h.fileHdrModified, "dosya"}, {h.ntHdrModified, "nt"}, {h.epModified, "giris"}, {h.archMismatch, "mimari"}})
          if (on) what += (what.empty() ? "" : " ") + std::string(n);
        f.more = {"ne=" + what};
        break;
      }
      case Type::REPORT_CODE_SCAN: return code((pesieve::CodeScanReport&)r, std::move(f));
      case Type::REPORT_IAT_SCAN: return imports((pesieve::IATScanReport&)r, std::move(f));
      case Type::REPORT_THREADS_SCAN: return thread((pesieve::ThreadScanReport&)r, std::move(f));
      case Type::REPORT_ARTEFACT_SCAN: {
        auto& a = (pesieve::ArtefactScanReport&)r;
        f.kind = "gizli", f.keep = true, f.ext = a.artefacts.isDll ? "dll" : "exe";
        if (const uint64_t base = a.artefacts.peImageBase(); a.artefacts.peBaseOffset != (size_t)INVALID_OFFSET) f.at = base;
        if (a.artefacts.calculatedImgSize) f.size = a.artefacts.calculatedImgSize;
        f.more = {a.artefacts.is64bit ? "bit=64" : "bit=32", a.artefacts.isDll ? "dll=1" : "dll=0", "bolum=" + hex(a.artefacts.secCount), "koruma=" + hex(a.protection), "esleme=" + text(a.mapped_name)};
        if (!a.artefacts.isMzPeFound) f.more.push_back("baslik=silinmis");
        // Silinmiş başlığın yeri bölüm tablosundan bellidir: hemen önünde durur. Döküm onunla yeniden kurulur
        if (auto& x = a.artefacts; !x.hasNtHdrs() && x.hasSectionHdrs() && x.peBaseOffset != (size_t)INVALID_OFFSET)
          if (const size_t n = sizeof(IMAGE_FILE_HEADER) + (x.is64bit ? sizeof(IMAGE_OPTIONAL_HEADER64) : sizeof(IMAGE_OPTIONAL_HEADER32)); x.secHdrsOffset >= x.peBaseOffset + n + sizeof(DWORD)) x.ntFileHdrsOffset = x.secHdrsOffset - n;
        break;
      }
      case Type::REPORT_MEMPAGE_SCAN: {
        auto& w = (pesieve::WorkingSetScanReport&)r;
        if (dep && !(w.protection & 0xF0)) return;  // çalıştırılamayan veri
        f.kind = "kod", f.keep = r.moduleSize <= kDump, f.ext = "bin";
        f.more = {"koruma=" + hex(w.protection), "tur=" + hex(w.mapping_type), "desen=" + hex(w.all_matched_count), "esleme=" + text(w.mapped_name)};
        break;
      }
      case Type::REPORT_MAPPING_SCAN: return;  // names() daha kesin bakar
      case Type::REPORT_UNREACHABLE_SCAN: f.kind = "dosyasiz"; break;
      default: f.kind = "baslik", f.more = {"ne=bozuk"}; break;
    }
    found.push_back(std::move(f));
  }

  // Modülün adı, belleğindeki dosyanın adı mı
  void names() {
    auto id = [](const std::wstring& w) {
      BY_HANDLE_FILE_INFORMATION i{};
      const HANDLE h = CreateFileW((L"\\\\?\\" + w).c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
      if (h != INVALID_HANDLE_VALUE) GetFileInformationByHandle(h, &i), CloseHandle(h);
      return std::tuple(i.dwVolumeSerialNumber, i.nFileIndexHigh, i.nFileIndexLow);
    };
    for (const uint64_t m : loaded) {
      std::wstring a = loadedName(process, (HMODULE)(uintptr_t)m);
      const std::wstring b = mappedPath(process, (void*)(uintptr_t)m);
      wchar_t full[2048];  // "bin\\..\\usr\\bin" gibi yazılmış olabilir
      if (const DWORD n = GetFullPathNameW(a.c_str(), 2048, full, nullptr); !a.empty() && n && n < 2048) a = full;
      if (a.empty() || b.empty() || !_wcsicmp(a.c_str(), b.c_str())) continue;
      const auto x = id(a), y = id(b);
      if (x == y) continue;
      // 32 bit süreçte System32 yazar, dosya SysWOW64'tedir
      if (!wide && lower(narrow(a)).starts_with(windows) && lower(narrow(b)).starts_with(windows) && !_stricmp(fileOf(narrow(a)).c_str(), fileOf(narrow(b)).c_str())) continue;
      const auto r = std::find_if(rep.moduleReports.begin(), rep.moduleReports.end(), [&](auto* p) { return p && (uint64_t)(uintptr_t)p->module == m; });
      if (r == rep.moduleReports.end()) continue;
      Finding f;
      f.rep = *r, f.kind = "esleme", f.at = m, f.size = (*r)->moduleSize;
      f.module = narrow(a), f.more = {"dosya=" + narrow(b), std::string("ana=") + (paths[m] == text(rep.mainImagePath) ? "1" : "0")};
      found.push_back(std::move(f));
    }
  }
  // Çalışırken kod üreten bilinen bir motor var mı
  std::string engine() const {
    static const std::pair<const char*, const char*> known[] = {
        {"clr.dll", ".NET"}, {"coreclr.dll", ".NET"}, {"mscorwks.dll", ".NET"}, {"clrjit.dll", ".NET"}, {"chrome.dll", "V8"}, {"msedge.dll", "V8"}, {"libcef.dll", "V8"}, {"node.exe", "V8"},
        {"node.dll", "V8"}, {"libnode.dll", "V8"}, {"v8.dll", "V8"}, {"qt5webenginecore.dll", "V8"}, {"qt6webenginecore.dll", "V8"}, {"xul.dll", "Firefox"}, {"jvm.dll", "Java"}, {"mono-2.0-bdwgc.dll", "Mono"},
        {"mono-2.0-sgen.dll", "Mono"}, {"mono.dll", "Mono"}, {"luajit.dll", "LuaJIT"}, {"lua51.dll", "LuaJIT"}, {"jscript9.dll", "JScript"}, {"jscript9legacy.dll", "JScript"}, {"chakra.dll", "Chakra"},
        {"chakracore.dll", "Chakra"}, {"qt5qml.dll", "Qt QML"}, {"qt6qml.dll", "Qt QML"}, {"d3d10warp.dll", "WARP"}};
    for (auto& [at, path] : paths)
      for (auto& [n, e] : known)
        if (lower(fileOf(path)) == n) return e;
    // Tek dosyada toplanmış .NET ve Electron: motor programın içindedir, dışa aktardığı adlardan anlaşılır
    const auto m = std::find_if(paths.begin(), paths.end(), [&](auto& x) { return x.second == text(rep.mainImagePath); });
    uint8_t h[4096];
    if (m == paths.end() || !readMemory(process, (void*)(uintptr_t)m->first, h, sizeof h, nullptr)) return {};
    const auto* d = peconv::get_directory_entry(h, IMAGE_DIRECTORY_ENTRY_EXPORT);
    IMAGE_EXPORT_DIRECTORY e{};
    if (!d || !readMemory(process, (void*)(uintptr_t)(m->first + d->VirtualAddress), &e, sizeof e, nullptr)) return {};
    std::vector<uint32_t> names(std::min<DWORD>(e.NumberOfNames, 20000));
    std::vector<char> all(std::min<DWORD>(d->Size, 4u << 20));
    if (names.empty() || all.empty() || !readMemory(process, (void*)(uintptr_t)(m->first + e.AddressOfNames), names.data(), names.size() * 4, nullptr) ||
        !readMemory(process, (void*)(uintptr_t)(m->first + d->VirtualAddress), all.data(), all.size(), nullptr))
      return {};
    const std::string_view v(all.data(), all.size());
    if (v.find("DotNetRuntimeInfo") != v.npos) return ".NET";
    return v.find("@v8@@") != v.npos ? "V8" : "";
  }
  std::vector<uint8_t> read(uint64_t at, uint64_t size) const {
    std::vector<uint8_t> b((size_t)size);
    for (size_t k = 0; k < b.size(); k += 1 << 16) readMemory(process, (void*)(uintptr_t)(at + k), &b[k], std::min<size_t>(1 << 16, b.size() - k), nullptr);
    return b;
  }
  // Dosyası olmayan çalıştırılabilir belleğin, tarayıcının kod kalıbı tanımadığı kalanı. Dökümü istenmeyen süreçte yalnız iş parçacığının
  // girdiği yerler alınır
  void areas() {
    const std::set<uint64_t> started(q.started.begin(), q.started.end());
    std::set<uint64_t> inside;
    for (const Finding& f : found)
      if (f.kind == "parca") inside.insert(f.at);
    auto has = [](const std::set<uint64_t>& v, uint64_t a, uint64_t e) { const auto i = v.lower_bound(a); return i != v.end() && *i < e; };
    MEMORY_BASIC_INFORMATION m{};
    size_t n = 0;
    for (uint64_t at = 0; n < 4 * kAreas && VirtualQueryEx(process, (void*)(uintptr_t)at, &m, sizeof m) == sizeof m;) {
      const uint64_t a = (uint64_t)(uintptr_t)m.BaseAddress, e = a + m.RegionSize;
      if (e <= at) break;
      at = e;
      if (m.State != MEM_COMMIT || m.Type == MEM_IMAGE || m.Protect & PAGE_GUARD) continue;
      const bool now = has(inside, a, e), ran = !now && has(started, a, e);
      if (!(m.Protect & 0xF0) && (dep || !(now || ran))) continue;
      const auto x = std::find_if(found.begin(), found.end(), [&](const Finding& f) { return (f.kind == "kod" || f.kind == "gizli") && f.at < e && a < f.at + f.size; });
      if (x != found.end()) {
        if (ran && x->kind == "kod") x->more.push_back("is=1");
        continue;
      }
      if (!now && !ran) {
        if (n >= kAreas || !q.dump || m.RegionSize > kDump) continue;
        const auto b = read(a, m.RegionSize);
        if (std::all_of(b.begin(), b.end(), [](uint8_t c) { return !c; })) continue;
      }
      Finding f;
      f.kind = "kod", f.at = a, f.size = m.RegionSize, f.keep = m.RegionSize <= kDump, f.ext = "bin";
      f.more = {"koruma=" + hex(m.Protect), "tur=" + hex(m.Type), "desen=0", "esleme="};
      if (ran) f.more.push_back("is=1");
      found.push_back(std::move(f)), n++;
    }
  }
  void all() {
    for (auto* r : rep.moduleReports)
      if (r) one(*r);
    names();
    areas();
    for (Finding& f : found)
      if (f.kind == "kod")
        if (const auto i = bridges.lower_bound(f.at); i != bridges.end() && i->first < f.at + f.size) f.more.push_back("kopru=" + fileOf(*module(i->second)));
  }

  // Dökümler PE-sieve'in adlarıyla yazılır, sonra anlaşılır adlara çevrilir; yanlarındaki metin dosyaları bırakılmaz
  void dump(const std::wstring& folder) {
    uint64_t room = kRoom;
    for (Finding& f : found)
      if (f.keep && f.kind == "kod") f.size > room ? void(f.keep = false) : void(room -= f.size);
    if (std::none_of(found.begin(), found.end(), [](const Finding& f) { return f.keep; })) return;
    std::wstring name(32768, 0);
    DWORD n = (DWORD)name.size();
    name.resize(QueryFullProcessImageNameW(process, 0, name.data(), &n) ? n : 0);
    name.erase(0, name.find_last_of(L'\\') + 1);
    const std::wstring dir = folder + L"\\" + name + L"-" + std::to_wstring(q.pid);
    CreateDirectoryW(folder.c_str(), nullptr), CreateDirectoryW(dir.c_str(), nullptr);
    for (Finding& f : found) {  // tarayıcının raporunda olmayanlar olduğu gibi yazılır
      if (!f.keep || f.rep) continue;
      const auto b = read(f.at, f.size);
      const std::wstring to = dir + L"\\" + widen(f.kind + "-" + hex(f.at) + "." + f.ext);
      const HANDLE h = CreateFileW(to.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
      if (h == INVALID_HANDLE_VALUE) continue;
      DWORD k = 0;
      const bool ok = WriteFile(h, b.data(), (DWORD)b.size(), &k, nullptr) && k == b.size();
      CloseHandle(h);
      if (ok) f.dump = narrow(to);
      else DeleteFileW(to.c_str());
    }
    const std::string base = shortPath(dir);
    if (base.empty()) return;
    for (auto* r : rep.moduleReports) {
      const auto f = std::find_if(found.begin(), found.end(), [&](const Finding& x) { return x.rep == r && x.keep; });
      if (f == found.end() && r->status == pesieve::SCAN_SUSPICIOUS) r->status = pesieve::SCAN_NOT_SUSPICIOUS;
    }
    pesieve::ResultsDumper d(base, true);
    const std::unique_ptr<pesieve::ProcessDumpReport> all(d.dumpDetectedModules(process, false, rep, pesieve::PE_DUMP_AUTO, pesieve::PE_IMPREC_AUTO, false));
    if (!all) return;
    for (const auto* m : Dumps::list(*all)) {
      for (const std::string& side : {m->hooksTagFileName, m->patternsTagFileName, m->impListFileName, m->notRecoveredFileName, m->iatHooksFileName})
        if (!side.empty()) DeleteFileW(widen(side, CP_ACP).c_str());
      if (!m->isDumped) continue;
      const std::wstring was = widen(m->dumpFileName, CP_ACP);
      auto f = std::find_if(found.begin(), found.end(), [&](const Finding& x) { return x.keep && x.dump.empty() && x.rep && x.at == m->moduleStart; });
      if (f == found.end()) f = std::find_if(found.begin(), found.end(), [&](const Finding& x) { return x.keep && x.dump.empty() && x.rep && (uint64_t)(uintptr_t)x.rep->module == m->moduleStart; });
      if (f == found.end()) { DeleteFileW(was.c_str()); continue; }
      std::string file = text(fileOf(f->rep->moduleFile)), ext = f->ext;
      if (ext.empty()) {
        const size_t k = file.rfind('.');
        ext = k == file.npos ? "bin" : file.substr(k + 1), file.resize(std::min(k, file.size()));
      } else {
        file = f->kind;
      }
      const std::wstring to = dir + L"\\" + widen(file + "-" + hex(f->at) + "." + ext);
      if (MoveFileExW(was.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING)) f->dump = narrow(to);
    }
    RemoveDirectoryW((dir + L"\\process_" + std::to_wstring(q.pid)).c_str());
    RemoveDirectoryW(dir.c_str());  // hiçbir şey yazılmadıysa
  }
};

}  // namespace

void scan(const Request& q, const std::wstring& folder, const std::function<void(const std::string&)>& write) {
  const ULONGLONG t0 = GetTickCount64();
  static const bool ready = (pesieve::util::set_debug_privilege(), g_Matcher.initShellcodePatterns(), true);
  (void)ready;
  std::string state = "tamam", about;
  size_t modules = 0;
  const HANDLE h = OpenProcess(SYNCHRONIZE | PROCESS_VM_READ | PROCESS_QUERY_INFORMATION, FALSE, q.pid);
  if (!h) {
    state = GetLastError() == ERROR_ACCESS_DENIED ? "izin" : "yok";
  } else if (WaitForSingleObject(h, 0) == WAIT_OBJECT_0) {
    state = "yok";
  } else {
    setOwn(q.pid, q.own, q.hidden, q.ending);
    pesieve::t_params p{};
    p.pid = q.pid, p.quiet = true, p.out_filter = pesieve::OUT_NO_DIR;
    p.dotnet_policy = pesieve::PE_DNET_NONE, p.imprec_mode = pesieve::PE_IMPREC_AUTO;
    p.shellcode = pesieve::SHELLC_PATTERNS, p.obfuscated = pesieve::OBFUSC_NONE, p.threads = true;
    p.iat = pesieve::PE_IATS_CLEAN_SYS_FILTERED, p.data = pesieve::PE_DATA_SCAN_NO_DEP, p.use_cache = true;
    try {
      pesieve::ProcessScanner scanner(h, false, p);
      const std::unique_ptr<pesieve::ProcessScanReport> rep(scanner.scanRemote());
      if (!rep) throw std::runtime_error("");
      modules = rep->generateSummary().scanned;
      Scan s(q, *rep, h);
      s.all();
      if (WaitForSingleObject(h, 0) == WAIT_OBJECT_0) {  // taranırken kapandı: okunamayan yerler bulgu değildir
        std::erase_if(s.found, [](const Finding& f) { return f.kind == "dosyasiz" || f.kind == "baslik"; });
        if (s.found.empty()) state = "yok";
      }
      about = rep->isManagedProcess() ? ".NET" : s.engine();
      if (q.dump && !folder.empty()) s.dump(folder);
      for (auto& f : s.found) {
        std::string l = line({"U", hex(q.pid), f.kind, hex(f.at), hex(f.size), f.module.empty() && f.rep ? text(f.rep->moduleFile) : f.module, f.dump});
        for (auto& m : f.more) l += "\t" + escaped(m);
        write(l);
        for (auto& y : f.patches) write(y);
      }
    } catch (const std::exception&) {
      state = WaitForSingleObject(h, 0) == WAIT_OBJECT_0 ? "yok" : "hata";
    }
  }
  if (h) CloseHandle(h);
  write(line({"S", state, hex(modules), hex(GetTickCount64() - t0), about}));
}

}  // namespace nester::sieve
