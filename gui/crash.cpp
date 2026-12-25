// Neşter arayüzü - beklenmeyen hatada: notları kurtarır, nerede olduğunu dosyaya yazar
#include <windows.h>

#include <dbghelp.h>

#include "app.h"

#pragma comment(lib, "dbghelp.lib")

namespace app {

namespace {

std::string stackOf(EXCEPTION_POINTERS* e) {
  const HANDLE p = GetCurrentProcess(), t = GetCurrentThread();
  SymSetOptions(SYMOPT_LOAD_LINES | SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS);
  SymInitialize(p, nullptr, TRUE);
  std::string s = std::format("Hata kodu {:08X}, adres {:X}\r\n", e->ExceptionRecord->ExceptionCode, (u64)e->ExceptionRecord->ExceptionAddress);
  if (e->ExceptionRecord->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && e->ExceptionRecord->NumberParameters > 1)
    s += std::format("{:X} adresini {}\r\n", (u64)e->ExceptionRecord->ExceptionInformation[1], e->ExceptionRecord->ExceptionInformation[0] ? "yazarken" : "okurken");
  CONTEXT c = *e->ContextRecord;
  STACKFRAME64 f{};
  f.AddrPC.Offset = c.Rip, f.AddrFrame.Offset = c.Rbp, f.AddrStack.Offset = c.Rsp;
  f.AddrPC.Mode = f.AddrFrame.Mode = f.AddrStack.Mode = AddrModeFlat;
  for (int i = 0; i < 40 && StackWalk64(IMAGE_FILE_MACHINE_AMD64, p, t, &f, &c, nullptr, SymFunctionTableAccess64, SymGetModuleBase64, nullptr) && f.AddrPC.Offset; i++) {
    const DWORD64 a = f.AddrPC.Offset;
    char buf[sizeof(SYMBOL_INFO) + 512]{};
    SYMBOL_INFO* q = (SYMBOL_INFO*)buf;
    q->SizeOfStruct = sizeof(SYMBOL_INFO), q->MaxNameLen = 511;
    DWORD64 d = 0;
    DWORD ld = 0;
    IMAGEHLP_LINE64 l{sizeof l};
    IMAGEHLP_MODULE64 m{sizeof m};
    s += SymGetModuleInfo64(p, a, &m) ? std::format("  {}+{:X}", m.ModuleName, a - m.BaseOfImage) : std::format("  {:X}", a);
    if (SymFromAddr(p, a, &d, q)) s += std::string("  ") + q->Name;
    if (SymGetLineFromAddr64(p, a - 1, &ld, &l)) s += std::format("  {}:{}", strrchr(l.FileName, '\\') ? strrchr(l.FileName, '\\') + 1 : l.FileName, l.LineNumber);
    s += "\r\n";
  }
  return s;
}

bool rescue() {
  __try {
    return doc && doc->s->dirty() && doc->s->saveNotes();
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

LONG WINAPI onCrash(EXCEPTION_POINTERS* e) {
  static LONG once = 0;
  if (InterlockedExchange(&once, 1)) return EXCEPTION_EXECUTE_HANDLER;
  const std::string s = stackOf(e);
  if (hidden) {
    DWORD n = 0;
    WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), s.data(), (DWORD)s.size(), &n, nullptr);
    return EXCEPTION_EXECUTE_HANDLER;
  }
  const bool saved = rescue();
  const std::wstring path = dataDir() + L"\\cokme.txt";
  CreateDirectoryW(dataDir().c_str(), nullptr);
  writeFile(path, s);
  MessageBoxW(nullptr, ((saved ? L"Neşter beklenmeyen bir hatayla karşılaştı ve kapanıyor. Adların ve yorumların kaydedildi.\n\nAyrıntı: " : L"Neşter beklenmeyen bir hatayla karşılaştı ve kapanıyor.\n\nAyrıntı: ") + path).c_str(), L"Neşter", MB_ICONERROR);
  return EXCEPTION_EXECUTE_HANDLER;
}

}  // namespace

void catchCrashes() { SetUnhandledExceptionFilter(onCrash); }

}  // namespace app
