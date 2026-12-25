// Neşter - gizlenmiş metinler: çözücü fonksiyonların ürettikleri, yığında kurulanlar, xor'lanmış veriler, API özetleri
#pragma once
#include "nester/map.h"

namespace nester {

struct HiddenString {
  enum Kind : u8 {
    Built,    // yığında parça parça kuruluyor
    Decoded,  // çözücü fonksiyon üretiyor
    Inline,   // bulunduğu fonksiyonun içinde çözülüyor
    Blob,     // dosyada basit bir anahtarla xor'lanmış duruyor
  };
  Kind kind = Built;
  std::string text;     // UTF-8
  bool wide = false;
  u64 at = 0;           // çözüldüğü yer (çağrı ya da komut); Blob: verinin adresi
  u64 func = 0;         // at'ın bulunduğu fonksiyon
  u64 decoder = 0;      // Decoded, Inline: çözen fonksiyon (Inline'da 0: metnin bulunduğu fonksiyonun kendisi)
  std::string key;      // Blob: anahtar
  bool weak = false;    // Built: derleyici de böyle yazmış olabilir, gizleme amacı belli değil
};
NESTER_API const char* hiddenKindName(HiddenString::Kind k);

// Özetinden tanınan API adı: kod, adı yazmak yerine sayısını karşılaştırıyor
struct HashedName {
  u64 at = 0, func = 0;
  u32 value = 0;
  std::string name, algorithm;
};

// Dosyanın içinde gömülü (açık ya da xor'lanmış) başka bir EXE / DLL
struct EmbeddedFile {
  size_t offset = 0;   // dosyadaki yeri
  u64 va = 0;          // görüntüdeki yeri; yoksa 0
  std::string key;     // boş: açık
  std::vector<u8> data;
};

struct DecoderInfo {
  u64 func = 0;
  u32 sites = 0, solved = 0;  // çağrıldığı ve metnin çözülebildiği yer sayısı
  std::string sample;
};

class NESTER_API Secrets {
 public:
  // Çözücü olabilecek fonksiyonları emülatörde, çağrıldıkları argümanlarla dener. Dosya çalıştırılmaz; API'lerden
  // yalnız bellek ayırma, metin kopyalama ve kilit gibi bilgisayara dokunmayanların karşılığı vardır.
  static std::unique_ptr<Secrets> build(const Program& p, const Signatures& s, const FunctionMap& m,
                                        const Program::Progress& progress = {}, const std::atomic<bool>* cancel = nullptr);

  std::vector<HiddenString> strings;    // adrese göre sıralı
  std::vector<DecoderInfo> decoders;
  std::vector<HashedName> hashes;
  std::vector<EmbeddedFile> files;
  u64 insns = 0;                        // emülatörde yürütülen komut

  // Kodun yanına yazılacak not: çağrı adresi -> "\"kernel32.dll\""
  std::unordered_map<u64, std::string> notes() const;
};

}  // namespace nester
