// nester-ayikla64 / nester-ayikla32: x64dbg'nin hata ayıklama motorunu penceresiz çalıştırır, Neşter'le borudan satır satır konuşur.
//
// Gelen satır  : NO \t komut \t alan...            alanlarda \t \n \r \\ kaçışlıdır, sayılar onaltılıktır
// Giden yanıt  : = \t NO \t 1|0 \t alan...         0 ise ilk alan nedendir
// Giden olaylar:
//   P pid taban yol         süreç başladı              p kod                    süreç bitti
//   H taban boy             incelenen modül yüklendi   h                        modül çıkarıldı
//   M taban boy yol         modül yüklendi             m taban                  modül çıkarıldı
//   T tid giriş             iş parçacığı başladı       t tid kod                bitti
//   D durum neden adres tid ek                         durum: calisiyor, durdu, bitti
//   X kod adres ilk tid a b istisna                    S metin                  OutputDebugString
//   O metin                 programın çıktısı          L metin                  x64dbg'nin günlüğü
//   C, F, R, B, A           toplanan çağrılar, fonksiyonlar, dönüşler, bloklar, adlar (nokta.cpp)
//   W adres komut sayı tid  izlenen adrese erişen komut
//   Q, Y, N, I              arama sonuçları, betik, sorular, iz kaydı (pencere.h)
//   K durum ...             istenen değerlerle çağrılan fonksiyonun sonucu (cagri.h)
//   Z ...                   bellek denetiminin satırları (denetim.h, suzgec/satir.h)
#include <windows.h>
#include <shellapi.h>
#include <tlhelp32.h>

#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <map>
#include <set>
#include <thread>

#include "bridge/bridgemain.h"
#include "dbg/_plugins.h"
#include "dbg/_dbgfunctions.h"
#include "cagri.h"
#include "ceviri.h"
#include "denetim.h"
#include "nokta.h"
#include "pencere.h"
#include "tara.h"

extern "C" {
__declspec(dllimport) void NesterSetEventHandler(void* f);
__declspec(dllimport) void NesterSetBreakHandler(void* f);
__declspec(dllimport) void NesterSetStdHandles(HANDLE in, HANDLE out);
__declspec(dllimport) bool SetHardwareBreakPoint(ULONG_PTR a, DWORD reg, DWORD type, DWORD size, void* cb);
__declspec(dllimport) bool DeleteHardwareBreakPoint(DWORD reg);
__declspec(dllimport) bool GetUnusedHardwareBreakPointRegister(DWORD* reg);
}

using namespace nokta;
using Strings = std::vector<std::string>;

// ---------------------------------------------------------------- yazılar

static std::string narrow(const std::wstring& w) {
  std::string r(w.size() * 3 + 1, 0);
  r.resize(w.empty() ? 0 : WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), r.data(), (int)r.size(), nullptr, nullptr));
  return r;
}
static std::wstring widen(const std::string& s) {
  std::wstring r(s.size() + 1, 0);
  r.resize(s.empty() ? 0 : MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), r.data(), (int)r.size()));
  return r;
}

namespace nokta {
std::string hex(u64 v) {
  char b[20];
  int i = 20;
  do b[--i] = "0123456789ABCDEF"[v & 15], v >>= 4; while (v);
  return std::string(b + i, 20 - i);
}
std::string escape(const std::string& s) {
  std::string r;
  r.reserve(s.size());
  for (char c : s) {
    if (c == '\t') r += "\\t";
    else if (c == '\n') r += "\\n";
    else if (c == '\r') r += "\\r";
    else if (c == '\\') r += "\\\\";
    else if (c) r += c;
  }
  return r;
}
double clockMs() {
  static LARGE_INTEGER f, t0 = [] { LARGE_INTEGER t; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&t); return t; }();
  LARGE_INTEGER t;
  QueryPerformanceCounter(&t);
  return (double)(t.QuadPart - t0.QuadPart) * 1000.0 / (double)f.QuadPart;
}
}  // namespace nokta

static std::string unescape(const std::string& s) {
  std::string r;
  for (size_t i = 0; i < s.size(); i++) {
    if (s[i] != '\\' || i + 1 >= s.size()) { r += s[i]; continue; }
    const char c = s[++i];
    r += c == 't' ? '\t' : c == 'n' ? '\n' : c == 'r' ? '\r' : c;
  }
  return r;
}
static Strings split(const std::string& s, char c) {
  Strings r;
  for (size_t i = 0;;) {
    const size_t k = s.find(c, i);
    r.push_back(s.substr(i, k == std::string::npos ? k : k - i));
    if (k == std::string::npos) return r;
    i = k + 1;
  }
}
static u64 num(const std::string& s) { return std::strtoull(s.c_str(), nullptr, 16); }
static std::string bytes(const std::string& h) {
  std::string r;
  auto d = [](char c) { return c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : -1; };
  for (size_t i = 0; i + 1 < h.size(); i += 2) {
    if (d(h[i]) < 0 || d(h[i + 1]) < 0) return {};
    r += (char)(d(h[i]) << 4 | d(h[i + 1]));
  }
  return r;
}
static std::string dump(const u8* p, size_t n) {
  std::string r(n * 2, 0);
  for (size_t i = 0; i < n; i++) r[i * 2] = "0123456789ABCDEF"[p[i] >> 4], r[i * 2 + 1] = "0123456789ABCDEF"[p[i] & 15];
  return r;
}

// ---------------------------------------------------------------- çıkış borusu

static struct Out {
  HANDLE h = nullptr;
  std::mutex m;
  std::condition_variable cv;
  std::string buf;
  bool now = false, stop = false;
  std::thread t;
  void run() {
    std::unique_lock l(m);
    for (;;) {
      cv.wait_for(l, std::chrono::milliseconds(20), [&] { return now || stop || buf.size() > (1u << 18); });
      std::string b;
      b.swap(buf);
      const bool last = stop;
      now = false;
      l.unlock();
      for (size_t i = 0; i < b.size();) {
        DWORD k = 0;
        if (!WriteFile(h, b.data() + i, (DWORD)std::min<size_t>(b.size() - i, 1u << 16), &k, nullptr)) ExitProcess(3);  // Neşter kapanmış
        i += k;
      }
      l.lock();
      if (last && buf.empty()) return;
    }
  }
} g_out;

void nokta::send(const std::string& line, bool now) {
  std::lock_guard l(g_out.m);
  g_out.buf += line, g_out.buf += '\n';
  if (now) g_out.now = true, g_out.cv.notify_one();
}

// ---------------------------------------------------------------- durum

static Collector g_col;
static bool g_collect = false, g_attached = false;
static std::atomic<bool> g_running = false, g_alive = false, g_quit = false;
static std::wstring g_home;  // x64dbg'nin ayar ve kayıt klasörü
static std::atomic<bool> g_started = false, g_ended = false, g_ready = false;  // süreç açıldı, bitti; yardımcı hazır
static std::string g_reason, g_lastReason;  // son durmanın nedeni; bildirilmişi
static u64 g_reasonAt = 0;
static std::atomic<Addr> g_until = 0;  // "kadar" ile konan tek seferlik nokta
static std::atomic<bool> g_untilCall = false;  // onu "cagir" koydu: çağrılan fonksiyonun başı
static std::atomic<bool> g_leave = false;  // "cik": ret komutunun üstünde durunca o da yürütülsün
static std::string g_lastLog, g_refused, g_captured;
static bool g_capture = false;
static int g_markNext = 0, g_markSeen = 0;
static std::condition_variable g_markCv;
static std::mutex g_stateLock;
static std::mutex g_flowLock;  // "çalışıyor" ile "durdu" haberleri sırasıyla gitsin
static std::set<std::string> g_events;  // program bu olaylarda durur
struct Module { Addr base = 0; u32 size = 0; std::string path; };
static std::vector<Module> g_mods;
static std::map<std::pair<DWORD, Addr>, int> g_exCount;

struct Stop { u32 rva = 0; std::string condition, log; bool silent = false; std::string api; };  // api: yer, içe aktarma tablosunda; nokta API'nin kendisine konur
static std::vector<Stop> g_stops, g_stopPlan;  // incelenen dosya yüklenince konacak durma noktaları
struct Menu { int id = 0, parent = 0; bool entry = false; std::string title; };
static std::vector<Menu> g_menu;               // eklentilerin menüleri: Neşter kendi sayfasında gösterir
static int g_menuNext = 256;

static HANDLE process() { return DbgGetProcessHandle(); }
void nokta::hideOwn(Addr a, void* buf, size_t n) { g_col.hide(a, buf, n); }
std::vector<std::pair<Addr, u8>> nokta::ownPoints() { return g_col.points(); }

static u32 imageSize(HANDLE h, Addr base) {
  IMAGE_DOS_HEADER d{};
  IMAGE_NT_HEADERS n{};
  if (!readMem(h, base, &d, sizeof d) || d.e_magic != IMAGE_DOS_SIGNATURE || !readMem(h, base + d.e_lfanew, &n, sizeof n)) return 0;
  return n.OptionalHeader.SizeOfImage;
}

std::string nokta::addressName(Addr a) {
  char mod[MAX_MODULE_SIZE] = "", lab[MAX_LABEL_SIZE] = "";
  if (!DbgFunctions()->ModNameFromAddr(a, mod, true)) return {};
  DbgGetLabelAt(a, SEG_DEFAULT, lab);
  return escape(mod) + '\t' + escape(lab);
}
std::vector<Addr> nokta::userBreakpoints() {
  std::vector<Addr> r;
  BPMAP m{};
  if (DbgGetBpList(bp_normal, &m) > 0) {
    for (int i = 0; i < m.count; i++) if (m.bp[i].enabled) r.push_back(m.bp[i].addr);
    BridgeFree(m.bp);
  }
  return r;
}

