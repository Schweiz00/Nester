// GCC ve MinGW programlarının (Itanium C++ ABI) kayıtları: istisna tabloları, .eh_frame, soğuk parçalar.
// Biçimlerin okunuşu Ghidra'dan uyarlandı (exceptionhandlers/gcc, Apache 2.0); bkz. third_party/KAYNAKLAR.txt
#pragma once
#include "nester/eh.h"
#include "nester/program.h"

#include "limit.h"

namespace nester::gcc {

// .eh_frame kaydı: 32 bit MinGW'de fonksiyon sınırları, yığın durumu ve istisna tablosunun yeri buradadır
struct Frame {
  u64 begin = 0, end = 0;
  u64 lsda = 0;                                     // istisna tablosu; yoksa 0
  u64 cie = 0, cieEnd = 0, code = 0, codeEnd = 0;   // yığını anlatan komutlar: ortak ve fonksiyona özgü
  u32 codeAlign = 1;
  i32 dataAlign = -4;
};
std::vector<Frame> frames(const Image& I);
// pc'deki yığın durumu, girişteki sp'ye göre. false: kayıttan anlaşılmıyor
bool frameAt(const Image& I, const Frame& f, u64 pc, UnwindFrame& out);

// İstisna tablosu (LSDA): korunan aralıklar, hata olunca gidilen yerler, yakalanan tipler
struct Table {
  std::vector<EhBlock> blocks;
  bool valid = false;
};
class Tables {
 public:
  explicit Tables(const Image& I);
  Table read(u64 at, u64 func, u64 begin, u64 end) const;
  std::string typeAt(u64 cell) const;  // tip kaydını gösteren hücre (ya da kaydın kendisi) -> "std::exception"

 private:
  std::string readType(u64 cell) const;

  const Image& I;
  std::unordered_map<u64, const std::string*> iat_;
  mutable std::unordered_map<u64, std::string> types_;
  mutable ReadLimit left_;
};

// Derleyicinin sık çalışmayan kodu ayırdığı parçalar (ad.cold): ait oldukları fonksiyona bağlar
void joinColdParts(Image& I);

// -fstack-protector: denetimi yapan fonksiyonu ve nöbetçi değeri bulur
void findStackGuard(Program& p);

}  // namespace nester::gcc
