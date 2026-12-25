// Neşter - hangi kod hangi kaynağı kullanıyor: LoadString, DialogBoxParam, FindResource ... çağrılarının sabit argümanlarından
#pragma once
#include "nester/map.h"

namespace nester {

struct ResourceUse {
  u64 at = 0;         // çağrı komutu
  u32 func = 0;       // Program::funcs
  std::string api;
  std::string type;   // "STRING", "DIALOG", "ICON" ...
  std::string name;   // "103" ya da "AYARLAR"
  std::string text;   // metin tablosundaki metin, pencerenin başlığı; yoksa boş
  i32 index = -1;     // Image::resources; dosyada yoksa -1
};
// Adres sırasıyla
NESTER_API std::vector<ResourceUse> findResourceUses(const Program& p, const FunctionMap& m);

NESTER_API std::string resourceString(const Image& I, u32 id);                     // metin tablosundan; Türkçesi varsa o
NESTER_API std::string dialogTitle(const Image& I, const std::string& name);       // "103" ya da adı

}  // namespace nester
