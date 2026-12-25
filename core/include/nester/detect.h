// Neşter - bulucular: şifreleme algoritmaları ve incelemeyi zorlaştıran numaralar
#pragma once
#include "nester/map.h"
#include "nester/secrets.h"

namespace nester {

// Sabitlerinden, tablolarından ya da özel komutlarından tanınan algoritma
struct CryptoHit {
  std::string name;         // "AES", "SHA-256", "CRC-32"
  std::string what;         // "S-box tablosu", "yuvarlama sabitleri", "AES-NI komutları"
  const char* group = "";   // "şifreleme", "özet", "sağlama", "kodlama", "sıkıştırma", "rastgele sayı"
  u64 va = 0;               // tablonun ya da ilk komutun yeri
  std::vector<u32> funcs;   // kullanan fonksiyonlar (Program::funcs)
  bool weak = false;        // başka bir amaçla da kullanılıyor olabilir
};
NESTER_API std::vector<CryptoHit> findCrypto(const Program& p, const std::atomic<bool>* cancel = nullptr);

// Programın incelenmesini zorlaştıran bir numara: nerede olduğu ve nasıl çalıştığı
struct Trick {
  enum Kind : u8 {
    Debugger,  // hata ayıklayıcı arıyor
    Machine,   // sanal makine ya da kum havuzu arıyor
    Timing,    // geçen süreye bakıyor
    Hiding,    // ne kullandığını gizliyor
  };
  Kind kind = Debugger;
  std::string title;   // ne yapıyor
  std::string detail;  // nasıl anlaşıldı
  u64 at = 0, func = 0;
  bool weak = false;   // iyi niyetli programlarda da sık görülür
};
NESTER_API const char* trickKindName(Trick::Kind k);
NESTER_API std::vector<Trick> findTricks(const Program& p, const FunctionMap& m, const Secrets* s = nullptr);
// Aynı bulucular, dosya çalışırken görülen çağrılar (fonksiyon, gerçek değerleriyle çağrıları) ve metinler (metin, yeri) üstünde
NESTER_API std::vector<Trick> findLiveTricks(const Program& p, const FunctionMap& m, const std::map<u64, std::vector<CallUse>>& calls, const std::vector<std::pair<std::string, u64>>& texts);

}  // namespace nester
