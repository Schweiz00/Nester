// Detect It Easy'nin imza yazımı: "60E8....$$$$$$$$'metin'**+C3"
#pragma once
#include "nester/common.h"

namespace nester::kural {

struct Part {
  enum Op : u8 { Bytes, Skip, NotNull, Ansi, NotAnsi, NotAnsiNull, AnsiNumber, Find, Rel, Abs } op = Bytes;
  u32 n = 0;  // boy; Rel ve Abs'ta adresin boyu, Find'da aranacak uzaklık
  std::string bytes;
};
struct Pattern {
  std::vector<Part> parts;
  bool ok = false;
  // Aramayı hızlandırmak için: başa göre yeri belli, en uzun sabit bayt dizisi
  int anchor = -1;
  size_t anchorAt = 0;
  size_t length = 0;  // boyu dosyaya göre değişmiyorsa; yoksa 0
};
Pattern parsePattern(std::string_view text);

// Adres <-> dosyadaki yer; bulunamazsa -1
struct Places {
  std::function<i64(u64)> toFile;
  std::function<i64(i64)> toVa;
};
bool matchPattern(const Pattern& p, std::span<const u8> d, i64 at, const Places& w);
// [from, from + size) içindeki ilk yer, yoksa -1. Uzun aramada stop() true dönerse bırakır.
i64 findPattern(const Pattern& p, std::span<const u8> d, i64 from, i64 size, const Places& w, const std::function<bool()>& stop);

}  // namespace nester::kural