u32 nokta::shownThread() {
  const DWORD t = GetThreadId(DbgGetThreadHandle());
  return t ? t : DbgGetThreadId();
}
static Addr current(DWORD* tid = nullptr) {
  if (tid) *tid = shownThread();
  CONTEXT c{};
  c.ContextFlags = CONTEXT_CONTROL;
  if (!GetThreadContext(DbgGetThreadHandle(), &c)) return 0;
#ifdef _WIN64
  return c.Rip;
#else
  return c.Eip;
#endif
}

// Program hiç uyanmıyorsa duraklatma, içinde yardımcı bir iş parçacığı açarak olur. Gösterilecek olan o değil, programın kendi iş parçacığıdır
static void ownThread(DWORD& tid, Addr& at) {
  static const Addr helper = (Addr)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "DbgUiRemoteBreakin");
  THREADLIST t{};
  DbgGetThreadList(&t);
  const THREADALLINFO *mine = nullptr, *first = nullptr;
  for (int i = 0; i < t.count; i++) {
    const THREADALLINFO& x = t.list[i];
    if (x.BasicInfo.ThreadId == tid) mine = &x;
    if (x.BasicInfo.ThreadStartAddress != helper && (!first || x.BasicInfo.ThreadNumber < first->BasicInfo.ThreadNumber)) first = &x;
  }
  if (mine && first && helper && mine->BasicInfo.ThreadStartAddress == helper && DbgCmdExecDirect(("switchthread " + hex(first->BasicInfo.ThreadId) + ", quiet").c_str())) at = current(&tid);
  if (t.list) BridgeFree(t.list);
}

extern "C" __declspec(dllexport) const char* _gui_translate_text(const char* s);
static void setReason(const std::string& r, u64 at = 0) {
  std::lock_guard l(g_stateLock);
  g_reason = r, g_reasonAt = at;
}
void cagri::ended() { setReason("cagri"); }

// ---------------------------------------------------------------- x64dbg'nin bildirimleri

static std::string cmdText(const std::string& s) {  // x64dbg komutunda tırnak içine girecek yazı
  std::vector<char> b(s.size() * 4 + 16);
  return DbgFunctions()->CommandEscape(s.c_str(), b.data(), b.size()) ? std::string(b.data()) : s;
}
// \1RVA\2: incelenen dosyanın içinden bir yer (Neşter'in bildiği bir ad); modülün o anki adresiyle yazılır
static std::string placed(const std::string& s) {
  std::string r;
  for (size_t i = 0; i < s.size(); i++) {
    const size_t e = s[i] == 1 ? s.find('\2', i) : s.npos;
    if (e == s.npos) { r += s[i]; continue; }
    r += hex(g_col.base() + strtoull(s.c_str() + i + 1, nullptr, 16)), i = e;
  }
  return r;
}
// İfadede hiçbir yerde bulunmayan ilk ad; yoksa boş
static std::string unknownName(const std::string& s) {
  auto part = [](char c) { return isalnum((u8)c) || strchr("_?@$:.", c); };
  for (size_t i = 0; i < s.size();) {
    if (s[i] == '"') { i = std::min(s.find('"', i + 1), s.size() - 1) + 1; continue; }
    if (!part(s[i])) { i++; continue; }
    size_t e = i;
    while (e < s.size() && s[e] && part(s[e])) e++;
    const std::string w = s.substr(i, e - i);
    i = e;
    while (e < s.size() && s[e] == ' ') e++;
    bool ok = true;
    if ((isalpha((u8)w[0]) || strchr("_?@$", w[0])) && !(e < s.size() && s[e] == '(')) DbgEval(w.c_str(), &ok);
    if (!ok) return w;
  }
  return {};
}
static bool setPoint(Addr at, const Stop& s) {
  const std::string a = hex(at);
  g_col.drop(at, 1);
  if (!(DbgGetBpxTypeAt(at) & bp_normal) && !DbgCmdExecDirect(("bp " + a).c_str())) return false;
  // Durmayan nokta: kendi koşulu hep yanlış, günlüğe yazma koşulu kullanıcınınki
  DbgCmdExecDirect(("bpcond " + a + ", \"" + (s.silent ? "0" : cmdText(placed(s.condition))) + "\"").c_str());
  DbgCmdExecDirect(("SetBreakpointLogCondition " + a + ", \"" + cmdText(s.silent ? placed(s.condition) : "") + "\"").c_str());
  DbgCmdExecDirect(("bplog " + a + ", \"" + cmdText(placed(s.log)) + "\"").c_str());
  return true;
}

// API noktaları: tablo sistem durağında dolmuştur; sonradan yüklenen modülde API'nin adıyla aranır
static void setApiPoints() {
  for (const Stop& s : g_stops) {
    if (s.api.empty() || !g_col.base()) continue;
    Addr at = 0;
    readMem(process(), g_col.base() + s.rva, &at, sizeof at);
    char mod[MAX_MODULE_SIZE] = "";
    bool ok = at && DbgFunctions()->ModNameFromAddr(at, mod, true);
    if (!ok) at = (Addr)DbgEval(s.api.c_str(), &ok);
    if (ok && at) setPoint(at, s);
  }
}

static void onModule(Addr base, const std::string& path, bool main) {
  const u32 size = imageSize(process(), base);
  {
    std::lock_guard l(g_stateLock);
    g_mods.push_back({base, size, path});
  }
  send("M\t" + hex(base) + '\t' + hex(size) + '\t' + escape(path));
  if (!g_col.wants(path) || g_col.base()) return;
  g_col.loaded(process(), base, size);
  send("H\t" + hex(base) + '\t' + hex(size), true);
  for (const Stop& s : g_stops)
    if (s.api.empty()) setPoint(base + s.rva, s);
  if (!main || g_attached) setApiPoints();
  // Ana program başlarken yükleyici daha işini bitirmedi: noktalar sistem durağında konur
  if (g_collect && g_running && (!main || g_attached)) g_col.arm();
}

// Tek seferlik noktayı motor kendisi koyar; adından ne olduğu anlaşılır
static const char* entryKind(const std::string& name) {
  auto is = [&](const char* s) { return name.starts_with(_gui_translate_text(s)); };
  return is("TLS Callback") ? "tls" : name.starts_with("DllMain") ? "dllmain" : is("Thread Entry") ? "is-giris" : is("entry breakpoint") ? "giris" : "nokta";
}

static void onMain(std::function<void()> f);
static std::atomic<bool> g_everyException = false;  // yakalanacak istisnalarda da dur

static void callback(CBTYPE t, void* p) {
  switch (t) {
    case CB_CREATEPROCESS: {
      auto* x = (PLUG_CB_CREATEPROCESS*)p;
      g_alive = true, g_running = true, g_started = true;
      send("P\t" + hex(x->fdProcessInfo->dwProcessId ? x->fdProcessInfo->dwProcessId : DbgGetProcessId()) + '\t' + hex((Addr)x->CreateProcessInfo->lpBaseOfImage) + '\t' + escape(x->DebugFileName), true);
      onModule((Addr)x->CreateProcessInfo->lpBaseOfImage, x->DebugFileName, true);
      break;
    }
    case CB_LOADDLL: {
      auto* x = (PLUG_CB_LOADDLL*)p;
      onModule((Addr)x->LoadDll->lpBaseOfDll, x->modInfo->ImageName, false);
      if (g_events.count("DllLoad")) setReason("modul", (Addr)x->LoadDll->lpBaseOfDll);
      break;
    }
    case CB_UNLOADDLL: {
      const Addr b = (Addr)((PLUG_CB_UNLOADDLL*)p)->UnloadDll->lpBaseOfDll;
      send("m\t" + hex(b));
      if (b == g_col.base()) g_col.unloaded(), send("h");
      if (g_events.count("DllUnload")) setReason("modul-cikti", b);
      std::lock_guard l(g_stateLock);
      std::erase_if(g_mods, [&](const Module& m) { return m.base == b; });
      break;
    }
    case CB_SYSTEMBREAKPOINT:
      setReason("sistem");
      setApiPoints();
      if (g_collect) g_col.arm();
      send("D\tcalisiyor", true);
      break;
    case CB_CREATETHREAD: {
      auto* x = (PLUG_CB_CREATETHREAD*)p;
      send("T\t" + hex(x->dwThreadId) + '\t' + hex((Addr)x->CreateThread->lpStartAddress));
      denetim::threadStarted((Addr)x->CreateThread->lpStartAddress);
      if (g_events.count("ThreadStart")) setReason("is-basladi", x->dwThreadId);
      break;
    }
    case CB_EXITTHREAD: {
      auto* x = (PLUG_CB_EXITTHREAD*)p;
      g_col.threadGone(x->dwThreadId), cagri::threadGone(x->dwThreadId);
      send("t\t" + hex(x->dwThreadId) + '\t' + hex(x->ExitThread->dwExitCode));
      if (g_events.count("ThreadEnd")) setReason("is-bitti", x->dwThreadId);
      break;
    }
    case CB_OUTPUTDEBUGSTRING: {
      const OUTPUT_DEBUG_STRING_INFO& d = *((PLUG_CB_OUTPUTDEBUGSTRING*)p)->DebugString;
      std::string b(std::min<size_t>(d.nDebugStringLength, 4096) * (d.fUnicode ? 2 : 1), 0);
      if (b.empty() || !readMem(process(), (Addr)d.lpDebugStringData, b.data(), b.size())) break;
      std::wstring w;
      if (d.fUnicode) w.assign((const wchar_t*)b.data(), b.size() / 2);
      else w.resize(b.size()), w.resize(MultiByteToWideChar(CP_ACP, 0, b.data(), (int)b.size(), w.data(), (int)w.size()));
      while (!w.empty() && !w.back()) w.pop_back();
      // Windows aynı yazıyı iki üç kez bildirir (geniş ve dar hâli, iki istisna): art arda gelen aynısı bir kez yazılır
      static std::wstring last;
      static ULONGLONG at = 0;
      const ULONGLONG now = GetTickCount64();
      if (w != last || now - at > 50) send("S\t" + escape(narrow(w)));
      last = std::move(w), at = now;
      if (g_events.count("DebugStrings")) setReason("metin");
      break;
    }
    case CB_DEBUGEVENT: {
      const DEBUG_EVENT& e = *((PLUG_CB_DEBUGEVENT*)p)->DebugEvent;
      if (e.dwDebugEventCode != EXCEPTION_DEBUG_EVENT) break;
      const auto& r = e.u.Exception.ExceptionRecord;
      if (r.ExceptionCode == (DWORD)STATUS_BREAKPOINT || r.ExceptionCode == (DWORD)STATUS_SINGLE_STEP || r.ExceptionCode == 0x4000001F || r.ExceptionCode == 0x4000001E || r.ExceptionCode == 0x406D1388) break;
      if (e.u.Exception.dwFirstChance && ++g_exCount[{r.ExceptionCode, (Addr)r.ExceptionAddress}] > 20) break;
      send("X\t" + hex(r.ExceptionCode) + '\t' + hex((Addr)r.ExceptionAddress) + '\t' + (e.u.Exception.dwFirstChance ? '1' : '0') + '\t' + hex(e.dwThreadId) + '\t' + hex(r.NumberParameters > 0 ? r.ExceptionInformation[0] : 0) + '\t' + hex(r.NumberParameters > 1 ? r.ExceptionInformation[1] : 0));
      if (!e.u.Exception.dwFirstChance || g_everyException) setReason("istisna", r.ExceptionCode);
      break;
    }
    case CB_BREAKPOINT: {
      const BRIDGEBP& b = *((PLUG_CB_BREAKPOINT*)p)->breakpoint;
      setReason(b.type == bp_hardware ? "donanim" : b.type == bp_memory ? "bellek" : b.type == bp_exception ? "istisna" : b.type == bp_dll ? "modul" : g_until && b.addr == g_until ? g_untilCall ? "cagri-ic" : "imlec" : b.singleshoot ? entryKind(b.name) : "nokta", b.addr);
      if (b.addr == g_until) g_until = 0;
      g_col.mark(b.addr);
      break;
    }
    case CB_PAUSEDEBUG: {
      std::lock_guard flow(g_flowLock);
      g_running = false;
      g_col.disarm(), g_col.flush();
      cagri::fault();
      DWORD tid = 0;
      Addr a = current(&tid);
      ownThread(tid, a);
      if (g_leave.exchange(false)) {
        std::lock_guard l(g_stateLock);
        if (g_reason == "adim") {  // araya durma noktası girmedi
          onMain([] { g_running = true, DbgCmdExecDirect("sti"); });
          break;
        }
      }
      std::string s;
      {
        std::lock_guard l(g_stateLock);
        g_lastReason = g_reason;
        s = "D\tdurdu\t" + (g_reason.empty() ? "duraklatma" : g_reason) + '\t' + hex(a) + '\t' + hex(tid) + '\t' + hex(g_reasonAt);
        g_reason.clear(), g_reasonAt = 0;
      }
      send(s, true);
      break;
    }
    case CB_RESUMEDEBUG:
      break;
    case CB_EXITPROCESS:
      g_col.keepData(), g_col.flush();
      send("p\t" + hex(((PLUG_CB_EXITPROCESS*)p)->ExitProcess->dwExitCode), true);
      denetim::atExit(DbgGetProcessId());  // belleği hâlâ yerinde; olay sürdürülünce gider
      break;
    case CB_STOPDEBUG:
      g_col.processGone(), cagri::processGone();
      {
        std::lock_guard l(g_stateLock);
        g_mods.clear(), g_exCount.clear();
      }
      {
        std::lock_guard flow(g_flowLock);  // noticeRunning araya girip bitmiş programa "çalışıyor" demesin
        g_alive = false, g_running = false, g_ended = true;
        send("D\tbitti", true);
      }
      break;
    default: break;
  }
}

