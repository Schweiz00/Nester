// Neşter - açılmış paketten yeni PE: emülatör belleğinin dökümü, IAT taraması, paketin araya koyduğu içe aktarma
// yönlendirmelerinin çözülmesi ve yeni içe aktarma tablosu.
#pragma once
#include "winemu.h"

namespace nester {

struct Rebuilt {
  std::vector<u8> file;  // diske yazılabilir PE (bölümler bellekteki düzeniyle)
  std::vector<std::string> notes;
  size_t slots = 0;      // dökümde API adresi tutan hücreler
  size_t stubs = 0;      // çözülüp yerine gerçek çağrı yazılan yönlendirmeler
  size_t unresolved = 0; // yönlendirme sanılıp çözülemeyenler
  size_t apis = 0;       // yeni içe aktarma tablosundaki farklı API sayısı
  std::string why;       // boşsa başarılı
  std::vector<Image::Extra> extra;  // görüntü dışında yazılmış bellek (yığın hariç), sayfa sayfa
  std::vector<Image::Api> apiMap;   // yüklenen DLL'lerin fonksiyonları, adrese göre sıralı
};

// E, asıl giriş noktasında (oep) durmuş olmalı. Emülatörün durumu sonunda eski hâline döner.
Rebuilt rebuild(Emulator& E, FakeWindows& W, const Image& img, u64 oep);

}  // namespace nester
