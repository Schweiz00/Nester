// Bozuk dosya testi: sağlam bir dosyanın başlıkları, tabloları ve kodu rastgele bozulur, her biri baştan sona analiz edilir,
// çözülür ve raporlanır. Program ne kadar bozuk olursa olsun çökmemeli, takılmamalıdır.
//   bozuk_check <dosya> [saniye] [tohum]      her denemenin tohumu önce yazılır: çökerse son satırdan yinelenir
//   bozuk_check <dosya> 0 TOHUM               tek deneme
#include <windows.h>
#include <dbghelp.h>

#include <chrono>
#include <cstdio>
#include <random>

#include "nester/session.h"
using namespace nester;

namespace {
std::vector<u8> spoil(std::vector<u8> f, u64 seed, std::string& what) {
  std::mt19937_64 r(seed);
  auto pick = [&](u64 n) { return n ? r() % n : 0; };
  static const u32 odd[] = {0, 1, 0x7F, 0xFF, 0x1000, 0x7FFFFFFF, 0x80000000, 0xFFFFFFFF, 0xFFFFFFF0, 0xFFFF, 0x10000, 0x40000000};
  auto put = [&](size_t at) {
    if (at + 4 > f.size()) return;
    const u32 v = r() & 1 ? odd[pick(std::size(odd))] : (u32)r();
    std::memcpy(&f[at], &v, r() & 1 ? 4 : r() & 1 ? 2 : 1);
  };
  u32 nt = 0;
  if (f.size() > 0x40) std::memcpy(&nt, &f[0x3C], 4);
  if (nt + 0x200ull > f.size()) nt = 0;
  const size_t head = std::min<size_t>(f.size(), nt + 0x400), times = 1 + pick(6);
  switch (seed % 8) {
    case 0: what = "kesik", f.resize((size_t)pick(f.size()) + 1); break;
    case 1: what = "başlık"; for (size_t i = 0; i < times; i++) put(nt + (size_t)pick(0x108)); break;
    case 2: what = "dizinler"; for (size_t i = 0; i < times; i++) put(nt + 0x78 + (size_t)pick(0x90)); break;
    case 3: what = "bölüm tablosu"; for (size_t i = 0; i < times; i++) put(nt + 0xF8 + (size_t)pick(0x140)); break;
    case 4: what = "her yer"; for (size_t i = 0; i < times * 40; i++) put((size_t)pick(f.size())); break;
    case 5: what = "başta sıfır"; { const size_t a = (size_t)pick(head), n = (size_t)pick(512); for (size_t i = a; i < a + n && i < f.size(); i++) f[i] = 0; } break;
    case 6: what = "kayma"; { const size_t a = (size_t)pick(f.size()), n = 1 + (size_t)pick(4096); f.insert(f.begin() + (ptrdiff_t)a, n, (u8)r()); } break;
    default: what = "kod"; { const size_t a = std::min<size_t>(head + (size_t)pick(f.size() / 2 + 1), f.size()), n = std::min<size_t>((size_t)pick(20000), f.size() - a); for (size_t i = a; i < a + n; i++) if (pick(4) == 0) f[i] = (u8)r(); } break;
  }
  return f;
}
}  // namespace

// Çökünce nerede olduğunu yazar. İş ayrı bir iş parçacığında yapılır: yığın taşmasında çökenin yığınında yer kalmaz.
struct Crash {
  EXCEPTION_POINTERS* info = nullptr;
  HANDLE thread = nullptr, hit = CreateEventW(nullptr, FALSE, FALSE, nullptr), done = CreateEventW(nullptr, FALSE, FALSE, nullptr);
} crash;

