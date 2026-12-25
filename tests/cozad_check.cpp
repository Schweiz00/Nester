// Ad çözme testi.
//   cozad_check <dosya.txt>                          "karışık ad <TAB> beklenen" satırlarını demangle ile karşılaştırır
//   cozad_check <dosya.txt> bozuk [saniye] [tohum]   adları rastgele bozup çözdürür: çökmemeli, takılmamalı, metin büyümemelidir
//   cozad_check <dosya.txt> bozuk 0 TOHUM            tek tur, her ad çözülmeden önce yazılır: çökerten son satırdakidir
#include <windows.h>

#include <chrono>
#include <cstdio>
#include <random>

#include "nester/pe.h"
using namespace nester;

namespace {
// Dosyadakilere ek olarak: Itanium ve MSVC dil bilgisinin her köşesinden, bir de PDB'lerde hazır yazılan adlardan
const char* const kinds[] = {
    "_ZNSt6vectorIiSaIiEE9push_backERKi", "_ZNSt8_Rb_treeISsSt4pairIKSsiESt10_Select1stIS2_ESt4lessISsESaIS2_EE8_M_eraseEPSt13_Rb_tree_nodeIS2_E",
    "_ZSt4moveIRSsEONSt16remove_referenceIT_E4typeEOS2_", "_ZN3app5HesapC2ERKS0_", "_ZN3app5HesapD0Ev", "_ZN1BCI21AEi", "_ZTVN10__cxxabiv120__si_class_type_infoE",
    "_ZTIN3app5HesapE", "_ZTSSt9exception", "_ZThn16_N1C1gEv", "_ZTv0_n24_NSoD1Ev", "_ZTC1D0_1B", "_ZGVZN1a1bEvE1c", "_ZZN1a1bEvENKUlT_E0_clIiEEDaS1_", "_ZZ4mainE1s_0",
    "_ZN12_GLOBAL__N_13fooEv", "_ZNKSt7__cxx1112basic_stringIcSt11char_traitsIcESaIcEE4sizeEv", "_Z1gB3abcv", "_Z3addIiEDTplfp_fp_ET_S1_", "_Z1fILi3EEvRAT__i",
    "_Z1fILb1ELc65ELm7ELDnEEvv", "_Z1hIJidcEEvDpT_", "_Z1fM1AFivE", "_Z1fPFvPFvvEE", "_Z1fDv4_f", "_Z1fPA3_A4_i", "_ZN1AcvT_IiEEv", "_ZplRK1AS1_", "_ZN1AixEi",
    "_ZnwmSt11align_val_tRKSt9nothrow_t", "_Zli3_kmy", "_Z1fIXsr1AIT_EE1xEEvv", "_Z1fIiEvPAgtstT_Li4E_c", "_Z1fIL_Z1gvEEvv", "_Z1fPDOLb1EFvvE", "_Z1fIiEvDTdtfp_1xE",
    "_Z1fU8__strongP11objc_object", "_Z1fDhDfDdDeDiDsDuDnCiGe", "_ZN1a1bEv.part.0.cold", "_Z1fIXcvT_ilLi1EEEvv", "_Z1fIiEvDTcl1gspfp_EE", "_ZNUt_1fEv",
    "??0Foo@@QEAA@XZ", "?f@?$A@H@@QEAAXPEBD@Z", "??_R4type_info@@6B@", "?dtor$0@?0??f@@YAXXZ@4HA", "?g@@YAP6AHH@ZXZ", "?x@@3PAY02HA", "??$max@H@std@@YAAEBHAEBH0@Z",
    "??__Einit@@YAXXZ", "?f@@YAXV?$vector@HV?$allocator@H@std@@@std@@@Z", "??R<lambda_0123456789abcdef0123456789abcdef>@@QEBA@XZ", ".?AV?$A@$$A6AXXZ@@", "?h@@YAX$$QEAH@Z", "??BA@@QEAAHXZ",
    "class std::map<std::basic_string<char,std::char_traits<char>,std::allocator<char> >,int,std::less<int>,std::allocator<std::pair<int const,int> > >::find",
    "std::unique_ptr<A,std::default_delete<A> >::reset", "core::ptr::drop_in_place<alloc::vec::Vec<tuple$<ref$<str$>,u32>,alloc::alloc::Global> >", "impl$0::fmt", "enum2$<core::option::Option<slice2$<u8> > >"};

std::string spoil(const std::vector<std::string>& good, std::mt19937_64& r) {
  static const char* const odd[] = {"18446744073709551615", "18446744073709551595", "4294967295", "2147483647", "99999", "0", "_", "E", "B_", "B0_", "S_", "S0_", "SZ_", "T_", "T0_", "I", "N", "NK", "X",
                                    "fp", "fL", "fpT", "sr", "cv", "cl", "il", "tl", "C", "CI", "CI1", "D", "J", "Dp", "Dt", "DT", "Dv", "DO", "L", "L_Z", "Z", "Ul", "Ut", "u", "St", "F", "M", "A", "P", "RIC1a",
                                    "?$", "@", "@@", "?", "??", "P6A", "$$", "<", ">", ",", " >", "::", "std::", "`", "'", "$", "."};
  auto pick = [&](size_t n) { return n ? (size_t)(r() % n) : 0; };
  std::string s = good[pick(good.size())];
  const std::string kind = s.substr(0, 2);
  for (size_t k = 1 + pick(5); k--;) {
    const size_t a = pick(s.size() + 1);
    switch (pick(6)) {
      case 0: s.resize(a); break;
      case 1: s.insert(a, odd[pick(std::size(odd))]); break;
      case 2: s.replace(a, pick(6), odd[pick(std::size(odd))]); break;
      case 3: {  // başka bir adın bir parçası
        const std::string& o = good[pick(good.size())];
        const size_t b = pick(o.size());
        s.insert(a, o, b, 1 + pick(o.size() - b));
        break;
      }
      case 4: {  // iç içe: aynı parça ardı ardına, ender olarak binlerce kez
        const std::string part = s.substr(a, 1 + pick(24));
        std::string many;
        for (size_t n = pick(r() % 50 ? 40 : 8000); n--;) many += part;
        if (s.size() + many.size() < 200000) s.insert(a, many);
        break;
      }
      default:
        if (a < s.size()) s[a] = (char)(33 + pick(94));
    }
  }
  if (r() % 8) s.replace(0, 2, kind);  // başı bozulan ad hiç çözülmeden geri döner
  return s;
}

// Programın harcadığı işlemci süresi, saniye: bilgisayar başka işlerle doluyken de aynı sonucu verir
double cpuTime() {
  FILETIME made{}, ended{}, kernel{}, user{};
  GetProcessTimes(GetCurrentProcess(), &made, &ended, &kernel, &user);
  auto ticks = [](const FILETIME& f) { return (u64)f.dwHighDateTime << 32 | f.dwLowDateTime; };
  return (double)(ticks(kernel) + ticks(user)) / 1e7;
}

int spoilt(std::vector<std::string> good, double secs, u64 seed) {
  using Clock = std::chrono::steady_clock;
  auto since = [](Clock::time_point t) { return std::chrono::duration<double>(Clock::now() - t).count(); };
  good.insert(good.end(), std::begin(kinds), std::end(kinds));
  const auto t0 = Clock::now();
  size_t n = 0, solved = 0, bad = 0;
  double slow = 0;
  do {
    printf("%llu\n", seed), fflush(stdout);
    std::mt19937_64 r(seed++);
    for (int i = 0; i < 1000; i++, n++) {
      const std::string s = spoil(good, r);
      if (!secs) printf("%s\n", s.c_str()), fflush(stdout);
      const double t = cpuTime();
      const std::string name = demangle(s);
      const size_t out = name.size() + demangle(s, false).size() + demangleType(s).size() + demangleItaniumType(s.substr(std::min<size_t>(2, s.size()))).size() + prettyName(s).size() + undecorate(s).size();
      const double d = cpuTime() - t;
      solved += name != s, slow = std::max(slow, d);
      if (d < 1 && out < 500000 + s.size() * 40) continue;
      bad++, printf("HATA %.1f sn, %zu harften %zu harf: %.400s\n", d, s.size(), out, s.c_str());
    }
  } while (since(t0) < secs);
  printf("%zu bozuk ad, %zu tanesi yine de çözüldü, en yavaşı %.0f ms, hata %zu\n", n, solved, slow * 1000, bad);
  return bad ? 1 : 0;
}
}  // namespace

