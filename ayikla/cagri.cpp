#include "cagri.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <utility>

#include "bridge/bridgemain.h"

extern "C" {
__declspec(dllimport) bool SetBPX(ULONG_PTR a, DWORD type, void* cb);
__declspec(dllimport) bool DeleteBPX(ULONG_PTR a);
__declspec(dllimport) void* GetDebugData();
__declspec(dllimport) void NesterStepOverBreak(ULONG_PTR a, DWORD tid);
__declspec(dllimport) void NesterPauseHere(DWORD tid);
}

using namespace nokta;

namespace cagri {
namespace {

constexpr size_t kPtr = sizeof(void*), kWords = 128;
constexpr DWORD kTrap = 0x100, kDirection = 0x400, kResume = 0x10000;

// Programın içindeki köprü: ilk sayfa kod ve değerler, ikincisi geri dönülecek hâl
enum : u32 {
  kNop = 0x08, kCode = 0x10, kLeave = 0x700, kBack = 0x740,
  kEntry = 0x800, kFpu = 0x808, kFn = 0x810, kAdd = 0x818, kExit = 0x820, kContinue = 0x828, kTable = 0x840, kUnwind = 0x850,
  kGpr = 0x880, kXmm = 0x900, kStack = 0xA00, kContext = 0x1000, kSize = 0x2000,
};
struct Area {
  DWORD pid = 0;
  Addr at = 0, next = 0;
  size_t left = 0;
  bool table = false;  // geri sarma bilgisi Windows'a bildirildi
  std::vector<Addr> pages;
} g_area;

struct State {  // iş parçacığının bütün yazmaçları
  std::vector<u8> buf;
  CONTEXT* c = nullptr;
  DWORD64 wide = 0;
};
struct Call {
  bool on = false, own = false;  // own: yeni açılan iş parçacığında
  bool asleep = false;           // yeni iş parçacığı, bekletilenin adımı bitince başlayacak
  DWORD tid = 0, shown = 0;
  HANDLE th = nullptr;
  State was;
  Addr ret = 0, teb = 0, chain = 0;
  u32 error = 0, status = 0;
  char look = 'v';
  double t0 = 0;
  std::vector<std::pair<DWORD, HANDLE>> frozen;
} g;
std::recursive_mutex g_m;
DWORD g_later = 0;  // motorun beklediği adımı atınca dondurulacak iş parçacığı
// Bir durma noktasının üstünde duran iş parçacığı. Motorun beklediği adım köprüde atılmıştır; çağrı bitip program sürdürülünce
// nokta ikinci kez haber verilmeden geçilir
struct Over {
  DWORD tid = 0;
  Addr at = 0;
} g_over;

HANDLE process() { return DbgGetProcessHandle(); }
#ifdef _WIN64
constexpr DWORD kAll = CONTEXT_FULL;
constexpr u32 kLastError = 0x68, kLastStatus = 0x1250, kSelf = 0x30;
DWORD64& ip(CONTEXT& c) { return c.Rip; }
DWORD64& sp(CONTEXT& c) { return c.Rsp; }
#else
constexpr DWORD kAll = CONTEXT_FULL | CONTEXT_FLOATING_POINT | CONTEXT_EXTENDED_REGISTERS;
constexpr u32 kLastError = 0x34, kLastStatus = 0xBF4, kSelf = 0x18;
DWORD& ip(CONTEXT& c) { return c.Eip; }
DWORD& sp(CONTEXT& c) { return c.Esp; }
#endif

bool control(HANDLE t, CONTEXT& c) {
  c = {};
  c.ContextFlags = CONTEXT_CONTROL;
  return GetThreadContext(t, &c) != 0;
}

// ---------------------------------------------------------------- iş parçacığının hâli

bool save(HANDLE t, State& s) {
  const DWORD64 want = GetEnabledXStateFeatures() & (XSTATE_MASK_AVX | XSTATE_MASK_AVX512);
  for (int wide = want ? 1 : 0; wide >= 0; wide--) {
    const DWORD flags = kAll | (wide ? CONTEXT_XSTATE : 0);
    DWORD n = 0;
    InitializeContext(nullptr, flags, nullptr, &n);
    s.buf.assign(n + 64, 0);
    n = (DWORD)s.buf.size();
    if (!InitializeContext(s.buf.data(), flags, &s.c, &n) || (wide && !SetXStateFeaturesMask(s.c, want))) continue;
    if (GetThreadContext(t, s.c)) return s.wide = wide ? want : 0, true;
  }
  return false;
}
bool restore(HANDLE t, State& s) {
  CONTEXT now;
  if (!control(t, now)) return false;
  // Motor bu iş parçacığında bir adım bekliyorsa bayrağı durur, saklanan hâldeki eski bayrak geri gelmez
  s.c->EFlags = (s.c->EFlags & ~kTrap) | (now.EFlags & kTrap) | kResume;
  if (s.wide) {
    DWORD64 have = 0;
    GetXStateFeaturesMask(s.c, &have);
    SetXStateFeaturesMask(s.c, s.wide);
    for (DWORD id : {XSTATE_AVX, XSTATE_AVX512_KMASK, XSTATE_AVX512_ZMM_H, XSTATE_AVX512_ZMM}) {
      DWORD n = 0;
      if ((s.wide >> id & 1) && !(have >> id & 1))
        if (void* p = LocateXStateFeature(s.c, id, &n)) std::memset(p, 0, n);
    }
    if (SetThreadContext(t, s.c)) return true;
    s.c->ContextFlags = kAll;
  }
  return SetThreadContext(t, s.c) != 0;
}

// Windows'un içinde bekleyen iş parçacığı verilen adrese ancak bekleyişi bitince geçer
bool blocked(HANDLE t) {
  CONTEXT c;
  u8 b[7] = {};
  if (!control(t, c)) return true;
  if (!readMem(process(), (Addr)ip(c) - 7, b, 7)) return false;
#ifdef _WIN64
  return (b[5] == 0x0F && b[6] == 0x05) || (b[5] == 0xCD && b[6] == 0x2E);
#else
  if (!(b[5] == 0xFF && b[6] == 0xD2) && !(b[5] == 0x0F && b[6] == 0x34) && !(b[0] == 0x64 && b[1] == 0xFF && b[2] == 0x15)) return false;
  const std::string n = addressName(ip(c));
  return n.starts_with("ntdll") || n.starts_with("win32u");
#endif
}

// ---------------------------------------------------------------- köprü

struct Page {
  std::vector<u8> b = std::vector<u8>(kSize);
  size_t n = kCode;
  void put(std::initializer_list<int> v) {
    for (int x : v) b[n++] = (u8)x;
  }
  void ref(std::initializer_list<int> op, u32 slot) {  // sonunda köprüdeki bir yerin adresi olan komut
    put(op);
#ifdef _WIN64
    const u32 d = slot - (u32)(n + 4);
#else
    const u32 d = (u32)(g_area.at + slot);
#endif
    std::memcpy(&b[n], &d, 4), n += 4;
  }
  template <class T> void set(u32 slot, const T& v) { std::memcpy(&b[slot], &v, sizeof v); }
};
#ifdef _WIN64
#define WIDE 0x48,
#else
#define WIDE
#endif

size_t build(Page& p, const Request& r) {  // döndürdüğü: fonksiyonun döneceği yer
  p.n = kNop, p.put({0x90, 0xEB, 0xFD}), p.n = kCode;
  p.ref({WIDE 0x89, 0x05}, kEntry);      // mov [giriş], rax: sistem çağrısının içinde durmuş iş parçacığında gerçek sonuç
  p.put({0xFC});                         // cld
  p.ref({0xD9, 0x3D}, kFpu), p.put({0xDB, 0xE3}), p.ref({0xD9, 0x2D}, kFpu);  // x87 yığını boşalır, ayarı kalır
  p.put({WIDE 0x83, 0xE4, 0xF0});        // and rsp, -16
#ifdef _WIN64
  if (!g_area.table) {  // istisna çıkarsa Windows köprüyü geçip programın kendi yakalayıcılarına gitmesin
    p.put({0x48, 0x83, 0xEC, 0x20});
    p.ref({0x48, 0x8D, 0x0D}, kTable), p.put({0xBA, 1, 0, 0, 0}), p.ref({0x4C, 0x8D, 0x05}, 0);
    p.ref({0xFF, 0x15}, kAdd);           // RtlAddFunctionTable(tablo, 1, köprü)
    p.put({0x48, 0x83, 0xC4, 0x20});
  }
#endif
#ifdef _WIN64
  p.put({0x65, 0xC7, 0x04, 0x25, 0x68, 0, 0, 0, 0, 0, 0, 0});  // SetLastError(0): sonunda okunan, çağrılan fonksiyonun bıraktığı olsun
#else
  p.put({0x64, 0xC7, 0x05, 0x34, 0, 0, 0, 0, 0, 0, 0});
#endif
  const size_t words = r.stack.size();
  size_t zeros = 2;                      // köprünün "dönüş adresi" 0: yığın burada biter
  while ((zeros + words) % (16 / kPtr)) zeros++;
  while (zeros--) p.put({0x6A, 0});
  for (size_t i = words; i--;) p.ref({0xFF, 0x35}, kStack + (u32)(i * kPtr));
  for (int i = 0; i < (kPtr == 8 ? 16 : 8); i++) {
    if (!(r.xmms >> i & 1)) continue;
    if (i < 8) p.ref({0x0F, 0x10, 5 | i << 3}, kXmm + i * 16);
    else p.ref({0x44, 0x0F, 0x10, 5 | (i & 7) << 3}, kXmm + i * 16);
  }
  for (int i = 0; i < (kPtr == 8 ? 16 : 8); i++) {
    if (!(r.gprs >> i & 1) || i == 4) continue;
#ifdef _WIN64
    p.ref({i < 8 ? 0x48 : 0x4C, 0x8B, 5 | (i & 7) << 3}, kGpr + i * 8);
#else
    p.ref({0x8B, 5 | i << 3}, kGpr + i * 8);
#endif
  }
  p.ref({0xFF, 0x15}, kFn);
  const size_t ret = p.n;
  p.put({0x90, 0xEB, 0xFD});

  p.n = kLeave;                          // yeni açılan iş parçacığı işi bitince buradan çıkar
#ifdef _WIN64
  p.put({0x48, 0x83, 0xE4, 0xF0, 0x48, 0x83, 0xEC, 0x20, 0x31, 0xC9});
#else
  p.put({0x6A, 0});
#endif
  p.ref({0xFF, 0x15}, kExit);
  p.n = kBack;                           // bekleyişten dönen iş parçacığı eski hâlini buradan alır
#ifdef _WIN64
  p.put({0x48, 0x83, 0xE4, 0xF0, 0x48, 0x83, 0xEC, 0x20}), p.ref({0x48, 0x8D, 0x0D}, kContext), p.put({0x31, 0xD2});
#else
  p.put({0x6A, 0}), p.ref({0x68}, kContext);
#endif
  p.ref({0xFF, 0x15}, kContinue);

  const HMODULE nt = GetModuleHandleW(L"ntdll.dll");  // aynı bitteki bütün süreçlerde aynı yerdedir
  p.set(kFn, r.fn), p.set(kExit, GetProcAddress(nt, "RtlExitUserThread")), p.set(kContinue, GetProcAddress(nt, "NtContinue"));
#ifdef _WIN64
  p.set(kAdd, GetProcAddress(nt, "RtlAddFunctionTable"));
  p.set(kTable, RUNTIME_FUNCTION{kCode, kLeave, kUnwind});
  const u8 unwind[] = {1, 0, 2, 0, 0, 1, (u8)words, (u8)(words >> 8)};  // sürüm 1; UWOP_ALLOC_LARGE: yığındaki değerlerin boyu
  std::memcpy(&p.b[kUnwind], unwind, sizeof unwind);
#endif
  std::memcpy(&p.b[kGpr], r.gpr, sizeof r.gpr), std::memcpy(&p.b[kXmm], r.xmm, sizeof r.xmm);
  std::memcpy(&p.b[kStack], r.stack.data(), words * kPtr);
  return ret;
}

bool area(std::string& err) {
  const DWORD pid = DbgGetProcessId();
  if (g_area.pid == pid && g_area.at) return true;
  if (g_area.pid != pid) g_area = {};
  g_area.at = (Addr)VirtualAllocEx(process(), nullptr, kSize, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
  if (!g_area.at) return err = "programın belleğinde çağrı için yer açılamadı (" + std::to_string(GetLastError()) + ")", false;
  g_area.pid = pid, g_area.pages.push_back(g_area.at);
  return true;
}

// ---------------------------------------------------------------- iş parçacıkları

void freeze(DWORD tid) {
  if (const HANDLE h = OpenThread(THREAD_SUSPEND_RESUME, FALSE, tid)) SuspendThread(h) == (DWORD)-1 ? (void)CloseHandle(h) : g.frozen.push_back({tid, h});
}
void thaw(DWORD but = 0) {
  std::erase_if(g.frozen, [&](auto& x) { return x.first != but && (ResumeThread(x.second), CloseHandle(x.second), true); });
}
bool helper(DWORD tid) {  // duraklatmak için açılmış, programa ait olmayan iş parçacığı
  static const Addr entry = (Addr)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "DbgUiRemoteBreakin");
  THREADLIST t{};
  DbgGetThreadList(&t);
  bool r = false;
  for (int i = 0; i < t.count; i++) r |= t.list[i].BasicInfo.ThreadId == tid && t.list[i].BasicInfo.ThreadStartAddress == entry;
  if (t.list) BridgeFree(t.list);
  return r;
}
bool trapped(DWORD tid) {
  CONTEXT c{};
  const HANDLE h = OpenThread(THREAD_GET_CONTEXT, FALSE, tid);
  const bool r = h && control(h, c) && (c.EFlags & kTrap);
  if (h) CloseHandle(h);
  return r;
}
void unpark(DWORD tid) {  // boş komuttaki iş parçacığı durduğu yere
  const HANDLE h = OpenThread(THREAD_ALL_ACCESS, FALSE, tid);
  CONTEXT c;
  if (h && g_over.tid == tid && control(h, c) && inBridge((Addr)ip(c))) ip(c) = g_over.at, c.EFlags |= kResume, SetThreadContext(h, &c);
  if (h) CloseHandle(h);
}
void tebRead(DWORD tid) {
  Addr self = 0;
  g.teb = DbgGetTebAddress(tid);
  if (!g.teb || !readMem(process(), g.teb + kSelf, &self, kPtr) || self != g.teb) { g.teb = 0; return; }
  readMem(process(), g.teb + kLastError, &g.error, 4), readMem(process(), g.teb + kLastStatus, &g.status, 4);
#ifndef _WIN64
  // Yakalayıcı zincirinin yalnız Windows'a ait son halkası kalır: fonksiyonun yakalamadığı istisna programın dıştaki kodunda yakalanmasın
  if (g.own || !readMem(process(), g.teb, &g.chain, 4)) return;
  u32 last = g.chain, next = 0;
  for (int i = 0; i < 10000 && last != ~0u && readMem(process(), last, &next, 4) && next != ~0u; i++) last = next;
  if (last != g.chain) writeMem(process(), g.teb, &last, 4);
#endif
}
void tebBack() {
  if (!g.teb || g.own) return;
  writeMem(process(), g.teb + kLastError, &g.error, 4), writeMem(process(), g.teb + kLastStatus, &g.status, 4);
#ifndef _WIN64
  writeMem(process(), g.teb, &g.chain, 4);
#endif
}

// ---------------------------------------------------------------- bitiş

std::string head(const char* kind) {
  char ms[32];
  snprintf(ms, sizeof ms, "%.3f", clockMs() - g.t0);
  return std::string("K\t") + kind + '\t' + ms + '\t' + hex(g.tid);
}
std::string bytesText(const u8* p, size_t n) {
  std::string r;
  for (size_t i = 0; i < n; i++) r += "0123456789ABCDEF"[p[i] >> 4], r += "0123456789ABCDEF"[p[i] & 15];
  return r;
}
std::string result() {
  CONTEXT c{};
  c.ContextFlags = kAll;
  GetThreadContext(g.th, &c);
  std::string r;
#ifdef _WIN64
  const u64* v = &c.Rax;
  const u8* fx = (const u8*)&c.FltSave;
  const int n = 16;
#else
  const u32 v[] = {c.Eax, c.Ecx, c.Edx, c.Ebx, c.Esp, c.Ebp, c.Esi, c.Edi};
  const u8* fx = c.ExtendedRegisters;
  const int n = 8;
#endif
  for (int i = 0; i < n; i++) r += hex(v[i]) + ' ';
  r += '\t';
  for (int i = 0; i < n; i++) r += bytesText(fx + 160 + i * 16, 16) + ' ';
  const int top = *(const WORD*)(fx + 2) >> 11 & 7;
  r += '\t' + (fx[4] >> top & 1 ? bytesText(fx + 32, 10) : std::string("-"));
  u32 error = 0;
  const Addr teb = g.teb ? g.teb : DbgGetTebAddress(g.tid);
  if (teb) readMem(process(), teb + kLastError, &error, 4);
  return r + '\t' + hex(error) + '\t' + hex(v[0]) + (strchr("psw?g", g.look) ? look(process(), (Addr)v[0], g.look == 'g' ? 's' : g.look) : std::string());
}

// İş parçacığı kaldığı yere döner; yeni açılmışsa sona erer. false: Windows'un içinde bekliyor, bekleyişi bitince dönecek
bool back() {
  g.on = false;
  if (const DWORD late = std::exchange(g_later, 0)) unpark(late);  // adımını daha atmamış: motor beklemeyi sürdürür
  if (std::exchange(g.asleep, false)) ResumeThread(g.th);
  thaw();
  CONTEXT c;
  const DWORD hit = ((const DEBUG_EVENT*)GetDebugData())->dwThreadId;
  const bool waits = hit != g.tid && blocked(g.th);
  if (g.own) {
    if (control(g.th, c)) ip(c) = g_area.at + kLeave, SetThreadContext(g.th, &c);
  } else {
    tebBack();
    if (waits) {  // böyle dönen iş parçacığının geçici yazmaçları verilen hâlden alınmaz: hepsini NtContinue yükler
      CONTEXT all = *g.was.c;
      all.ContextFlags = kAll, all.EFlags &= ~kTrap;
      writeMem(process(), g_area.at + kContext, &all, sizeof all);
      if (control(g.th, c)) ip(c) = g_area.at + kBack, sp(c) = (sp(*g.was.c) - 0x180) & ~(Addr)15, SetThreadContext(g.th, &c);
      g_area.at = 0, g_area.table = false;  // sayfa artık o iş parçacığının: sonraki çağrı yenisini kullanır
      if (g_over.tid == g.tid) g_over = {};
    } else {
      restore(g.th, g.was);
    }
  }
  if (g_over.tid) NesterStepOverBreak((ULONG_PTR)g_over.at, g_over.tid);
  CloseHandle(g.th), g.th = nullptr;
  return !waits;
}
void returned() {  // motorun döngüsünde: fonksiyon köprüye döndü
  DWORD shown;
  {
    std::lock_guard l(g_m);
    if (!g.on) return;
    g_area.table = true;
#ifdef _WIN64
    if (!g.own) readMem(process(), g_area.at + kEntry, &g.was.c->Rax, 8);
#endif
    send(head("dondu") + '\t' + result());
    back();
    shown = g.shown;
  }
  ended();
  NesterPauseHere(shown);
}

}  // namespace

bool memory(size_t size, Addr& at, std::string& err) {
  std::lock_guard l(g_m);
  if (!area(err)) return false;
  size = (size + 47) & ~(size_t)15;  // arada boşluk: bir değerin taşması ötekini bozmasın
  if (g_area.left < size) {
    const size_t n = std::max<size_t>(size, 1 << 20);
    const Addr p = (Addr)VirtualAllocEx(process(), nullptr, n, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!p) return err = "programın belleğinde yer açılamadı (" + std::to_string(GetLastError()) + ")", false;
    g_area.next = p, g_area.left = n;
  }
  at = g_area.next, g_area.next += size, g_area.left -= size;
  return true;
}

bool start(const Request& r, std::string& err) {
  std::lock_guard l(g_m);
  if (g.on) return err = "önceki çağrı daha bitmedi; devam ile sürdür ya da cagir-birak ile vazgeç", false;
  const DEBUG_EVENT& e = *(const DEBUG_EVENT*)GetDebugData();
  if (e.dwDebugEventCode != EXCEPTION_DEBUG_EVENT) return err = "program bir Windows olayında duruyor (modül yüklenmesi, iş parçacığı başlangıcı gibi); önce gec ile bir komut ilerlet", false;
  if (r.stack.size() > kWords) return err = "çok fazla değer verildi", false;
  if (!area(err)) return false;
  g = {};
  g.shown = shownThread(), g.look = r.look, g.own = r.fresh;
  const DWORD hit = e.dwThreadId;
  if (!g.own) {
    // Ekranda gösterilen iş parçacığı; Windows'un içinde bekliyorsa programı durduran, o da duraklatmak için açılmışsa yeni bir tane
    const HANDLE h = g.shown == hit ? nullptr : OpenThread(THREAD_ALL_ACCESS, FALSE, g.shown);
    g.tid = g.shown == hit || (h && !blocked(h)) ? g.shown : hit;
    if (h) CloseHandle(h);
    if (g.tid == hit && helper(hit)) g.own = true;
  }

  Page p;
  const size_t ret = build(p, r);
  g.ret = g_area.at + ret;
  if (!writeMem(process(), g_area.at, p.b.data(), p.b.size())) return err = "çağrı köprüsü programa yazılamadı", false;
  if (!SetBPX(g.ret, 1 /* UE_SINGLESHOOT */, (void*)returned)) return err = "çağrının dönüşüne durma noktası konamadı", false;

  THREADLIST t{};
  DbgGetThreadList(&t);
  const bool step = trapped(hit);  // motor onun bir adımını bekliyor: durma noktası geçilince yeniden konacak
  NesterStepOverBreak(0, 0);
  auto stands = [&](bool park) {
    const HANDLE h = OpenThread(THREAD_ALL_ACCESS, FALSE, hit);
    CONTEXT c;
    if (h && control(h, c)) {
      const Over o{hit, (Addr)ip(c)};
      ip(c) = g_area.at + kNop;
      if (!park || SetThreadContext(h, &c)) g_over = o;  // adım köprüdeki boş komutta atılır
    }
    if (h) CloseHandle(h);
  };
  auto others = [&] {
    for (int i = 0; i < t.count; i++) {
      const DWORD id = t.list[i].BasicInfo.ThreadId;
      if (id == g.tid) continue;
      if (id == hit && step) stands(true), g_later = hit;
      else freeze(id);
    }
  };
  if (!g.own) {
    g.th = OpenThread(THREAD_ALL_ACCESS, FALSE, g.tid);
    if (!g.th || !save(g.th, g.was)) {
      if (t.list) BridgeFree(t.list);
      return DeleteBPX(g.ret), err = "iş parçacığının yazmaçları okunamadı", false;
    }
    if (g.tid == hit) stands(false);
    CONTEXT c;
    control(g.th, c);
    ip(c) = g_area.at + kCode, sp(c) = (sp(c) - 0x180) & ~(Addr)15;
    c.EFlags = (c.EFlags & ~kDirection) | kResume;
    tebRead(g.tid);
    if (SetThreadContext(g.th, &c)) others();
    else tebBack(), CloseHandle(g.th), g.th = nullptr, g.own = true;  // Windows bu programda iş parçacığının yerini değiştirtmiyor
  }
  if (g.own) {
    g.tid = 0, g.teb = 0;
    others();
    g.asleep = g_later != 0;
    g.th = CreateRemoteThread(process(), nullptr, 0, (LPTHREAD_START_ROUTINE)(g_area.at + kCode), nullptr, g.asleep ? CREATE_SUSPENDED : 0, &g.tid);
    if (!g.th) {
      err = "programda yeni iş parçacığı açılamadı (" + std::to_string(GetLastError()) + ")";
      if (t.list) BridgeFree(t.list);
      if (g_later) unpark(g_later);
      if (g_over.tid) NesterStepOverBreak((ULONG_PTR)g_over.at, g_over.tid);
      return thaw(), g_later = 0, DeleteBPX(g.ret), false;
    }
  }
  if (t.list) BridgeFree(t.list);
  g.on = true, g.t0 = clockMs();
  return true;
}

bool drop(std::string& err) {
  std::lock_guard l(g_m);
  if (!g.on) return err = "süren bir çağrı yok", false;
  if (DbgIsRunning()) return err = "program çalışıyor, önce duraklat", false;
  CONTEXT c;
  const Addr at = control(g.th, c) ? (Addr)ip(c) : 0;
  const std::string h = head("birakildi");
  DeleteBPX(g.ret);
  const bool now = back();
  send(h + '\t' + hex(at) + '\t' + (now ? '0' : '1'));
  if (shownThread() != g.shown) DbgCmdExecDirect(("switchthread " + hex(g.shown) + ", quiet").c_str());
  ended();
  return true;
}

void release() {
  std::lock_guard l(g_m);
  if (g.on) thaw(g_over.tid);  // durma noktasının üstünde duran bırakılsaydı aynı noktada yeniden dururdu
}

std::vector<std::pair<Addr, size_t>> areas() {
  std::lock_guard l(g_m);
  std::vector<std::pair<Addr, size_t>> v;
  for (const Addr p : g_area.pages) v.push_back({p, kSize});
  return v;
}
bool inBridge(Addr a) {
  std::lock_guard l(g_m);
  return std::any_of(g_area.pages.begin(), g_area.pages.end(), [&](Addr p) { return a - p < kSize; });
}

bool fault() {
  DWORD shown;
  {
    std::lock_guard l(g_m);
    const DEBUG_EVENT& e = *(const DEBUG_EVENT*)GetDebugData();
    if (!g.on || e.dwDebugEventCode != EXCEPTION_DEBUG_EVENT || e.u.Exception.dwFirstChance || e.dwThreadId != g.tid) return false;
    const EXCEPTION_RECORD& x = e.u.Exception.ExceptionRecord;
    std::string from;  // dosyanın dışında çıktıysa oraya nereden gidildiği
    if (!inside((Addr)x.ExceptionAddress)) {
      int n = 0;
      for (const Addr a : callers(g.th))
        if (inside(a) && n++ < 8) from += hex(a) + ' ';
    }
    send(head("istisna") + '\t' + hex(x.ExceptionCode) + '\t' + hex((Addr)x.ExceptionAddress) + '\t' + hex(x.NumberParameters > 0 ? x.ExceptionInformation[0] : 0) + '\t' + hex(x.NumberParameters > 1 ? x.ExceptionInformation[1] : 0) + '\t' + from);
    g_area.table = true;
    DeleteBPX(g.ret);
    back();
    shown = g.shown;
  }
  if (shownThread() != shown) DbgCmdExecDirect(("switchthread " + hex(shown) + ", quiet").c_str());
  ended();
  return true;
}

void onEvent(const DEBUG_EVENT& e) {
  std::lock_guard l(g_m);
  if (!g.on) g_over = {};  // program sürdürüldü
  if (!g_later || e.dwThreadId != g_later || e.dwDebugEventCode != EXCEPTION_DEBUG_EVENT) return;
  const DWORD c = e.u.Exception.ExceptionRecord.ExceptionCode;
  if (c != (DWORD)STATUS_SINGLE_STEP && c != 0x4000001E) return;
  if (g.on) freeze(e.dwThreadId);
  unpark(e.dwThreadId);
  g_later = 0;
  if (std::exchange(g.asleep, false)) ResumeThread(g.th);
}

void threadGone(DWORD tid) {
  std::lock_guard l(g_m);
  if (!g.on || tid != g.tid) return;
  send(head("bitti"), true);
  g.on = false, g_later = 0;
  thaw(), DeleteBPX(g.ret);
  if (g_over.tid && g_over.tid != tid) NesterStepOverBreak((ULONG_PTR)g_over.at, g_over.tid);
  CloseHandle(g.th), g.th = nullptr;
}

void processGone() {
  std::lock_guard l(g_m);
  for (auto& x : g.frozen) CloseHandle(x.second);
  if (g.th) CloseHandle(g.th);
  g = {}, g_area = {}, g_later = 0, g_over = {};
}

}  // namespace cagri
