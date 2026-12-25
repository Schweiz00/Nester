// Kitaplık tanıma testi: PDB gizlenerek analiz edilir, verilen adlar PDB'deki gerçek adlarla karşılaştırılır.
//   ad_check <dosya> [gösterilecek satır]
#include <windows.h>

#include <dbghelp.h>

#include <cstdio>

#include "nester/program.h"
using namespace nester;

namespace {
// Karşılaştırma için: şablon parametreleri, boşluklar ve ad alanı ayrıntıları atılır
std::string tidy(std::string s) {
  std::string r;
  int d = 0;
  for (size_t i = 0; i < s.size(); i++) {
    const char c = s[i];
    if (c == '<' && !(i >= 8 && s.compare(i - 8, 8, "operator") == 0)) d++;
    else if (c == '>' && d) d--;
    else if (!d && c != ' ' && c != '`' && c != '\'') r += c;
  }
  while (!r.empty() && r[0] == '_') r.erase(0, 1);
  return r;
}
}  // namespace

int wmain(int argc, wchar_t** argv) {
  if (argc < 2) return 2;
  const int show = argc > 2 ? _wtoi(argv[2]) : 15;
  std::string err;
  auto img = Image::load(argv[1], err);
  if (!img) return printf("%s\n", err.c_str()), 1;
  img->pdbPath.clear();
  auto p = Program::analyze(img);
  HANDLE h = GetCurrentProcess();
  SymSetOptions(SYMOPT_UNDNAME | SYMOPT_IGNORE_CVREC);
  const std::wstring dir = img->path.substr(0, img->path.find_last_of(L"\\/"));
  SymInitializeW(h, dir.c_str(), FALSE);
  const DWORD64 b = SymLoadModuleExW(h, nullptr, argv[1], nullptr, img->base, (DWORD)img->mem.size(), nullptr, 0);
  std::map<u64, std::set<std::string>> pdb;
  SymEnumSymbols(
      h, b, "*",
      [](PSYMBOL_INFO s, ULONG, PVOID c) -> BOOL {
        (*(std::map<u64, std::set<std::string>>*)c)[s->Address].insert(s->Name);
        return TRUE;
      },
      &pdb);
  if (pdb.empty()) return printf("PDB yok\n"), 1;
  size_t right = 0, wrong = 0, inner = 0, none = 0, named = 0;
  std::vector<std::string> bad, miss;
  for (auto& f : p->funcs) {
    auto it = pdb.find(f.va);
    if (it == pdb.end() || f.thunk) continue;
    const std::string mine = p->symbol(f.va);
    if (mine.empty() || mine.find("sub_") == 0) {
      if (f.library) { inner++; continue; }
      none++;
      if ((int)miss.size() < show) miss.push_back(std::format("  ADSIZ {:X} {} ({} komut)", f.va, it->second.begin()->substr(0, 90), f.insns));
      continue;
    }
    named++;
    bool ok = false;
    for (auto& n : it->second) ok |= tidy(n) == tidy(mine);
    if (ok) right++;
    else {
      wrong++;
      if ((int)bad.size() < show) bad.push_back(std::format("  YANLIS {:X} {} -> gercek {}", f.va, mine.substr(0, 60), it->second.begin()->substr(0, 80)));
    }
  }
  printf("%s: adlandirilan %zu, dogru %zu, farkli %zu; adsiz ama kitaplik %zu; taninmayan %zu\n", img->name.c_str(), named, right, wrong, inner, none);
  for (auto& l : bad) printf("%s\n", l.c_str());
  for (auto& l : miss) printf("%s\n", l.c_str());
  printf("main: %llX %s\n", p->mainVa, p->mainVa && pdb.count(p->mainVa) ? pdb[p->mainVa].begin()->c_str() : "?");
  return 0;
}