int wmain(int argc, wchar_t** argv) {
  if (argc < 2) return 2;
  std::vector<u8> text;
  std::string err;
  if (!readFile(argv[1], text, err)) return printf("%s\n", err.c_str()), 1;
  int right = 0, wrong = 0;
  std::vector<std::string> names;
  const bool only = argc > 2 && !wcscmp(argv[2], L"bozuk");
  std::string_view s((const char*)text.data(), text.size());
  while (!s.empty()) {
    const size_t e = std::min(s.find('\n'), s.size()), t = s.substr(0, e).find('\t');
    const std::string_view line = s.substr(0, e);
    s.remove_prefix(std::min(e + 1, s.size()));
    if (line.empty() || line[0] == '#' || t == line.npos) continue;
    names.emplace_back(line.substr(0, t));
    if (only) continue;
    const std::string got = demangle(names.back()), want(line.substr(t + 1));
    if (got == want) { right++; continue; }
    wrong++;
    printf("%.*s\n   beklenen %s\n   bulunan  %s\n", (int)t, line.data(), want.c_str(), got.c_str());
  }
  if (only) {  // çözümleme iş parçacıklarının yığını 1 MB'tır; pay kalsın diye yarısıyla denenir
    auto job = [&] { return (DWORD)spoilt(std::move(names), argc > 3 ? _wtof(argv[3]) : 20, argc > 4 ? wcstoull(argv[4], nullptr, 10) : 1); };
    const HANDLE t = CreateThread(nullptr, 512 << 10, [](void* p) -> DWORD { return (*(decltype(job)*)p)(); }, &job, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
    DWORD code = 1;
    if (t) WaitForSingleObject(t, INFINITE), GetExitCodeThread(t, &code);
    return (int)code;
  }
  printf("dogru %d, yanlis %d\n", right, wrong);
  return wrong ? 1 : 0;
}
