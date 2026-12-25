// Neşter - kullanıcının analize verdiği kesin bilgiler: nerede fonksiyon başlar ve biter, neresi veridir, hangi fonksiyon
// geri dönmez. Yamalar gibi analizden önce bilinir; değişince dosya yeniden incelenir.
#pragma once
#include "nester/common.h"

namespace nester {

struct Fix {
  enum Place : u8 { None, Func, Inner, Data };
  Place place = None;  // Func: burada fonksiyon başlar. Inner: başlamaz, kod oraya gelen fonksiyonundur. Data: veridir
  i8 returns = -1;     // 1: çağırana döner, 0: dönmez, -1: program karar verir
  u32 size = 0;        // Func: gövdenin boyu (0: kendisi bulur). Data: verinin boyu
  bool operator==(const Fix&) const = default;
  bool empty() const { return place == None && returns < 0; }
};
using Fixes = std::map<u32, Fix>;  // rva -> düzeltme

NESTER_API std::string fixText(const Fix& f, u64 va);   // "burada fonksiyon başlar, 140001234 adresinde biter; geri dönmez"
NESTER_API std::string fixLines(const Fixes& v);        // not dosyasının satırları
NESTER_API Fixes fixesFrom(std::string_view notes);     // not dosyasından

}  // namespace nester
