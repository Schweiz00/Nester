#include "bellek.h"

#include <dbghelp.h>
#include <psapi.h>

#include <algorithm>

namespace nester::sieve {
namespace {

DWORD g_pid = 0;
bool g_ending = false;
std::vector<Own> g_own;  // adrese göre sıralı
std::vector<Area> g_hidden;

bool mine(HANDLE p) { return g_pid && GetProcessId(p) == g_pid; }

// Nöbetçi sayfayı okumak nöbetini kaldırır: yığını artık büyüyemeyen iş parçacığı sonradan çöker
bool guarded(HANDLE p, uint64_t at, uint64_t end, bool& first) {
  const uint64_t from = at;
  for (MEMORY_BASIC_INFORMATION m; at < end && VirtualQueryEx(p, (void*)(uintptr_t)at, &m, sizeof m) == sizeof m; at = (uint64_t)(uintptr_t)m.BaseAddress + m.RegionSize) {
    if (m.State == MEM_COMMIT && m.Protect & PAGE_GUARD) return first = at == from, true;
    if (!m.RegionSize) break;
  }
  return false;
}
bool local(const std::wstring& w) { return w.size() > 2 && (w[0] | 32) >= L'a' && (w[0] | 32) <= L'z' && w[1] == L':' && (w[2] == L'\\' || w[2] == L'/'); }
DWORD give(const std::wstring& w, char* to, DWORD n) {
  const std::string s = shortPath(w, n);
  if (s.empty()) return SetLastError(ERROR_INSUFFICIENT_BUFFER), 0;
  memcpy(to, s.c_str(), s.size() + 1);
  return (DWORD)s.size();
}

}  // namespace

void setOwn(DWORD pid, std::vector<Own> own, std::vector<Area> hidden, bool ending) {
  std::sort(own.begin(), own.end(), [](const Own& a, const Own& b) { return a.at < b.at; });
  g_pid = pid, g_own = std::move(own), g_hidden = std::move(hidden), g_ending = ending;
}

std::wstring widen(const std::string& s, UINT cp) {
  std::wstring r(s.size() + 1, 0);
  r.resize(s.empty() ? 0 : MultiByteToWideChar(cp, 0, s.data(), (int)s.size(), r.data(), (int)r.size()));
  return r;
}
std::string narrow(const std::wstring& w, UINT cp) {
  std::string r(w.size() * 3 + 1, 0);
  r.resize(w.empty() ? 0 : WideCharToMultiByte(cp, 0, w.data(), (int)w.size(), r.data(), (int)r.size(), nullptr, nullptr));
  return r;
}
std::string shortPath(const std::wstring& w, size_t room) {
  auto fits = [&](const std::wstring& x) {
    const std::string s = narrow(x, CP_ACP);
    return s.size() < room && widen(s, CP_ACP) == x ? s : std::string();
  };
  if (std::string s = fits(w); !s.empty()) return s;
  const bool device = w.starts_with(L"\\Device\\HarddiskVolume");
  if (!device && !local(w)) return {};
  const std::wstring head = device ? L"\\\\?\\GLOBALROOT" : L"\\\\?\\";
  std::wstring s(32768, 0);
  const DWORD n = GetShortPathNameW((head + w).c_str(), s.data(), (DWORD)s.size());
  if (!n || n >= s.size()) return {};
  s.resize(n);
  return fits(s.substr(std::min(head.size(), s.size())));
}

// ---------------------------------------------------------------- PE-sieve'in çağırdıkları (uyarla.h)

BOOL WINAPI readMemory(HANDLE p, LPCVOID at, LPVOID to, SIZE_T n, SIZE_T* got) {
  const uint64_t from = (uint64_t)(uintptr_t)at;
  if (got) *got = 0;
  const bool own = mine(p);
  if (bool first = false; !(own && g_ending) && guarded(p, from, from + n, first)) return SetLastError(first ? ERROR_NOACCESS : ERROR_PARTIAL_COPY), FALSE;
  SIZE_T k = 0;
  const BOOL ok = ReadProcessMemory(p, at, to, n, &k);
  const DWORD e = GetLastError();
  if (own)
    for (auto i = std::lower_bound(g_own.begin(), g_own.end(), from, [](const Own& o, uint64_t a) { return o.at < a; }); i != g_own.end() && i->at - from < k; ++i)
      if (uint8_t& b = ((uint8_t*)to)[i->at - from]; b == i->now) b = i->was;
  if (got) *got = k;
  return SetLastError(e), ok;
}
SIZE_T WINAPI queryMemory(HANDLE p, LPCVOID at, MEMORY_BASIC_INFORMATION* m, SIZE_T n) {
  const SIZE_T r = VirtualQueryEx(p, at, m, n);
  if (r != sizeof *m || !mine(p)) return r;
  const uint64_t a = (uint64_t)(uintptr_t)m->AllocationBase;
  if (a && std::any_of(g_hidden.begin(), g_hidden.end(), [&](const Area& x) { return a >= x.at && a < x.at + x.size; })) m->State = MEM_FREE, m->Protect = PAGE_NOACCESS, m->Type = 0;
  return r;
}
// Denetim hiçbir sürecin belleğini değiştirmez
BOOL WINAPI protectMemory(HANDLE, LPVOID, SIZE_T, DWORD, DWORD*) { return SetLastError(ERROR_ACCESS_DENIED), FALSE; }
// Kapanırken bekletilen programın çıkış kodu bellidir ama belleği yerindedir: süreç nesnesi bitene kadar çalışıyor sayılır
BOOL WINAPI exitCode(HANDLE p, DWORD* code) {
  if (WaitForSingleObject(p, 0) != WAIT_TIMEOUT) return GetExitCodeProcess(p, code);
  return *code = STILL_ACTIVE, TRUE;
}
// Çağıran, dizisine sığmayan modülleri de sayıyor; sığmayanlar bellek taramasında bulunur
BOOL WINAPI listModules(HANDLE p, HMODULE* m, DWORD room, DWORD* need, DWORD filter) {
  const BOOL ok = EnumProcessModulesEx(p, m, room, need, filter);
  if (ok && *need > room) *need = room;
  return ok;
}

// Modülün dosyası, Windows'un o adrese eşlediği dosyadır: süreç adını kendi belleğinde tutar ve istediğini yazabilir, dosyası da program
// çalışırken yenilenmiş olabilir. Eşlenen dosya yoksa (belleğe elle yerleştirilmiş) sürecin yazdığı ad geçer; o da yalnız bu bilgisayardaki
// bir dosyaysa: "\\\\sunucu\\x" yazan bir programı denetlerken oraya bağlanılmaz
std::wstring loadedName(HANDLE p, HMODULE m) {
  std::wstring w(32768, 0);
  w.resize(GetModuleFileNameExW(p, m, w.data(), (DWORD)w.size()));
  for (const wchar_t* h : {L"\\\\?\\", L"\\??\\"})
    if (w.starts_with(h)) w.erase(0, 4);
  return local(w) ? w : L"";
}
std::wstring mappedPath(HANDLE p, const void* at) {
  std::wstring w(32768, 0);
  w.resize(GetMappedFileNameW(p, (void*)at, w.data(), (DWORD)w.size()));
  static const std::vector<std::pair<std::wstring, std::wstring>> drives = [] {
    std::vector<std::pair<std::wstring, std::wstring>> v;
    for (wchar_t c = L'A'; c <= L'Z'; c++) {
      wchar_t to[512], d[] = {c, L':', 0};
      if (QueryDosDeviceW(d, to, 512)) v.push_back({std::wstring(to) + L"\\", std::wstring(d) + L"\\"});
    }
    return v;
  }();
  for (auto& [device, drive] : drives)
    if (w.starts_with(device)) return drive + w.substr(device.size());
  return w.starts_with(L"\\Device\\HarddiskVolume") ? w : L"";
}
std::wstring trueName(HANDLE p, HMODULE m) {
  const std::wstring w = mappedPath(p, m);
  return !w.empty() && GetFileAttributesW((local(w) ? L"\\\\?\\" + w : L"\\\\?\\GLOBALROOT" + w).c_str()) != INVALID_FILE_ATTRIBUTES ? w : loadedName(p, m);
}
DWORD WINAPI moduleName(HANDLE p, HMODULE m, char* to, DWORD n) {
  const std::wstring w = trueName(p, m);
  return w.empty() ? 0 : give(w, to, n);
}
DWORD WINAPI mappedName(HANDLE p, void* at, char* to, DWORD n) {
  std::wstring w(32768, 0);
  w.resize(GetMappedFileNameW(p, at, w.data(), (DWORD)w.size()));
  return w.empty() ? 0 : give(w, to, n);
}
HANDLE WINAPI openFile(const char* path, DWORD access, DWORD share, SECURITY_ATTRIBUTES* sa, DWORD how, DWORD flags, HANDLE like) {
  const std::wstring w = widen(path, CP_ACP);
  if (!local(w)) return SetLastError(ERROR_BAD_PATHNAME), INVALID_HANDLE_VALUE;
  if (!(access & GENERIC_WRITE)) share |= FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
  const HANDLE h = CreateFileW(w.c_str(), access, share, sa, how, flags | SECURITY_SQOS_PRESENT | SECURITY_ANONYMOUS, like);
  if (h == INVALID_HANDLE_VALUE || GetFileType(h) == FILE_TYPE_DISK) return h;
  return CloseHandle(h), SetLastError(ERROR_BAD_PATHNAME), INVALID_HANDLE_VALUE;
}

// Semboller de yalnız bu bilgisayardaki dosyalardan okunur: dosyanın içinde yazan yola ya da sembol sunucusuna gidilmez
DWORD WINAPI symbolOptions(DWORD o) {
  return SymSetOptions(o | SYMOPT_DEFERRED_LOADS | SYMOPT_IGNORE_CVREC | SYMOPT_IGNORE_NT_SYMPATH | SYMOPT_DISABLE_SYMSRV_AUTODETECT | SYMOPT_NO_PROMPTS | SYMOPT_EXACT_SYMBOLS);
}
BOOL WINAPI startSymbols(HANDLE p, const char*, BOOL) {
  wchar_t dir[MAX_PATH] = L"";
  GetSystemDirectoryW(dir, MAX_PATH);
  if (!SymInitializeW(p, dir, FALSE)) return FALSE;
  std::vector<HMODULE> m(4096);
  DWORD need = 0;
  if (!listModules(p, m.data(), (DWORD)(m.size() * sizeof m[0]), &need, LIST_MODULES_ALL)) return TRUE;
  m.resize(need / sizeof m[0]);
  for (const HMODULE x : m)
    if (MODULEINFO i{}; GetModuleInformation(p, x, &i, sizeof i))
      if (const std::wstring w = trueName(p, x); local(w)) SymLoadModuleExW(p, nullptr, w.c_str(), nullptr, (DWORD64)(uintptr_t)x, i.SizeOfImage, nullptr, 0);
  return TRUE;
}

}  // namespace nester::sieve
