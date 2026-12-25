// Neşter - assembler: yazılan komutu makine koduna çevirir (yama için)
#pragma once
#include "nester/x86.h"

namespace nester::x86 {

struct AsmOptions {
  // Ad ya da yazılan adres -> adres. "loc_140001000", "strlen", "140001000". İkincisi: köşeli parantez içinde mi
  std::function<bool(const std::string&, bool, u64&)> symbol;
};

// Bir ya da birden çok komut; satır sonu veya ';' ile ayrılır. "db 0x90, 'a'" gibi ham veri de yazılabilir.
// Uyan kodlamaların en kısası seçilir ve sonuç çözücüyle geri okunarak denetlenir. EVEX (AVX-512) desteklenmez.
NESTER_API bool assemble(std::string_view text, u64 va, bool x64, std::vector<u8>& out, std::string& err, const AsmOptions& o = {});

// n baytı tek parça boş komutlarla doldurur
NESTER_API std::vector<u8> nops(size_t n);

}  // namespace nester::x86
