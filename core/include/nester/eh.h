// Neşter - istisna blokları: C++ try/catch, yerel nesne temizliği, __try / __except / __finally
#pragma once
#include "nester/pe.h"

namespace nester {

// Bir yerdeki yığın durumu, fonksiyonun girişindeki sp'ye göre
struct UnwindFrame {
  i32 sp = 0;
  int reg = -1;  // çerçeve yazmacı
  i32 regOff = 0;
};

struct EhBlock {
  enum Kind : u8 { Catch, Cleanup, Filter, Except, Finally };
  Kind kind = Catch;
  u64 func = 0;            // sahibi olan fonksiyon
  u64 handler = 0;         // bloğun kodu
  u64 begin = 0, end = 0;  // korunan aralık; bilinmiyorsa 0
  std::string type;        // Catch: yakalanan tip, "..." hepsi
  u64 filter = 0;          // Except: süzgeç fonksiyonu; sabitse 0
  u64 anchor = 0;          // x86: istisna tablosunun adresi (sahibi buradan bulunur)
  bool inside = false;     // gövde, sahibinin olağan akışının içinde (ayrıca gösterilmez)
  bool pad = false;        // GCC: gövde sahibinin parçasıdır, onun yığınıyla başlar (rax: istisna, rdx: hangi catch)
  UnwindFrame frame;       // pad: o andaki yığın
  int index = 0;           // pad: rdx'teki sıra (hangi catch)
};
NESTER_API const char* ehKindName(EhBlock::Kind k);

// Görüntüdeki istisna tablolarını okur. x64'te sahipleri de bellidir; x86'da yalnız anchor doludur.
std::vector<EhBlock> readExceptionBlocks(const Image& I);

// x64: fonksiyonun giriş kodundan sonraki yığın durumu
UnwindFrame unwindFrame(const Image& I, u32 rva);

}  // namespace nester
