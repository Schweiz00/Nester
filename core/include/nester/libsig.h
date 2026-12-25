// Neşter - kitaplık imzaları: derleyicinin eklediği fonksiyonları (CRT, STL) adıyla tanır (data/imzalar.bin)
#pragma once
#include "nester/program.h"

namespace nester {

struct LibRef {
  enum : u8 { Other = 0, Abs = 1, Rel = 2 };  // Rel + n: alanın ardında n bayt daha var (REL32_n)
  u16 off = 0;
  u8 size = 4, kind = Other;
  u32 name = 0;  // 0: adsız
};
struct LibSig {
  u32 key = 0;
  u16 len = 0;
  bool x64 = false;
  u64 hash = 0;  // adres taşıyan alanlar sıfırlanmış kodun özeti
  u32 name = 0;
  u32 refAt = 0;
  u16 refs = 0;
};

// Kodun başındaki komutlardan, adreslerden bağımsız arama anahtarı; 0: uygun değil
NESTER_API u32 codeKey(const u8* p, size_t n, bool x64);
NESTER_API u64 codeHash(const u8* p, size_t n);
NESTER_API bool saveLibSigs(const std::wstring& path, const std::vector<std::string>& names, const std::vector<LibSig>& sigs, const std::vector<LibRef>& refs, std::string& err);

// Kitaplık fonksiyonlarını bulup adlandırır; Function::library'yi işaretler. Dönüş: tanınan fonksiyon sayısı
size_t nameLibrary(Program& p);

}  // namespace nester
