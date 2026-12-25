// Neşter - derleyicinin dosyada bıraktığı bilgi: sembol tablosu, Go'nun fonksiyon ve tip tabloları, Rust'ın kaynak yolları
#pragma once
#include "nester/pe.h"

namespace nester {

struct BuildInfo {
  enum Lang : u8 { Other, Go, Rust } lang = Other;
  static constexpr i32 kNoArgs = INT32_MIN;
  struct Symbol {
    u64 va = 0;
    u32 size = 0;          // bilinmiyorsa 0
    std::string name;
    std::string file;      // "main.go:42"; bilinmiyorsa boş
    bool func = false;
    bool library = false;  // programın kendi kodu değil: dilin kitaplığı ya da dışarıdan alınan paket
    bool assembly = false; // Go: elle yazılmış makine kodu
    bool wrapper = false;  // Go: derleyicinin ürettiği aktarıcı
    i32 args = kNoArgs;    // Go: yığındaki parametre, sonuç ve saklama yerlerinin baytı
    u64 argInfo = 0;       // Go: parametrelerin yerleri ve boyları (yığın dökümü için bırakılan kayıt)
    u64 record = 0;        // Go: fonksiyon tablosundaki kaydı
  };
  std::vector<Symbol> symbols;       // va'ya göre sıralı, her adreste bir tane
  std::string compiler;              // "Go 1.26.8", "GCC 13.2.0"
  std::vector<std::pair<std::string, std::string>> facts;  // "Modül" -> "github.com/cli/cli/v2"
  std::vector<std::string> packages;                       // "github.com/spf13/cobra v1.8.0"
  std::vector<std::pair<u64, u32>> texts;                  // adres, boy: sıfırla bitmeyen metinlerden verideki başlıklarla bulunanlar
  struct Place {                                           // Rust'ın hata yerleri: "src\main.rs:42:13"
    u64 va = 0;
    std::string text;
  };
  std::vector<Place> places;                               // va'ya göre sıralı

  // Go'nun çalışma zamanı tipleri
  struct GoField {
    std::string name;
    u64 type = 0;
    u32 off = 0;
    bool embedded = false;
  };
  struct GoType {
    u64 va = 0;
    u8 kind = 0;           // reflect.Kind
    u32 size = 0;
    std::string name;      // "main.Hesap", "*os.File", "[]string"
    std::string package;   // tam yolu: "github.com/cli/cli/v2/internal/run"; bilinmiyorsa boş
    u64 elem = 0;          // işaretçi, dilim, dizi, kanal: eleman; map: değer
    u64 key = 0;           // map
    u64 count = 0;         // dizi
    std::vector<GoField> fields;
    std::vector<u64> in, out;  // fonksiyon: parametre ve sonuç tipleri
    bool variadic = false;
    std::vector<std::string> methods;  // arayüz: metotları, tablodaki sırayla
  };
  struct GoMethod {        // tipin kaydındaki metot: fonksiyonun tam tipini verir
    u64 va = 0;
    u64 recv = 0;          // alıcının tipi
    u64 type = 0;          // alıcısız fonksiyon tipi
    bool word = false;     // arayüzden çağrılan biçim: alıcı tek sözcüktür
    std::string name;
  };
  struct GoTable {         // arayüz tablosu (itab): hangi tip hangi arayüz için
    u64 va = 0, iface = 0, type = 0;
  };
  std::vector<GoType> goTypes;       // va'ya göre sıralı
  std::vector<GoMethod> goMethods;   // va'ya göre sıralı, her fonksiyon bir kez
  std::vector<GoTable> goTables;     // va'ya göre sıralı
  int goMinor = 0;                   // 26: Go 1.26; bilinmiyorsa 0
  // Go'nun satır tabloları: kaydın alanları (npcdata, funcID yeri), tabloların ve ek kayıtların başı
  u64 goPcs = 0, goData = 0;
  u32 goCounts = 0, goTail = 0, goInlined = 0;
  struct GoLine {
    u32 end = 0;           // fonksiyonun başına göre, bu adrese kadar
    i32 value = -1;
    bool inlined = false;  // satır tablosunda: kod başka fonksiyondan içine alınmış
  };
  std::vector<GoLine> goValues(const Image& I, u32 table) const;
  // Fonksiyonun satırları. İçine alınmış başka fonksiyonun kodu, çağrıldığı satırda sayılır
  std::vector<GoLine> goLines(const Image& I, const Symbol& s) const;
  static i32 goValue(const std::vector<GoLine>& v, u32 at) {
    const auto it = std::upper_bound(v.begin(), v.end(), at, [](u32 a, const GoLine& l) { return a < l.end; });
    return it == v.end() ? -1 : it->value;
  }
  const GoType* goType(u64 va) const {
    const auto it = std::lower_bound(goTypes.begin(), goTypes.end(), va, [](const GoType& t, u64 v) { return t.va < v; });
    return it != goTypes.end() && it->va == va ? &*it : nullptr;
  }
  const GoMethod* goMethod(u64 va) const {
    const auto it = std::lower_bound(goMethods.begin(), goMethods.end(), va, [](const GoMethod& t, u64 v) { return t.va < v; });
    return it != goMethods.end() && it->va == va ? &*it : nullptr;
  }
  // va'yı içeren fonksiyon sembolü
  const Symbol* inside(u64 va) const {
    auto it = std::upper_bound(symbols.begin(), symbols.end(), va, [](u64 v, const Symbol& s) { return v < s.va; });
    while (it != symbols.begin())
      if (--it; it->func) return va < it->va + std::max<u32>(it->size, 1) ? &*it : nullptr;
    return nullptr;
  }
  const Symbol* symbol(u64 va) const {
    const auto it = std::lower_bound(symbols.begin(), symbols.end(), va, [](const Symbol& s, u64 v) { return s.va < v; });
    return it != symbols.end() && it->va == va ? &*it : nullptr;
  }
};

NESTER_API std::shared_ptr<const BuildInfo> readBuildInfo(const Image& I);
// Geçerli ve okunur UTF-8 mi: Go ve Rust metinlerinin boyunu sınamak için
NESTER_API bool readableText(const u8* p, size_t n);

}  // namespace nester
