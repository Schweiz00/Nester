// Decompiler'ın giriş noktası: adımları sırayla çalıştırır.
#include <windows.h>

#include <malloc.h>

#include "golang.h"
#include "helpers.h"
#include "ir.h"

namespace nester {

std::string Decompiled::text() const {
  std::string s;
  for (auto& l : lines) s += l.text, s += '\n';
  return s;
}

static Decompiled decompileFn(const Program& p, const Signatures& s, const ClassMap* c, const Function& f, const DecompileOptions& o) {
  Decompiled d;
  if (f.blocks.empty()) {
    d.error = "fonksiyonun kodu yok";
    return d;
  }
  if (o.compilable && f.go) {
    d.error = "Go fonksiyonları birden çok yazmaçla sonuç döndürür; bu çağrı kuralının C karşılığı yok";
    return d;
  }
  ir::Func fn(p, s, c, f);
  const TypeScope scope(o.compilable ? nullptr : fn.ov->types.get(), o.compilable ? nullptr : p.debug.get());
  if (o.compilable) fn.ov = std::make_shared<Overrides>();
  fn.exact = o.plain, fn.check = o.check;
  auto show = [&] {
    std::string t = ir::dump(fn);
    for (size_t i = 0; i < t.size();) {
      size_t j = t.find('\n', i);
      if (j == t.npos) j = t.size();
      CodeLine l;
      l.text = t.substr(i, j - i);
      d.lines.push_back(std::move(l));
      i = j + 1;
    }
    d.ok = true;
    return d;
  };
  if (!(f.virt ? ir::devirtualize(fn, d.error) : ir::lift(fn, d.error))) return d;
  if (o.ir == 1) return show();
  if (!ir::toSSA(fn)) {
    d.error = "akış kurulamadı";
    return d;
  }
  if (f.virt) ir::renameVars(fn, fn.dv.lo, fn.dv.hi);
  if (o.ir == 2) return show();
  ir::optimize(fn);
  if (o.ir == 3) return show();
  d.broken = fn.broken;
  ir::emitC(fn, d, o);
  d.sig = fn.sig;
  d.asmLines = fn.asmCount;
  for (auto& [at, k] : fn.litAt) d.builtStrings.push_back({at, fn.lits[k].first});
  d.warnings.insert(d.warnings.begin(), fn.warnings.begin(), fn.warnings.end());
  d.ok = true;
  return d;
}

#ifdef NESTER_IZLE  // geliştirme: çökmenin yığını
}  // namespace nester
#include <dbghelp.h>
#include <mutex>
#pragma comment(lib, "dbghelp.lib")
namespace nester {
static int tellCrash(EXCEPTION_POINTERS* x) {
  static std::mutex m;
  std::lock_guard<std::mutex> lock(m);
  HANDLE pr = GetCurrentProcess();
  static bool ready = (SymSetOptions(SYMOPT_LOAD_LINES | SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS), SymInitialize(pr, nullptr, TRUE));
  CONTEXT c = *x->ContextRecord;
  STACKFRAME64 f{};
  f.AddrPC.Offset = c.Rip, f.AddrFrame.Offset = c.Rbp, f.AddrStack.Offset = c.Rsp;
  f.AddrPC.Mode = f.AddrFrame.Mode = f.AddrStack.Mode = AddrModeFlat;
  fprintf(stderr, "ÇÖKME %08lX @%llX (hazır %d)\n", x->ExceptionRecord->ExceptionCode, (unsigned long long)c.Rip, (int)ready);
  for (int i = 0; i < 30 && StackWalk64(IMAGE_FILE_MACHINE_AMD64, pr, GetCurrentThread(), &f, &c, nullptr, SymFunctionTableAccess64, SymGetModuleBase64, nullptr); i++) {
    alignas(SYMBOL_INFO) char buf[sizeof(SYMBOL_INFO) + 512];
    auto* s = (SYMBOL_INFO*)buf;
    s->SizeOfStruct = sizeof(SYMBOL_INFO), s->MaxNameLen = 511;
    DWORD64 d = 0;
    DWORD dl = 0;
    IMAGEHLP_LINE64 l{};
    l.SizeOfStruct = sizeof l;
    const bool hs = SymFromAddr(pr, f.AddrPC.Offset, &d, s), hl = SymGetLineFromAddr64(pr, f.AddrPC.Offset, &dl, &l);
    fprintf(stderr, "  %2d %s+%llX  %s:%lu\n", i, hs ? s->Name : "?", (unsigned long long)d, hl ? l.FileName : "", hl ? l.LineNumber : 0);
  }
  fflush(stderr);
  return EXCEPTION_EXECUTE_HANDLER;
}
#define NESTER_FILTER(x) tellCrash(x)
#else
#define NESTER_FILTER(x) EXCEPTION_EXECUTE_HANDLER
#endif

// Bozuk ya da bilerek zorlaştırılmış bir fonksiyon bütün programı düşürmesin
unsigned long guardedCall(void (*fn)(void*), void* a) {
  __try {
    fn(a);
    return 0;
  } __except (NESTER_FILTER(GetExceptionInformation())) {
    const unsigned long c = GetExceptionCode();
    if (c == EXCEPTION_STACK_OVERFLOW) _resetstkoflw();
    return c;
  }
}

Decompiled decompile(const Program& p, const Signatures& s, const ClassMap* c, const Function& f, const DecompileOptions& o) {
  struct Args {
    const Program& p;
    const Signatures& s;
    const ClassMap* c;
    const Function& f;
    const DecompileOptions& o;
    Decompiled d;
  } a{p, s, c, f, o, {}};
  const unsigned long e = guardedCall(
      [](void* q) {
        Args& x = *(Args*)q;
        x.d = decompileFn(x.p, x.s, x.c, x.f, x.o);
      },
      &a);
  if (e) {
    a.d = {};
    a.d.crash = e;
    a.d.error = std::format("çözümlenemedi (iç hata {:08X})", e);
  }
  return std::move(a.d);
}

}  // namespace nester
