// Dosyadaki tablolar okunurken toplam iş ve bellek sınırı. Kötü niyetli dosyada binlerce kayıt aynı uzun adı ya da aynı dev
// diziyi gösterebilir: birkaç megabaytlık dosya belleği doldurur ya da analizi bitirmez. Sağlam dosyada okunanların toplamı
// dosyanın kendi boyuna yakındır, sınır bunun çok üstündedir.
#pragma once
#include "nester/pe.h"

namespace nester {

struct ReadLimit {
  u64 left;
  static u64 sizeOf(const Image& I) { return I.file.empty() ? I.mem.size() : std::min(I.mem.size(), I.file.size()); }
  explicit ReadLimit(const Image& I, u64 times = 8, u64 extra = 64u << 20) : left(sizeOf(I) * times + extra) {}
  // n: bayt ya da adım. false: sınır doldu, gerisi okunmaz
  bool take(u64 n) {
    if (n > left) return left = 0, false;
    return left -= n, true;
  }
};

}  // namespace nester