DWORD WINAPI walker(void*) {
  WaitForSingleObject(crash.hit, INFINITE);
  const HANDLE self = GetCurrentProcess();
  SymSetOptions(SYMOPT_LOAD_LINES | SYMOPT_UNDNAME);
  SymInitialize(self, nullptr, TRUE);
  const auto* e = crash.info->ExceptionRecord;
  printf("ÇÖKTÜ %08lX, adres %p, veri %llX\n", e->ExceptionCode, e->ExceptionAddress, e->NumberParameters > 1 ? (u64)e->ExceptionInformation[1] : 0);
  CONTEXT c = *crash.info->ContextRecord;
  STACKFRAME64 f{};
  f.AddrPC = {c.Rip, 0, AddrModeFlat}, f.AddrFrame = {c.Rbp, 0, AddrModeFlat}, f.AddrStack = {c.Rsp, 0, AddrModeFlat};
  std::string last;
  int same = 0;
  for (int i = 0; i < 4000 && StackWalk64(IMAGE_FILE_MACHINE_AMD64, self, crash.thread, &f, &c, nullptr, SymFunctionTableAccess64, SymGetModuleBase64, nullptr); i++) {
    alignas(SYMBOL_INFO) char b[sizeof(SYMBOL_INFO) + 512]{};
    auto* y = (SYMBOL_INFO*)b;
    y->SizeOfStruct = sizeof(SYMBOL_INFO), y->MaxNameLen = 511;
    IMAGEHLP_LINE64 l{sizeof(l)};
    DWORD64 d = 0;
    DWORD x = 0;
    const DWORD64 pc = f.AddrPC.Offset - (i ? 1 : 0);
    std::string s = SymFromAddr(self, pc, &d, y) ? y->Name : "?";
    if (SymGetLineFromAddr64(self, pc, &x, &l)) s += std::format("  {}:{}", std::string_view(l.FileName).substr(std::string_view(l.FileName).find_last_of('\\') + 1), l.LineNumber);
    if (s == last) { same++; continue; }
    if (same) printf("     … %d kez daha\n", same), same = 0;
    if (i > 60 && i < 3960) continue;
    printf("  %3d %s\n", i, s.c_str()), last = s;
  }
  fflush(stdout);
  SetEvent(crash.done);
  return 0;
}

LONG WINAPI onCrash(EXCEPTION_POINTERS* p) {
  crash.info = p;
  DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &crash.thread, 0, FALSE, DUPLICATE_SAME_ACCESS);
  SetEvent(crash.hit), WaitForSingleObject(crash.done, 60000);
  return EXCEPTION_CONTINUE_SEARCH;
}

int wmain(int argc, wchar_t** argv) {
  SetConsoleOutputCP(65001);
  CreateThread(nullptr, 0, walker, nullptr, 0, nullptr);
  SetUnhandledExceptionFilter(onCrash);
  if (argc < 2) return 2;
  std::vector<u8> good;
  std::string err;
  if (!readFile(argv[1], good, err)) return printf("%s\n", err.c_str()), 2;
  const double secs = argc > 2 ? _wtof(argv[2]) : 20;
  u64 seed = argc > 3 ? wcstoull(argv[3], nullptr, 10) : 1;
  const auto t0 = std::chrono::steady_clock::now();
  auto since = [](auto t) { return std::chrono::duration<double>(std::chrono::steady_clock::now() - t).count(); };
  size_t n = 0, opened = 0, funcs = 0;
  double slow = 0;
  u64 slowSeed = 0;
  do {
    std::string what;
    auto bad = spoil(good, seed, what);
    printf("%llu %s\n", seed, what.c_str()), fflush(stdout);
    const auto t = std::chrono::steady_clock::now();
    n++;
    if (auto img = Image::parse(std::move(bad), "bozuk.exe", err)) {
      img->sha256 = std::format("bozuk-deneme-{}", seed);  // not dosyası okunmasın
      if (auto s = Session::open(std::shared_ptr<const Image>(img), err)) {
        opened++, funcs += s->program->funcs.size();
        for (u32 f = 0; f < s->program->funcs.size() && f < 40; f++) (void)s->code(f)->text();
        (void)s->reportJson(20), (void)s->reportHtml();
        s->search("a"), s->search("48 8B ??");
        const std::string l = s->listing();
        (void)l;
      }
    }
    if (const double d = since(t); d > slow) slow = d, slowSeed = seed;
    seed++;
  } while (since(t0) < secs);
  printf("tamam: %zu deneme, %zu acildi, %zu fonksiyon, en uzun %.1f sn (tohum %llu)\n", n, opened, funcs, slow, slowSeed);
  return 0;
}
