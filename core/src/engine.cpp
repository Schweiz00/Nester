// İkinci motorun DLL'ini gerektiğinde yükler. DLL yoksa program onsuz çalışır.
#include "nester/engine.h"

#include <windows.h>

namespace nester {

std::unique_ptr<Engine> openEngine(const Program& p, const Signatures& s, const ClassMap* c, std::string& err) {
  using Open = Engine* (*)(const Program*, const Signatures*, const ClassMap*, std::string*);
  static const Open open = [] {
    const HMODULE m = LoadLibraryExW((moduleDir() + L"\\nester_ghidra.dll").c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    return m ? (Open)GetProcAddress(m, "nesterOpenEngine") : nullptr;
  }();
  if (!open) return err = "nester_ghidra.dll bulunamadı", nullptr;
  return std::unique_ptr<Engine>(open(&p, &s, c, &err));
}

}  // namespace nester