// ---------------------------------------------------------------- x64dbg'nin pencereden bekledikleri

static std::deque<std::function<void()>> g_jobs;  // ana iş parçacığında yapılacaklar
static std::mutex g_jobLock;
static std::condition_variable g_jobCv;
static DWORD g_mainTid = 0;
static void onMain(std::function<void()> f) {
  std::lock_guard l(g_jobLock);
  g_jobs.push_back(std::move(f));
  g_jobCv.notify_one();
}

static std::string g_notes[2];
static Addr g_sel[8] = {};

// x64dbg günlüğe yazacağı her metni önce buradan geçirir
extern "C" __declspec(dllexport) const char* _gui_translate_text(const char* s) {
  static const std::unordered_map<std::string_view, const char*> all = [] {
    std::unordered_map<std::string_view, const char*> r;
    for (auto& t : kTranslations) r.emplace(t[0], t[1]);
    return r;
  }();
  if (!s) return s;
  const auto it = all.find(s);
  return it == all.end() ? s : it->second;
}

extern "C" __declspec(dllexport) void* _gui_sendmessage(GUIMSG type, void* a, void* b) {
  if (type == GUI_SCRIPT_MSGYN) {  // yanıtlanmazsa nedeni bilinsin
    std::lock_guard l(g_stateLock);
    g_refused = a ? (const char*)a : "";
  }
  if (void* r; pencere::message(type, a, b, r)) return r;
  switch (type) {
    case GUI_ADD_MSG_TO_LOG:
    case GUI_ADD_MSG_TO_LOG_HTML:
      if (a) {
        std::lock_guard l(g_stateLock);
        static std::string rest;
        rest += (const char*)a;
        for (size_t e; (e = rest.find('\n')) != std::string::npos; rest.erase(0, e + 1)) {
          std::string t = rest.substr(0, e);
          while (!t.empty() && t.back() == '\r') t.pop_back();
          if (!t.empty() && t[0] == 1) { g_ready = true, g_markSeen = atoi(t.c_str() + 1), g_markCv.notify_all(); continue; }
          if (t.empty() || !g_ready) continue;  // motorun kendi açılış yazıları kimseyi ilgilendirmez
          g_lastLog = t;
          if (g_capture) g_captured += t + '\n';
          send("L\t" + escape(t));
        }
      }
      break;
    // Durunca kendi yerine gider (a == b); başka bir yer isteniyorsa bir komut ya da eklenti göstermek istiyordur
    case GUI_DISASSEMBLE_AT:
      g_sel[GUI_DISASSEMBLY] = (Addr)a;
      if (a && a != b && !DbgIsRunning()) send("J\tk\t" + hex((u64)a), true);
      break;
    case GUI_DUMP_AT:
      g_sel[GUI_DUMP] = (Addr)a;
      if (a && !DbgIsRunning()) send("J\tb\t" + hex((u64)a), true);
      break;
    case GUI_STACK_DUMP_AT: g_sel[GUI_STACK] = (Addr)a; break;
    case GUI_SET_GLOBAL_NOTES: g_notes[0] = a ? (const char*)a : ""; break;
    case GUI_SET_DEBUGGEE_NOTES: g_notes[1] = a ? (const char*)a : ""; break;
    case GUI_GET_GLOBAL_NOTES:
    case GUI_GET_DEBUGGEE_NOTES: {
      const std::string& s = g_notes[type == GUI_GET_DEBUGGEE_NOTES];
      char* r = nullptr;
      if (!s.empty()) r = (char*)BridgeAlloc(s.size() + 1), std::memcpy(r, s.c_str(), s.size() + 1);
      *(char**)a = r;
      break;
    }
    case GUI_SELECTION_GET: {
      const size_t w = (size_t)a;
      auto* s = (SELECTIONDATA*)b;
      if (!DbgIsDebugging() || w >= 8) return nullptr;
      s->start = s->end = g_sel[w];
      return (void*)1;
    }
    case GUI_SELECTION_SET: {
      const size_t w = (size_t)a;
      if (!DbgIsDebugging() || w >= 8) return nullptr;
      g_sel[w] = ((const SELECTIONDATA*)b)->start;
      return (void*)1;
    }
    case GUI_MENU_ADD:
    case GUI_MENU_ADD_ENTRY:
    case GUI_MENU_ADD_SEPARATOR: {
      std::lock_guard l(g_stateLock);
      g_menu.push_back({++g_menuNext, (int)(size_t)a, type != GUI_MENU_ADD, type == GUI_MENU_ADD_SEPARATOR ? "-" : b ? (const char*)b : ""});
      return (void*)(size_t)g_menuNext;
    }
    case GUI_MENU_CLEAR:
    case GUI_MENU_REMOVE: {
      std::lock_guard l(g_stateLock);
      const int id = (int)(size_t)a;
      std::vector<int> gone{id};
      for (size_t i = 0; i < gone.size(); i++)
        std::erase_if(g_menu, [&](const Menu& m) { return m.parent == gone[i] && (gone.push_back(m.id), true); });
      if (type == GUI_MENU_REMOVE) std::erase_if(g_menu, [&](const Menu& m) { return m.id == id; });
      break;
    }
    case GUI_MENU_SET_NAME:
    case GUI_MENU_SET_ENTRY_NAME: {
      std::lock_guard l(g_stateLock);
      for (Menu& m : g_menu)
        if (m.id == (int)(size_t)a) m.title = b ? (const char*)b : "";
      break;
    }
    case GUI_GET_MAIN_THREAD_ID: return (void*)(size_t)g_mainTid;
    case GUI_EXECUTE_ON_GUI_THREAD:
      if (GetCurrentThreadId() == g_mainTid) ((GUICALLBACKEX)a)(b);
      else onMain([a, b] { ((GUICALLBACKEX)a)(b); });
      break;
    case GUI_CLOSE_APPLICATION: onMain([] { g_quit = true; }); break;
    default: break;
  }
  return nullptr;
}

// ---------------------------------------------------------------- komutlar

