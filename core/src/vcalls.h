// Neşter - sanal çağrılar: nesnenin geldiği yer, aynı metodu paylaşan tablolar ve x86'da çağrılanın attığı bayt sayısı
#pragma once
#include <functional>

#include "nester/classes.h"
#include "nester/x86.h"

namespace nester {

struct VCall {
  u64 at = 0;                         // çağrı (ya da kuyruk atlaması) komutu
  u64 key = 0;                        // hedefe giden okuma yolu: aynı anahtar aynı metottur
  i32 cls = -1, table = 0, slot = 0;  // this üzerinden çağrılıyorsa sınıfın tablosundaki giriş
};
// Fonksiyondaki dolaylı çağrılardan hedefinin yolu bilinenler, adrese göre sıralı
std::vector<VCall> virtualCalls(const Program& p, const ClassMap* c, const Function& f, const std::unordered_map<u64, i32>& imports);

// Bir sanal metot ve onu geçersiz kılanlar aynı öbektedir: parametreleri ve dönüşleri aynı olmak zorundadır
class VGroups {
 public:
  VGroups(const Program& p, const ClassMap& c);
  int of(int cls, int table, int slot) const;  // yoksa -1
  size_t size() const { return funcs.size(); }
  std::vector<std::vector<u32>> funcs;  // öbek -> Program::funcs sıraları

 private:
  std::vector<std::vector<u32>> first_;  // sınıf, tablo -> ilk düğüm
  std::vector<std::vector<u32>> count_;
  std::vector<i32> group_;  // düğüm -> öbek
};

// x86: imzası bilinmeyen çağrılarda argümanları çağrılan mı temizliyor, kaç bayt? Yığın her dönüşte ve her birleşmede
// dengede olmak zorundadır; denklemler bütün fonksiyonlarda birlikte çözülür, aynı yoldan ulaşılan metotlar aynı sayıyı alır.
// kPopsNoArgs: yığından argüman almayan yardımcı (_ftol...); önündeki push'lar sonraki çağrınındır
enum : i32 { kPopsUnknown = -1, kPopsAlloca = -2, kPopsSehProlog = -3, kPopsSehEpilog = -4, kPopsEhProlog = -5, kPopsNoArgs = -6 };
std::unordered_map<u64, i32> solvePops(const Program& p, const std::vector<std::vector<VCall>>& calls, const std::function<i32(size_t, const x86::Insn&)>& known);

}  // namespace nester
