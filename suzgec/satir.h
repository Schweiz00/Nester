// Neşter - denetim yardımcısının borudan yazdığı satırlar. Alanlar sekmeyle ayrılır; \t \n \r \\ kaçışlıdır, sayılar onaltılıktır.
// Satırları nester_core okur (core/src/sieve.cpp).
//
// Gelen:
//   N adres şimdiki özgün     Neşter'in hedefe yazdığı baytlar: durma noktaları, yamalar
//   G adres boy               Neşter'in hedefte ayırdığı bellek
//   K adres                   hedefte bir iş parçacığı burada başladı (kapanan programda iş parçacıkları artık yoktur)
//   T pid bayraklar           hedef; pid 0: bütün süreçler. s: alt süreçleriyle, d: dökümleri yaz, k: program kapanmak üzere
//   B                         başla
// Giden:
//   S pid üst bit yol durum modül-sayısı süre-ms bilgi       denetlenen süreç. durum: tamam, izin, yok, sure, coktu, hata
//   U pid tür adres boy modül döküm ad=değer ...             bulgu (türler: tara.cpp)
//   Y pid rva boy tür fonksiyon hedef hedef-adı hedef-yeri   son bulgudaki değişiklik. yer: windows, kendi (programın klasörü),
//                                                            baska; boşsa dosyası olmayan kod
//   I biten toplam                                           ilerleme
//   E süreç bulgu süre-ms                                    denetim bitti
#pragma once
#include <cstdint>
#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

namespace nester::sieve {

inline std::string hex(uint64_t v) {
  char b[16];
  int i = 16;
  do b[--i] = "0123456789ABCDEF"[v & 15], v >>= 4;
  while (v);
  return std::string(b + i, (size_t)(16 - i));
}
inline std::string escaped(std::string_view s) {
  std::string r;
  r.reserve(s.size());
  for (char c : s) {
    if (c == '\t') r += "\\t";
    else if (c == '\n') r += "\\n";
    else if (c == '\r') r += "\\r";
    else if (c == '\\') r += "\\\\";
    else if (c) r += c;
  }
  return r;
}
inline std::string line(std::initializer_list<std::string_view> f) {
  std::string r;
  for (auto& s : f) r += (r.empty() ? "" : "\t") + escaped(s);
  return r;
}
inline std::vector<std::string> fields(std::string_view s) {
  std::vector<std::string> v(1);
  for (size_t i = 0; i < s.size(); i++) {
    if (s[i] == '\t') v.emplace_back();
    else if (s[i] == '\\' && i + 1 < s.size()) i++, v.back() += s[i] == 't' ? '\t' : s[i] == 'n' ? '\n' : s[i] == 'r' ? '\r' : s[i];
    else if (s[i] != '\r') v.back() += s[i];
  }
  return v;
}
inline uint64_t num(const std::string& s) { return strtoull(s.c_str(), nullptr, 16); }

}  // namespace nester::sieve