// x64dbg'nin günlüğü başka bir iş parçacığından toplu ve gecikmeli gelir: araya konan işaret geri görününce öncesi de gelmiştir
static void waitLog() {
  std::unique_lock l(g_stateLock);
  const int n = ++g_markNext;
  l.unlock();
  _plugin_logputs(("\1" + std::to_string(n) + "\n").c_str());
  l.lock();
  g_markCv.wait_for(l, std::chrono::seconds(2), [&] { return g_markSeen >= n; });
}
static std::string lastLog() {
  waitLog();
  std::lock_guard l(g_stateLock);
  return g_lastLog;
}
template <class F> static bool logged(F f, std::string& out) {  // f'nin günlüğe yazdıkları
  waitLog();
  { std::lock_guard l(g_stateLock); g_captured.clear(), g_capture = true; }
  const bool ok = f();
  waitLog();
  std::lock_guard l(g_stateLock);
  g_capture = false, out = std::exchange(g_captured, {});
  while (!out.empty() && out.back() == '\n') out.pop_back();
  return ok;
}

static bool readAny(Addr a, u8* b, size_t n, std::vector<bool>& ok) {
  ok.assign(n, false);
  if (!g_alive) {
    if (!g_col.readKept(a, b, n)) return false;
    ok.assign(n, true);
    return true;
  }
  bool any = false;
  for (size_t i = 0; i < n;) {
    const size_t k = std::min<size_t>(n - i, 0x1000 - ((a + i) & 0xFFF));
    if (DbgMemRead(a + i, b + i, k)) std::fill(ok.begin() + i, ok.begin() + i + k, true), any = true;
    i += k;
  }
  if (any) g_col.hide(a, b, n);
  return any;
}

// Programın bağlandığı borular
static HANDLE g_childIn = nullptr;
static void capture() {
  SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
  HANDLE inR = nullptr, inW = nullptr, outR = nullptr, outW = nullptr;
  if (!CreatePipe(&inR, &inW, &sa, 0) || !CreatePipe(&outR, &outW, &sa, 0)) return;
  SetHandleInformation(inW, HANDLE_FLAG_INHERIT, 0), SetHandleInformation(outR, HANDLE_FLAG_INHERIT, 0);
  g_childIn = inW;
  NesterSetStdHandles(inR, outW);
  std::thread([outR] {
    char b[4096];
    DWORD k = 0;
    while (ReadFile(outR, b, sizeof b, &k, nullptr) && k) {
      std::string s(b, k);
      std::wstring w(k + 1, 0);
      int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, b, (int)k, w.data(), (int)w.size());
      if (n <= 0) n = MultiByteToWideChar(CP_OEMCP, 0, b, (int)k, w.data(), (int)w.size());
      w.resize(n > 0 ? n : 0);
      send("O\t" + escape(narrow(w)));
    }
  }).detach();
}

// İzlenen adresler: donanım noktası programı durdurmaz, yalnız hangi komutun eriştiğini yazar
struct Watch {
  Addr at = 0;
  DWORD reg = 0;
  int size = 0;
  char kind = 'w';
  struct By { Addr insn = 0; u8 acc = 0; u32 count = 0; };
  std::map<Addr, By> by;
};
static std::vector<Watch> g_watch;
static std::mutex g_watchLock;
// Erişim, komut bittikten sonra bildirilir: ip sıradaki komuttur. Bellek işleneni izlenen yere düşen bir önceki komut aranır
static Watch::By accessor(Addr ip, const Watch& w) {
  namespace x = nester::x86;
  Watch::By r{ip, 0, 0};
  CONTEXT c{};
  c.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
  u8 b[32] = {};
  size_t got = 0;
  readMem(process(), ip - 16, b, sizeof b, &got);
  if (got < 17 || !GetThreadContext(DbgGetThreadHandle(), &c)) return r;
  g_col.hide(ip - 16, b, got);
#ifdef _WIN64
  const Addr regs[] = {c.Rax, c.Rcx, c.Rdx, c.Rbx, c.Rsp, c.Rbp, c.Rsi, c.Rdi, c.R8, c.R9, c.R10, c.R11, c.R12, c.R13, c.R14, c.R15};
  const Addr sp = c.Rsp;
#else
  const Addr regs[] = {c.Eax, c.Ecx, c.Edx, c.Ebx, c.Esp, c.Ebp, c.Esi, c.Edi};
  const Addr sp = c.Esp;
#endif
  auto reg = [&](x::Reg q) { return q.cls == x::RC::Gpr && q.idx < std::size(regs) ? regs[q.idx] : 0; };
  auto over = [&](Addr a, size_t n) { return a < w.at + (Addr)w.size && a + std::max<size_t>(n, 1) > w.at; };
  // Komut izlenen yere dokunuyor mu: 2 işleneni orayı gösteriyor, 1 olabilir (adres yazmacı komutun içinde değişmiş ya da yığın), 0 hayır
  auto touches = [&](const x::Insn& in, u8& acc) {
    int best = 0;
    for (int k = 0; k < in.nops; k++) {
      const x::Operand& o = in.op[k];
      if (!o.isMem() || in.mn == x::I_lea || in.mn == x::I_nop) continue;
      const Addr a = o.absMem() ? (Addr)o.imm : (Addr)(reg(o.base) + (o.index ? reg(o.index) * o.scale : 0) + o.disp);
      const bool string = in.mn == x::I_stos || in.mn == x::I_movs || in.mn == x::I_lods || in.mn == x::I_scas || in.mn == x::I_cmps;
      const int hit = over(a, o.size) || (string && (over(a - o.size, o.size) || over(a + o.size, o.size))) ? 2 : 1;
      if (hit > best) best = hit, acc = o.acc;
    }
    const bool put = in.mn == x::I_push || in.flow == x::Flow::Call, take = in.mn == x::I_pop || in.flow == x::Flow::Ret;
    if (best < 2 && (put || take) && over(put ? sp : sp - sizeof(Addr), sizeof(Addr))) best = 2, acc = put ? x::AccW : x::AccR;
    return best;
  };
  x::Insn in;
  u8 acc = 0;
  if (x::decode(b + 16, got - 16, ip, sizeof(Addr) == 8, in) && (in.rep || in.repne) && touches(in, acc) == 2) return {ip, acc, 0};  // rep sürüyor
  int best = 0;
  for (int n = 1; n <= 15; n++)
    if (x::decode(b + 16 - n, (size_t)n, ip - n, sizeof(Addr) == 8, in) && in.len == n)
      if (const int q = touches(in, acc); q > best) best = q, r = {ip - (Addr)n, acc, 0};
  // En kısası bulunur: öndeki önekler (rex, lock) eksik kalır. İncelenen dosyada komutun başını Neşter bilir, ötekilerde öneke benzeyen bayt eklenir
  if (best && ip - g_col.base() >= g_col.size())
    for (int n = (int)(ip - r.insn) + 1; n <= 15; n++) {
      const u8 q = b[16 - n];
      const bool prefix = q == 0x66 || q == 0xF0 || q == 0xF2 || q == 0xF3 || q == 0x64 || q == 0x65 || (sizeof(Addr) == 8 && q >= 0x40 && q <= 0x4F);
      if (!prefix || !x::decode(b + 16 - n, (size_t)n, ip - n, sizeof(Addr) == 8, in) || in.len != n) break;
      r.insn = ip - (Addr)n;
    }
  return r;
}
static void onWatch(void* at) {
  std::lock_guard l(g_watchLock);
  for (Watch& w : g_watch) {
    if (w.at != (Addr)at) continue;
    const Addr ip = current();
    auto it = w.by.find(ip);
    if (it == w.by.end()) {
      if (w.by.size() >= 4096) continue;
      it = w.by.emplace(ip, accessor(ip, w)).first;
    }
    const u32 n = ++it->second.count;
    if (n <= 4 || !(n & (n - 1))) send("W\t" + hex(w.at) + '\t' + hex(it->second.insn) + '\t' + hex(n) + '\t' + hex(DbgGetThreadId()) + '\t' + hex(it->second.acc));
  }
}

#ifndef _WIN64
// 32 bitte çağrı yığını: derleyiciler ebp'yi her fonksiyonda çerçeve olarak kullanmaz. Yığındaki bir sözcük, hemen öncesindeki
// call komutu bir önceki çerçevenin fonksiyonuna gidiyorsa (ya da ebp zincirindeyse) dönüş adresidir.
static std::string walk32(HANDLE thread) {
  CONTEXT c{};
  c.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
  if (!GetThreadContext(thread, &c)) return {};
  std::vector<u32> w(0x10000);
  size_t got = 0;
  readMem(process(), c.Esp, w.data(), w.size() * 4, &got);
  for (size_t n = w.size() * 4; !got && n > 0x1000; n /= 2) readMem(process(), c.Esp, w.data(), n, &got);
  w.resize(got / 4);
  auto word = [&](Addr a, u32& v) { return a >= c.Esp && !(a & 3) && (a - c.Esp) / 4 < w.size() && (v = w[(a - c.Esp) / 4], true); };
  // Dönüş adresi mi; to: çağrının hedefi, bilinmiyorsa 0
  auto afterCall = [&](Addr a, Addr& to) {
    u8 b[7];
    to = 0;
    if (a < 0x10007 || !DbgMemRead(a - 7, b, 7)) return false;
    if (b[2] == 0xE8) return to = a + *(const u32*)(b + 3), true;
    if (b[1] == 0xFF && b[2] == 0x15) return DbgMemRead(*(const u32*)(b + 3), &to, 4);
    auto ff = [&](int i, bool (*fits)(int mod, int rm)) { return b[i] == 0xFF && (b[i + 1] >> 3 & 7) == 2 && fits(b[i + 1] >> 6, b[i + 1] & 7); };
    return ff(5, [](int m, int r) { return m == 3 || (!m && r != 4 && r != 5); }) || ff(4, [](int m, int r) { return (m == 1 && r != 4) || (!m && r == 4); }) ||
           ff(3, [](int m, int r) { return m == 1 && r == 4; }) || ff(1, [](int m, int r) { return m == 2 && r != 4; }) || ff(0, [](int m, int r) { return r == 4 && m != 1 && m != 3; });
  };
  auto leads = [&](Addr to, Addr ip) {  // atlama tablolarından geçerek
    for (int i = 0; i < 4 && to; i++) {
      if (to <= ip && ip - to < 0x8000) return true;
      u8 b[6];
      if (!DbgMemRead(to, b, 6)) return false;
      if (b[0] == 0xE9) to += 5 + *(const u32*)(b + 1);
      else if (b[0] == 0xEB) to += 2 + (signed char)b[1];
      else if (b[0] == 0xFF && b[1] == 0x25) { if (!DbgMemRead(*(const u32*)(b + 2), &to, 4)) return false; }
      else return false;
    }
    return false;
  };
  std::string out;
  Addr ip = c.Eip, at = c.Esp, bp = c.Ebp;
  for (int n = 0; n < 100; n++) {
    Addr found = 0, to = 0;
    u32 v = 0;
    for (Addr q = at; q < at + 0x4000 && word(q, v); q += 4)
      if (afterCall(v, to) && (q == bp + 4 || (to && leads(to, ip)))) { found = q; break; }
    if (!found && word(bp + 4, v) && bp >= at && afterCall(v, to)) found = bp + 4;
    if (!found) break;
    word(found, v);
    out += hex(found) + ' ' + hex(ip) + ' ' + hex(v) + (cagri::inBridge(v) ? " *cagri\t" : " \t");
    if (found >= bp + 4) { u32 b2 = 0; if (word(bp, b2) && b2 > bp) bp = b2; }
    ip = v, at = found + 4;
  }
  return out;
}
#endif
bool nokta::inside(Addr a) { return g_col.base() && a - g_col.base() < g_col.size(); }
std::vector<Addr> nokta::callers(HANDLE thread) {
  std::vector<Addr> v;
#ifndef _WIN64
  for (const std::string& s : split(walk32(thread), '\t'))
    if (const Strings f = split(s, ' '); f.size() > 2) v.push_back((Addr)num(f[2]));
  if (!v.empty()) return v;
#endif
  DBGCALLSTACK s{};
  DbgFunctions()->GetCallStackByThread(thread, &s);
  for (int i = 0; i < s.total; i++) v.push_back(s.entries[i].to);
  if (s.entries) BridgeFree(s.entries);
  return v;
}

