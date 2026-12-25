// Fonksiyon keşfi testi: PDB'deki gerçek fonksiyon listesiyle bizim bulduklarımızı karşılaştırır.
// Analiz PDB'yi yalnız isim için kullanır; başlangıç adresleri tamamen kendi keşfimizdir.
#include <windows.h>

#include <dbghelp.h>

#include <cstdio>

#include "nester/program.h"
using namespace nester;

struct Sym {
  std::string name;
  u32 size;
};

int wmain(int argc, wchar_t** argv) {
  if (argc < 2) return 2;
  int show = argc > 2 ? _wtoi(argv[2]) : 15;
  std::string err;
  auto img = Image::load(argv[1], err);
  if (!img) return printf("%s\n", err.c_str()), 1;
  auto p = Program::analyze(img);
  HANDLE h = GetCurrentProcess();
  SymSetOptions(SYMOPT_UNDNAME | SYMOPT_IGNORE_CVREC);
  std::wstring dir = img->path.substr(0, img->path.find_last_of(L"\\/"));
  SymInitializeW(h, dir.c_str(), FALSE);
  DWORD64 b = SymLoadModuleExW(h, nullptr, argv[1], nullptr, img->base, (DWORD)img->mem.size(), nullptr, 0);
  std::map<u64, Sym> pdb;
  SymEnumSymbols(
      h, b, "*",
      [](PSYMBOL_INFO s, ULONG size, PVOID c) -> BOOL {
        if (s->Tag == 5 && size) (*(std::map<u64, Sym>*)c)[s->Address] = {s->Name, size};
        return TRUE;
      },
      &pdb);
  if (pdb.empty()) return printf("PDB yok\n"), 1;
  size_t hit = 0, miss = 0, extra = 0, split = 0, over = 0;
  std::vector<std::string> lines;
  for (auto& [va, s] : pdb) {
    if (p->functionIndex(va) >= 0) { hit++; continue; }
    miss++;
    if ((int)miss <= show) lines.push_back(std::format("  KACAN  {:X} {} ({} bayt), icinde: {}", va, s.name.substr(0, 60), s.size, p->functionContaining(va) >= 0 ? p->functionName(p->funcs[p->functionContaining(va)]) : "-"));
  }
  int nx = 0, no = 0;
  for (auto& f : p->funcs) {
    auto it = pdb.upper_bound(f.va);
    const Sym* own = nullptr;
    u64 at = 0;
    if (it != pdb.begin()) --it, own = &it->second, at = it->first;
    if (own && at != f.va && f.va < at + own->size) {
      split++;
      if (nx++ < show) lines.push_back(std::format("  BOLUNEN {:X} -> {} +{:X}", f.va, own->name.substr(0, 60), f.va - at));
    } else if (!own || at != f.va) {
      if (!f.thunk) extra++;
    } else {
      for (auto& bl : f.blocks)
        if (bl.start < at || bl.end > at + own->size) {
          over++;
          if (no++ < show) lines.push_back(std::format("  TASAN  {:X} {} blok {:X}", at, own->name.substr(0, 60), bl.start));
          break;
        }
    }
  }
  printf("PDB %zu fonksiyon | bulunan %zu (%%%.2f) | kacan %zu | govde ortasinda baslayan %zu | sinirini asan %zu | PDB'de olmayan %zu\n", pdb.size(), hit, 100.0 * hit / pdb.size(), miss, split, over, extra);
  for (auto& l : lines) printf("%s\n", l.c_str());
  return 0;
}