// Programı bir betik, eklenti ya da x64dbg komutu sürdürdüyse durum yine de bilinsin
static void noticeRunning() {
  std::lock_guard flow(g_flowLock);
  if (g_alive && !g_running && DbgIsRunning()) g_running = true, send("D\tcalisiyor", true);
}

static bool g_noPoints = false;

// Kaydın adımlamadan geçtiği yerler (hazır kitaplık kodu), adrese göre sıralı
extern "C" __declspec(dllimport) void NesterSetSkipCode(bool (*skip)(duint));
extern "C" __declspec(dllimport) void NesterSetTracePoints(int kind, const duint* list, size_t count);
static std::vector<std::pair<u64, u64>> g_skip;
static bool skipCode(duint a) {
  auto it = std::upper_bound(g_skip.begin(), g_skip.end(), (u64)a, [](u64 x, const auto& r) { return x < r.first; });
  return it != g_skip.begin() && a < (--it)->second;
}
static bool resume(const char* cmd) {  // serbest çalıştırma: önce noktalar
  if (g_collect && !g_noPoints) g_col.arm();
  g_running = true;
  send("D\tcalisiyor", true);  // sürdürmeden önce: program hemen durursa "durdu" bundan sonra gitsin
  if (DbgCmdExecDirect(cmd)) return true;
  g_running = false;
  g_col.disarm();
  return false;
}

// Noktalar kaldırıldıktan sonra bekler: bir iş parçacığı noktaya az önce çarpmışsa olayı sırada durur, adresi de komutun ortasını
// gösterir. O adrese duraklatma noktası konursa komut bozulur; öyle bırakılırsa program çöker. Olay işlenince adres düzelir.
static void settle() {
  for (int i = 0; i < 60 && DbgIsRunning(); i++) {
    THREADLIST t{};
    DbgGetThreadList(&t);
    bool wait = false;
    for (int k = 0; k < t.count && !wait; k++) {
      const HANDLE h = t.list[k].BasicInfo.Handle;
      CONTEXT c{};
      c.ContextFlags = CONTEXT_CONTROL;
      if (SuspendThread(h) == (DWORD)-1) continue;
      const bool ok = GetThreadContext(h, &c);
      ResumeThread(h);
#ifdef _WIN64
      const Addr at = c.Rip;
#else
      const Addr at = c.Eip;
#endif
      wait = ok && (g_col.justHit(at) || DbgGetBpxTypeAt(at - 1) & bp_normal);
    }
    if (t.list) BridgeFree(t.list);
    if (!wait) return;
    Sleep(2);
  }
}

static bool command(const Strings& f, std::string& out) {
  const std::string& c = f[1];
  auto arg = [&](size_t i) -> const std::string& { static const std::string none; return i + 2 < f.size() ? f[i + 2] : none; };
  auto addr = [&](size_t i) { return (Addr)num(arg(i)); };
  auto need = [&](bool alive) { if (alive && !DbgIsDebugging()) return out = "program çalışmıyor", false; return true; };
  static Plan plan;

  // Toplama planı
  if (c == "plan") {
    plan = {};
    plan.module = arg(0), plan.lo = (u32)num(arg(1)), plan.hi = (u32)num(arg(2)), plan.maxFunc = (u32)num(arg(3)), plan.base = num(arg(4));
    return true;
  }
  if (c == "plan-veri" || c == "plan-yama" || c == "plan-adres" || c == "plan-blok" || c == "plan-fonk" || c == "plan-cagri") {
    u32 at = 0;
    for (const std::string& s : split(arg(0), ' ')) {
      if (s.empty()) continue;
      const Strings k = split(s, ':');
      if (c == "plan-adres") { plan.cells.push_back((u32)num(s)); continue; }
      if (c == "plan-yama") { if (k.size() == 2) plan.patches.push_back({(u32)num(k[0]), bytes(k[1])}); continue; }
      if (c == "plan-veri") { if (k.size() == 2) plan.data.push_back({(u32)num(k[0]), (u32)num(k[1])}); continue; }
      at += (u32)num(k[0]);  // önceki adresten fark
      if (c == "plan-blok") plan.blocks.push_back(at);
      else if (c == "plan-fonk" && k.size() == 3) { Func x; x.rva = at, x.args = k[1], x.ret = k[2].empty() ? 'v' : k[2][0], plan.funcs.push_back(std::move(x)); }
      else if (c == "plan-cagri" && k.size() == 6) { Call x; x.rva = at, x.len = (u8)num(k[1]), x.args = k[2], x.ret = k[3].empty() ? 'v' : k[3][0], x.max = (u8)num(k[4]), x.tail = num(k[5]) & 1, x.inRax = num(k[5]) & 2, plan.calls.push_back(std::move(x)); }
    }
    return true;
  }
  if (c == "plan-kes") {  // yer, koşul, günlük yazısı, durmasın mı, API adı
    g_stopPlan.push_back({(u32)num(arg(0)), arg(1), arg(2), arg(3) == "1", arg(4)});
    return true;
  }
  if (c == "ortam") return SetEnvironmentVariableW(widen(arg(0)).c_str(), widen(arg(1)).c_str()) != 0;  // incelenen program devralır
  if (c == "ayar") {  // bölüm, ad, değer
    BridgeSettingSet(arg(0).c_str(), arg(1).c_str(), arg(2).c_str());
    if (arg(0) == "Exceptions") g_everyException = arg(2).find(":first:") != std::string::npos;
    if (arg(0) == "Events") num(arg(2)) ? (void)g_events.insert(arg(1)) : (void)g_events.erase(arg(1));
    DbgSettingsUpdated();
    return true;
  }

  // Başlatma ve bitirme
  if (c == "baslat" || c == "bagla") {  // yol, argümanlar, klasör, bayraklar  |  pid, -, -, bayraklar
    const std::string& flags = arg(3);
    auto on = [&](char x) { return flags.find(x) != std::string::npos; };
    g_collect = on('t'), g_noPoints = false, g_attached = c == "bagla";
    if (on('s')) BridgeSettingSetUint("Misc", "CheckForAntiCheatDrivers", 0);
    BridgeSettingSetUint("Events", "EntryBreakpoint", on('g'));
    BridgeSettingSetUint("Events", "SystemBreakpoint", on('b'));
    const bool pipe = on('y');
    BridgeSettingSetUint("Engine", "NoConsoleWindow", pipe);
    DbgSettingsUpdated();
    { std::lock_guard l(g_stateLock); g_lastLog.clear(), g_refused.clear(), g_reason.clear(); }
    g_col.setPlan(std::move(plan)), plan = {};
    g_stops = std::exchange(g_stopPlan, {});
    if (pipe && !g_attached) capture();
    const std::string line = g_attached ? "attach " + hex(num(arg(0))) : "init \"" + cmdText(arg(0)) + "\", \"" + cmdText(arg(1)) + "\", \"" + cmdText(arg(2)) + "\"";
    g_started = g_ended = false;
    const bool ok = DbgCmdExecDirect(line.c_str());
    // Komut, sürecin açıldığı bildirilmeden döner. $pid yalnız süreç açılabildiyse doludur
    for (int i = 0; ok && !g_started && !g_ended && (g_attached || DbgValFromString("$pid")) && i < 4000; i++) Sleep(5);
    if (pipe && !g_attached) NesterSetStdHandles(nullptr, nullptr);
    if (g_started) return true;
    out = lastLog();
    std::lock_guard l(g_stateLock);
    if (!g_refused.empty()) out = g_refused;
    return false;
  }
  if (c == "bitir") {
    if (DbgIsDebugging()) {
      g_col.keepData(), g_col.flush();
      DbgCmdExecDirect("stop");
    }
    return true;
  }
  // Bellek denetimi: döküm klasörü (boşsa x64dbg klasörünün yanı), program kapanırken kendiliğinden (0, 1)  |  h: bütün süreçler
  if (c == "denetim") return denetim::setup(arg(0).empty() ? g_home + L"\\dökümler" : widen(arg(0)), arg(1) == "1"), true;
  if (c == "denetle") return arg(0) == "h" ? denetim::run(0, "", out) : need(true) && denetim::run(DbgGetProcessId(), "sd", out);
  if (c == "denetle-kes") return denetim::cancel(), true;
  if (c == "ayir") return need(true) && (g_col.keepData(), g_col.disarm(), settle(), DbgCmdExecDirect("detach"));
  if (c == "kapat") { onMain([] { g_quit = true; }); return true; }

  // Yürütme
  if (c == "devam") return need(true) && resume("run");
  if (c == "kadar") return need(true) && (g_col.drop(addr(0), 1), g_untilCall = false, g_until = addr(0), DbgCmdExecDirect(("bp " + hex(addr(0)) + ", ss").c_str()), resume("run"));
  if (c == "dur") {
    if (!need(true)) return false;
    if (!DbgIsRunning()) return true;
    g_col.disarm();
    settle();
    if (!DbgIsRunning()) return true;
    setReason("");
    // Adımlama ya da kayıt sürerken istek bir sonraki adımda işlenir; iş parçacığı bir sistem çağrısında bekliyorsa o adım hiç gelmez:
    // ikinci istek çağrının dönüşüne nokta koyar. Beklemesi hiç bitmeyecekse üçüncüsü süreçte kısa bir iş parçacığı açıp orada durur
    for (int k = 0; k < 3; k++) {
      bool asked = false;
      for (int i = 0; i < 40 && DbgIsRunning(); i++) {
        // İş parçacığı o an askıdaysa istek geri çevrilir: programın çöp toplayıcısı ya da önceki duruşun çağrı yığınını okuyan
        // iş parçacığımız askıya almıştır. Bırakılana kadar yinelenir; hiç bırakılmazsa x64dbg'nin kendisi üçüncü yola geçer
        if (!asked) asked = DbgCmdExecDirect("pause");
        Sleep(10);
      }
      if (!DbgIsRunning()) return true;
      if (!asked) return out = lastLog(), false;
    }
    return true;
  }
  if (c == "gir" || c == "gec" || c == "cik") {
    if (!need(true)) return false;
    if (DbgIsRunning()) return out = "program çalışıyor, önce duraklat", false;
    setReason("adim");
    g_running = true, g_leave = c == "cik";
    const std::string n = c == "cik" || arg(0).empty() ? "" : " " + arg(0);
    return DbgCmdExecDirect(((c == "gir" ? "sti" : c == "gec" ? "sto" : "rtr") + n).c_str());
  }
  if (c == "istisna-yut") return DbgCmdExecDirect("con");
  if (c == "bellek-al") {  // boy: istenen değerler için programın içinde yer
    Addr a = 0;
    if (!need(true) || !cagri::memory((size_t)num(arg(0)), a, out)) return false;
    return out = hex(a), true;
  }
  if (c == "cagir") {  // fonksiyon, yazmaçlar "no=değer", xmm'ler "no=16 bayt", yığındaki sözcükler, bayraklar (g içinde dur, y yeni iş parçacığı, n toplama yok), dönüş türü
    if (!need(true)) return false;
    if (DbgIsRunning()) return out = "program çalışıyor, önce duraklat", false;
    {
      std::lock_guard l(g_stateLock);
      if (g_lastReason == "istisna") return out = "program bir istisnada duruyor: önce devam et ya da istisnadan önceki bir yerde dur", false;
    }
    cagri::Request r;
    r.fn = addr(0), r.look = arg(5).empty() ? 'v' : arg(5)[0], r.fresh = arg(4).find('y') != std::string::npos;
    for (int k = 1; k < 3; k++)
      for (const std::string& s : split(arg(k), ' ')) {
        const size_t e = s.find('=');
        const u32 n = e == s.npos ? 16 : (u32)num(s.substr(0, e));
        if (n > 15) continue;
        if (k == 1) { r.gpr[n] = num(s.substr(e + 1)), r.gprs |= 1u << n; continue; }
        const std::string b = bytes(s.substr(e + 1));
        std::memcpy(r.xmm[n], b.data(), std::min<size_t>(b.size(), 16)), r.xmms |= 1u << n;
      }
    for (const std::string& s : split(arg(3), ' ')) if (!s.empty()) r.stack.push_back((Addr)num(s));
    if (!cagri::start(r, out)) return false;
    if (arg(4).find('n') == std::string::npos) g_col.renew();
    if (arg(4).find('g') != std::string::npos) g_col.drop(r.fn, 1), g_untilCall = true, g_until = r.fn, DbgCmdExecDirect(("bp " + hex(r.fn) + ", ss").c_str());
    const bool none = std::exchange(g_noPoints, g_noPoints || arg(4).find('n') != std::string::npos), ok = resume("run");
    g_noPoints = none;
    std::string e;
    return ok || (cagri::drop(e), out = "program sürdürülemedi", false);
  }
  if (c == "cagri-coz") return cagri::release(), true;
  if (c == "cagir-birak") {
    if (!need(true) || !cagri::drop(out)) return false;
    std::lock_guard flow(g_flowLock);
    DWORD tid = 0;
    const Addr a = current(&tid);
    { std::lock_guard l(g_stateLock); g_lastReason = "cagri", g_reason.clear(); }
    send("D\tdurdu\tcagri\t" + hex(a) + '\t' + hex(tid) + "\t0", true);
    return true;
  }
  if (c == "iz-atla") {  // kitaplık kodunun yerleri (canlı adresler): own süzgeciyle yürüyen iz oraları geçer
    if (DbgIsRunning()) return out = "program çalışıyor, önce duraklat", false;
    g_skip.clear();
    for (const char* p = f.size() > 2 ? f[2].c_str() : ""; *p;) {
      char* e = nullptr;
      const u64 a = strtoull(p, &e, 16), b = *e == ':' ? strtoull(e + 1, &e, 16) : a;
      if (e == p) break;
      if (b > a) g_skip.push_back({a, b});
      for (p = e; *p == ' ';) p++;
    }
    return true;
  }
  if (c == "iz-gir") {  // izin sistem kodundan sonra süreceği yerler: geri çağrılan fonksiyonlar, istisna blokları (fonksiyon gibi çağrılan), (atlanan)
    if (DbgIsRunning()) return out = "program çalışıyor, önce duraklat", false;
    for (int k = 0; k < 3; k++) {
      std::vector<duint> v;
      const std::string list = arg(k);
      for (const char* p = list.c_str(); *p;) {
        char* e = nullptr;
        const u64 a = strtoull(p, &e, 16);
        if (e == p) break;
        v.push_back((duint)a);
        for (p = e; *p == ' ';) p++;
      }
      NesterSetTracePoints(k, v.data(), v.size());
    }
    return true;
  }
  if (c == "iz-yurut") {  // gir | gec, durma koşulu, en çok komut, own (programın kendi fonksiyonları) | user (kitaplıklarıyla) | none
    if (!need(true)) return false;
    if (DbgIsRunning()) return out = "program çalışıyor, önce duraklat", false;
    if (const std::string w = unknownName(placed(arg(1))); !w.empty()) return out = "durma koşulundaki ad bulunamadı: " + w, false;
    if (bool ok = true; !arg(1).empty() && arg(1).find_first_of("[(") == std::string::npos && (DbgEval(placed(arg(1)).c_str(), &ok), !ok)) return out = "durma koşulu anlaşılmadı", false;
    const bool own = arg(3) == "own";
    NesterSetSkipCode(own ? skipCode : nullptr);
    DbgCmdExecDirect(("TraceSetStepFilter " + (own ? "user" : arg(3).empty() ? "none" : arg(3))).c_str());
    setReason("iz");
    g_running = true;
    const std::string cond = arg(1).empty() ? "0" : cmdText(placed(arg(1)));
    if (DbgCmdExecDirect(((arg(0) == "gir" ? "ticnd \"" : "tocnd \"") + cond + "\", " + (arg(2).empty() ? "C350" : arg(2))).c_str())) return true;
    g_running = false;
    return out = lastLog(), false;
  }

  // Yazmaçlar
  if (c == "yazmac") {
    if (!need(true)) return false;
    static REGDUMP_AVX512 r;
    if (!DbgGetRegDumpEx(&r, sizeof r)) return out = "yazmaçlar okunamadı", false;
    const auto& x = r.regcontext;
#ifdef _WIN64
    const std::pair<const char*, u64> g[] = {{"rax", x.cax}, {"rbx", x.cbx}, {"rcx", x.ccx}, {"rdx", x.cdx}, {"rsi", x.csi}, {"rdi", x.cdi}, {"rbp", x.cbp}, {"rsp", x.csp}, {"r8", x.r8}, {"r9", x.r9}, {"r10", x.r10}, {"r11", x.r11}, {"r12", x.r12}, {"r13", x.r13}, {"r14", x.r14}, {"r15", x.r15}, {"rip", x.cip}, {"eflags", x.eflags}};
#else
    const std::pair<const char*, u64> g[] = {{"eax", x.cax}, {"ebx", x.cbx}, {"ecx", x.ccx}, {"edx", x.cdx}, {"esi", x.csi}, {"edi", x.cdi}, {"ebp", x.cbp}, {"esp", x.csp}, {"eip", x.cip}, {"eflags", x.eflags}};
#endif
    for (auto& [n, v] : g) out += std::string(n) + '=' + hex(v) + ' ';
    out += "hata=" + hex(r.lastError) + '\t';
    for (int i = 0; i < (sizeof(void*) == 8 ? 16 : 8); i++) out += dump((const u8*)&x.ZmmRegisters[i], 16) + ' ';
    out += '\t';
    for (int i = 0; i < 8; i++) out += dump(x.RegisterArea + i * 10, 10) + ' ';
    return true;
  }
  if (c == "yazmac-yaz") {
    if (!need(true)) return false;
    if (DbgIsRunning()) return out = "program çalışırken yazmaç değişmez, önce duraklat", false;
    if (DbgValSetScalar(arg(0).c_str(), (duint)num(arg(1)))) return true;
    return out = "bu yazmaç değiştirilemedi: " + arg(0), false;
  }

  // Bellek
  if (c == "izin") {
    if (!need(true)) return false;
    DWORD was = 0;
    if (VirtualProtectEx(DbgGetProcessHandle(), (void*)addr(0), (SIZE_T)num(arg(1)), (DWORD)num(arg(2)), &was)) return true;
    return out = "izin değiştirilemedi (" + std::to_string(GetLastError()) + ")", false;
  }
  if (c == "oku") {
    const size_t n = (size_t)std::min<u64>(num(arg(1)), 64u << 20);
    std::vector<u8> b(n);
    std::vector<bool> ok;
    if (!readAny(addr(0), b.data(), n, ok)) return out = "bu adres okunamıyor", false;
    out = dump(b.data(), n);
    for (size_t i = 0; i < n; i++) if (!ok[i]) out[i * 2] = out[i * 2 + 1] = '?';
    return true;
  }
  if (c == "yaz") {
    if (!need(true)) return false;
    const std::string b = bytes(arg(1));
    if (b.empty()) return out = "yazılacak bayt yok", false;
    g_col.drop(addr(0), b.size());
    if (DbgMemWrite(addr(0), b.data(), b.size())) return FlushInstructionCache(process(), (void*)addr(0), b.size()), true;
    if (writeMem(process(), addr(0), b.data(), b.size())) return true;
    return out = "bu adrese yazılamadı", false;
  }
  if (c == "degisen") { g_col.keepData(); out = g_col.changes(); return true; }
  if (c == "bul") {  // baytlar (?? herhangi), en çok, yalnız yazılabilir mi
    if (!need(true)) return false;
    std::vector<u8> v, m;
    v.reserve(arg(0).size() / 2);
    for (size_t i = 0; i + 1 < arg(0).size(); i += 2) {
      const bool any = arg(0)[i] == '?';
      v.push_back(any ? 0 : (u8)bytes(arg(0).substr(i, 2))[0]), m.push_back(any ? 0 : 0xFF);
    }
    size_t lead = 0;
    while (lead < m.size() && !m[lead]) lead++;
    if (lead == m.size()) return out = "aranacak bayt yok", false;
    const size_t most = std::max<size_t>(1, (size_t)num(arg(1)));
    const bool writable = arg(2) == "1";
    size_t found = 0;
    std::vector<u8> b;
    MEMORY_BASIC_INFORMATION q;
    for (Addr a = 0; found < most && VirtualQueryEx(process(), (void*)a, &q, sizeof q); a = (Addr)q.BaseAddress + q.RegionSize) {
      const DWORD pr = q.Protect & 0xFF;
      const bool w = pr == PAGE_READWRITE || pr == PAGE_WRITECOPY || pr == PAGE_EXECUTE_READWRITE || pr == PAGE_EXECUTE_WRITECOPY;
      if (q.State == MEM_COMMIT && !(q.Protect & PAGE_GUARD) && pr != PAGE_NOACCESS && pr != PAGE_EXECUTE && (w || !writable)) {
        for (size_t i = 0; i < q.RegionSize && found < most; i += 0x400000) {
          const size_t n = std::min<size_t>(q.RegionSize - i, 0x400000 + m.size());
          b.resize(n);
          size_t got = 0;
          readMem(process(), (Addr)q.BaseAddress + i, b.data(), n, &got);
          g_col.hide((Addr)q.BaseAddress + i, b.data(), got);
          for (size_t k = lead; k + m.size() - lead <= got && found < most;) {
            const u8* h = (const u8*)std::memchr(b.data() + k, v[lead], got - k - (m.size() - lead) + 1);
            if (!h) break;
            const size_t s = h - b.data() - lead;
            bool ok = true;
            for (size_t j = 0; j < m.size() && ok; j++) ok = ((b[s + j] ^ v[j]) & m[j]) == 0;
            if (ok && s < 0x400000) out += hex((Addr)q.BaseAddress + i + s) + ' ', found++;
            k = h - b.data() + 1;
          }
        }
      }
      if ((Addr)q.BaseAddress + q.RegionSize <= a) break;
    }
    return true;
  }
  if (c == "harita") {
    if (!need(true)) return false;
    MEMMAP m{};
    DbgFunctions()->MemUpdateMap();
    if (!DbgMemMap(&m)) return out = "bellek haritası alınamadı", false;
    for (int i = 0; i < m.count; i++) {
      const auto& q = m.page[i].mbi;
      out += hex((Addr)q.BaseAddress) + ' ' + hex(q.RegionSize) + ' ' + hex(q.Protect) + ' ' + hex(q.Type) + ' ' + hex(q.State) + ' ' + escape(m.page[i].info) + '\t';
    }
    BridgeFree(m.page);
    return true;
  }

  // Noktalar
  if (c == "kes") {  // adres, koşul, günlük yazısı, durmasın mı
    if (!need(true)) return false;
    if (const std::string w = unknownName(placed(arg(1))); !w.empty()) return out = "koşuldaki ad bulunamadı: " + w, false;
    return setPoint(addr(0), {0, arg(1), arg(2), arg(3) == "1"}) || (out = lastLog(), false);
  }
  if (c == "kes-sil") return need(true) && DbgCmdExecDirect(("bc " + hex(addr(0))).c_str());
  if (c == "kesler") {
    if (!need(true)) return false;
    BPMAP m{};
    if (DbgGetBpList(bp_none, &m) > 0) {
      for (int i = 0; i < m.count; i++) {
        const BRIDGEBP& b = m.bp[i];
        out += hex(b.addr) + ' ' + hex(b.type) + ' ' + (b.enabled ? '1' : '0') + ' ' + (b.singleshoot ? '1' : '0') + ' ' + hex(b.hitCount) + ' ' + escape(b.breakCondition) + '\t';
      }
      BridgeFree(m.bp);
    }
    return true;
  }
  // Bir sayının yerini bulma: tür, nasıl, en az, en çok
  if (c == "tara") return need(true) && tara::start(arg(0).empty() ? '4' : arg(0)[0], arg(1).empty() ? '?' : arg(1)[0], num(arg(2)), num(arg(3)), out);
  if (c == "tara-yine") return need(true) && tara::again(arg(0).empty() ? '!' : arg(0)[0], num(arg(1)), num(arg(2)), out);
  if (c == "tara-oku") return need(true) && (tara::list((size_t)num(arg(0)), (size_t)num(arg(1)), out), true);
  if (c == "tara-birak") return tara::clear(), true;
  if (c == "izle") {  // adres, boy (1 2 4 8), w yazma / r okuma ve yazma
    if (!need(true)) return false;
    const DWORD size = num(arg(1)) == 1 ? 7 : num(arg(1)) == 2 ? 8 : num(arg(1)) == 8 ? 10 : 9;  // UE_HARDWARE_SIZE_1, _2, _8, _4
    DWORD reg = 0;
    if (!GetUnusedHardwareBreakPointRegister(&reg)) return out = "en çok 4 adres izlenebilir", false;
    if (!SetHardwareBreakPoint(addr(0), reg, arg(2) == "r" ? 6 : 5, size, (void*)onWatch)) return out = "adres izlenemedi (boyuna göre hizalı olmalı)", false;
    std::lock_guard l(g_watchLock);
    g_watch.push_back({addr(0), reg, (int)num(arg(1)), arg(2) == "r" ? 'r' : 'w', {}});
    return true;
  }
  if (c == "izle-sil") {
    std::lock_guard l(g_watchLock);
    std::erase_if(g_watch, [&](const Watch& w) { return w.at == addr(0) && (DeleteHardwareBreakPoint(w.reg), true); });
    return true;
  }

  // Bilgi
  if (c == "moduller") {
    std::lock_guard l(g_stateLock);
    for (const Module& m : g_mods) out += hex(m.base) + ' ' + hex(m.size) + ' ' + escape(m.path) + '\t';
    return true;
  }
  if (c == "isler") {
    if (!need(true)) return false;
    THREADLIST t{};
    DbgGetThreadList(&t);
    out = hex(t.count ? t.list[std::clamp(t.CurrentThread, 0, t.count - 1)].BasicInfo.ThreadId : 0) + '\t';
    for (int i = 0; i < t.count; i++) {
      const auto& x = t.list[i];
      if (cagri::inBridge(x.BasicInfo.ThreadStartAddress)) continue;  // bir fonksiyonu çağırmak için açılmıştı, işi bitti
      out += hex(x.BasicInfo.ThreadId) + ' ' + hex(x.ThreadCip) + ' ' + hex(x.BasicInfo.ThreadStartAddress) + ' ' + hex(x.SuspendCount) + ' ' + hex((u32)x.WaitReason) + ' ' + escape(x.BasicInfo.threadName) + '\t';
    }
    if (t.list) BridgeFree(t.list);
    return true;
  }
  if (c == "is-sec") return need(true) && DbgCmdExecDirect(("switchthread " + arg(0)).c_str());
  if (c == "is-dondur") return need(true) && DbgCmdExecDirect(("suspendthread " + arg(0)).c_str());
  if (c == "is-coz") return need(true) && DbgCmdExecDirect(("resumethread " + arg(0)).c_str());
  if (c == "yigin") {
    if (!need(true)) return false;
#ifndef _WIN64
    out = walk32(DbgGetThreadHandle());
    if (!out.empty()) return true;
#endif
    DBGCALLSTACK s{};
    DbgFunctions()->GetCallStackEx(&s, false);
    for (int i = 0; i < s.total; i++) out += hex(s.entries[i].addr) + ' ' + hex(s.entries[i].from) + ' ' + hex(s.entries[i].to) + ' ' + (cagri::inBridge(s.entries[i].to) ? "*cagri" : escape(s.entries[i].comment)) + '\t';
    if (s.entries) BridgeFree(s.entries);
    return true;
  }
  if (c == "bak") {  // adresler, boy: her biri için ad ve oradaki baytlar; kod sayfasındaysa sonuna ! konur
    const size_t n = std::min<size_t>((size_t)num(arg(1)), 256);
    std::vector<u8> b(n);
    std::vector<bool> ok;
    for (const std::string& s : split(arg(0), ' ')) {
      if (s.empty()) continue;
      const Addr a = (Addr)num(s);
      std::string name = addressName(a);
      size_t k = 0;
      if (a >= 0x10000 && n && readAny(a, b.data(), n, ok)) while (k < n && ok[k]) k++;
      out += (name.empty() ? "\t" : name) + '\t' + dump(b.data(), k) + (k && DbgFunctions()->MemIsCodePage(a, false) ? "!\t" : "\t");
    }
    return true;
  }
  if (c == "menu") {
    std::lock_guard l(g_stateLock);
    for (const Menu& m : g_menu) out += hex(m.id) + ' ' + hex(m.parent) + ' ' + (m.entry ? '1' : '0') + ' ' + escape(m.title) + '\t';
    return true;
  }
  if (c == "menu-tikla") {  // menü, seçili kod, seçili bellek (0: bilinmiyor)
    if (addr(1)) g_sel[GUI_DISASSEMBLY] = addr(1);
    if (addr(2)) g_sel[GUI_DUMP] = addr(2);
    onMain([id = (int)num(arg(0))] { DbgMenuEntryClicked(id); });
    return true;
  }
  if (c == "ad") {
    for (const std::string& s : split(arg(0), ' ')) if (!s.empty()) out += s + '\t' + addressName((Addr)num(s)) + '\t';
    return true;
  }
  if (c == "deger") {  // x64dbg ifadesi
    bool ok = false;
    const duint v = DbgEval(placed(arg(0)).c_str(), &ok);
    if (!ok) return out = "ifade anlaşılmadı", false;
    out = hex(v);
    return true;
  }
  if (c == "girdi") {
    DWORD k = 0;
    const std::string& s = arg(0);
    if (!g_childIn || !WriteFile(g_childIn, s.data(), (DWORD)s.size(), &k, nullptr)) return out = "program girdi beklemiyor", false;
    return true;
  }
  if (c == "girdi-kapat") { if (g_childIn) CloseHandle(g_childIn), g_childIn = nullptr; return true; }

  // Eklentiler ve x64dbg'nin kendi komutları
  if (c == "eklenti") {  // .dp64 / .dp32 dosyasının yolu
    if (!logged([&] { return DbgCmdExecDirect(("plugload \"" + cmdText(arg(0)) + "\"").c_str()); }, out)) return false;
    return out.clear(), true;
  }
  if (c == "gunluk") return waitLog(), true;
  if (c == "eklenti-cikar") return DbgCmdExecDirect(("plugunload \"" + cmdText(arg(0)) + "\"").c_str());
  if (c == "komut") {
    if (!logged([&] { return DbgCmdExecDirect(arg(0).c_str()); }, out)) return false;
    bool ok = false;
    if (const duint v = out.empty() ? DbgEval(arg(0).c_str(), &ok) : 0; ok) {  // komut değil ifade: değerini yaz
      const std::string n = addressName(v);
      out = arg(0) + " = " + hex(v) + " (" + std::to_string(v) + ")" + (n.empty() ? "" : "  " + n);
    }
    return out = escape(out), true;
  }
  if (bool ok; pencere::command(f, out, ok)) return ok;
  return out = "bilinmeyen istek: " + c, false;
}

static void serve(const Strings& f) {
  std::string out;
  const bool ok = command(f, out);
  send("=\t" + f[0] + '\t' + (ok ? '1' : '0') + '\t' + (ok ? out : escape(out)), true);
}
// Uzun sürebilen istekler ayrı bir iş parçacığında: o sırada bellek okunabilsin, program durdurulabilsin, soru yanıtlanabilsin
static std::deque<Strings> g_slow;
static std::mutex g_slowLock;
static std::condition_variable g_slowCv;
static void slowLoop() {
  for (;;) {
    std::unique_lock l(g_slowLock);
    g_slowCv.wait(l, [] { return !g_slow.empty(); });
    const Strings f = std::move(g_slow.front());
    g_slow.pop_front();
    l.unlock();
    serve(f);
  }
}

static void readLoop() {
  pencere::setReader();
  const HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
  std::string buf;
  std::vector<char> b(1 << 16);
  DWORD k = 0;
  while (ReadFile(in, b.data(), (DWORD)b.size(), &k, nullptr) && k) {
    buf.append(b.data(), k);
    size_t at = 0;
    for (size_t e; (e = buf.find('\n', at)) != std::string::npos; at = e + 1) {
      Strings f = split(buf.substr(at, e - at), '\t');
      if (f.size() < 2) continue;
      for (std::string& s : f) s = unescape(s);
      static const std::set<std::string> slow = {"komut", "eklenti", "eklenti-cikar", "betik-yukle", "betik-yurut", "betik-adim", "semboller", "tutamaclar", "denetle"};
      if (!slow.count(f[1])) { serve(f); continue; }
      std::lock_guard l(g_slowLock);
      g_slow.push_back(std::move(f)), g_slowCv.notify_one();
    }
    buf.erase(0, at);
  }
  // Neşter kapandı: program da onunla biter
  onMain([] { g_quit = true; });
}

extern "C" __declspec(dllexport) int _gui_guiinit(int, char**) {
  g_mainTid = GetCurrentThreadId();
  if (const char* e = DbgInitBlocking()) { send("=\t0\t0\t" + escape(e), true); return 1; }
  for (CBTYPE t : {CB_CREATEPROCESS, CB_LOADDLL, CB_UNLOADDLL, CB_SYSTEMBREAKPOINT, CB_CREATETHREAD, CB_EXITTHREAD, CB_OUTPUTDEBUGSTRING, CB_DEBUGEVENT, CB_BREAKPOINT, CB_PAUSEDEBUG, CB_EXITPROCESS, CB_STOPDEBUG}) _plugin_registercallback(-7, t, callback);
  NesterSetEventHandler((void*)+[](DEBUG_EVENT* e) { return cagri::onEvent(*e), g_col.onEvent(*e); });
  NesterSetBreakHandler((void*)+[](ULONG_PTR a, SIZE_T n) { g_col.yield(a, n); });
  _plugin_logputs("\1" "0\n");
  send("=\t0\t1\t" + hex(sizeof(void*) * 8), true);  // hazır
  std::thread(readLoop).detach(), std::thread(slowLoop).detach();
  std::thread([] { while (!g_quit) Sleep(100), g_col.flush(), noticeRunning(); }).detach();
  while (!g_quit) {
    std::unique_lock l(g_jobLock);
    g_jobCv.wait(l, [] { return !g_jobs.empty(); });
    auto f = std::move(g_jobs.front());
    g_jobs.pop_front();
    l.unlock();
    f();
  }
  denetim::setup({}, false), denetim::cancel();
  if (DbgIsDebugging()) g_col.keepData(), g_col.disarm(), settle(), DbgCmdExecDirect(g_attached ? "detach" : "stop");  // bağlanılan program yaşamaya devam eder
  DbgExit();
  return 0;
}

extern "C" __declspec(dllexport) HMODULE LoadLibraryCheckedW(const wchar_t* s, bool) { return LoadLibraryW(s); }
extern "C" __declspec(dllexport) HMODULE LoadLibraryCheckedA(const char* s, bool) { return LoadLibraryA(s); }

int wmain(int argc, wchar_t** argv) {
  SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX);
  SetPriorityClass(GetCurrentProcess(), ABOVE_NORMAL_PRIORITY_CLASS);  // her olayda program durur: bilgisayar meşgulken sırada bekletmeyelim
  g_out.h = GetStdHandle(STD_OUTPUT_HANDLE);
  // Kendi borularımız incelenen programa geçmesin
  SetHandleInformation(g_out.h, HANDLE_FLAG_INHERIT, 0), SetHandleInformation(GetStdHandle(STD_INPUT_HANDLE), HANDLE_FLAG_INHERIT, 0);
  if (argc < 2) return 1;
  g_out.t = std::thread([] { g_out.run(); });
  clockMs();
  BRIDGE_CONFIG cfg{};
  cfg.hGuiModule = GetModuleHandleW(nullptr);
  cfg.szUserDirectory = argv[1];  // x64dbg'nin ayar ve kayıt klasörü
  g_home = argv[1];
  auto fail = [](const wchar_t* e) {
    send("=\t0\t0\t" + escape(narrow(e)), true);
    { std::lock_guard l(g_out.m); g_out.stop = true; }
    g_out.cv.notify_one(), g_out.t.join();
    return 1;
  };
  if (const wchar_t* e = BridgeInit(&cfg)) return fail(e);
  // Motorun varsayılanları bizim işimize göre: kendiliğinden hiçbir yerde durmasın, istisnaları programa bıraksın
  for (const char* n : {"SystemBreakpoint", "EntryBreakpoint", "TlsCallbacks", "TlsCallbacksSystem", "DllEntry", "DllLoad", "DllUnload", "ThreadStart", "ThreadEntry", "ThreadEnd", "ThreadNameSet", "DebugStrings", "NtTerminateProcess"}) BridgeSettingSetUint("Events", n, 0);
  BridgeSettingSet("Exceptions", "IgnoreRange", "00000000-00000000:second:nolog:debuggee");
  for (const char* n : {"VerboseExceptionLogging", "EnableDebugPrivilege", "SaveDatabaseInProgramDirectory", "EnableSourceDebugging"}) BridgeSettingSetUint("Engine", n, 0);
  BridgeSettingSetUint("Engine", "NoScriptTimeout", 1);  // uzun süren betik için soru sorulmaz: kullanıcı kendisi durdurabilir
  if (const wchar_t* e = BridgeStart()) return fail(e);
  { std::lock_guard l(g_out.m); g_out.stop = true; }
  g_out.cv.notify_one(), g_out.t.join();
  return 0;
}
