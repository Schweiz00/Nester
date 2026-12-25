// Neşter - kullanıcının tip, ad ve gösterim seçimleri. Değişmez kopya olarak paylaşılır: her düzenleme yenisini üretir,
// arka planda çeviri yapan iş parçacıkları eskisini kullanmayı güvenle sürdürür.
#pragma once
#include "nester/usertypes.h"

namespace nester {

struct NESTER_API Overrides {
  struct Typed {
    std::string text;     // kullanıcının yazdığı tip; boşsa yalnız ad değişmiş
    UserTypes::Type t;    // çözülmüş hâli
    bool ok = false;      // tip artık çözülemiyorsa (tanımı silinmiş) yok sayılır
  };
  struct Local {
    std::string name;
    Typed type;
  };
  std::shared_ptr<const UserTypes> types;                 // tanımlanan yapılar; yoksa boş
  std::map<u64, std::string> protos;                      // fonksiyon -> bildirimi
  std::map<u64, Typed> globals;                           // adres -> tipi
  std::map<std::pair<u64, std::string>, Local> locals;    // fonksiyon, değişkenin anahtarı (Decompiled::vars)
  std::map<std::pair<u64, u64>, std::string> numbers;     // satırın komutu, değer -> biçim (bkz. numberText)

  std::map<u64, std::string> marks;                       // yer imi -> notu (boş olabilir)
  std::map<u64, std::string> tags;                        // fonksiyon -> etiketleri, boşlukla ayrılmış

  struct Stop {               // hata ayıklayıcının durma noktası
    bool on = true;
    bool silent = false;      // durmaz, yalnız günlüğe yazar
    std::string condition;    // x64dbg ifadesi; boşsa her seferinde
    std::string log;
    bool operator==(const Stop&) const = default;
  };
  std::map<u64, Stop> stops;

  bool empty() const { return (!types || types->empty()) && protos.empty() && globals.empty() && locals.empty() && numbers.empty() && marks.empty() && tags.empty() && stops.empty(); }
  const Local* local(u64 func, const std::string& key) const {
    auto it = locals.find({func, key});
    return it == locals.end() ? nullptr : &it->second;
  }
  // va'yı içeren tipli genel değişken
  const Typed* globalAt(u64 va, u64* base = nullptr) const {
    auto it = globals.upper_bound(va);
    if (it == globals.begin()) return nullptr;
    --it;
    if (!it->second.ok || va - it->first >= std::max<u32>(it->second.t.size, 1)) return nullptr;
    if (base) *base = it->first;
    return &it->second;
  }
  // Bütün tip metinlerini yeniden çözer (tanımlar değişince); opaque: bilinen sınıf adları
  void resolve(bool x64, const UserTypes::Opaque& opaque);
};

// Sayının seçilen biçimdeki yazımı. h onaltılık, d onluk (işaretli), u onluk (işaretsiz), b ikilik, o sekizlik, c karakter,
// n tersi (~), =AD doğrudan bu ad. Biçim bu değere uymuyorsa boş.
NESTER_API std::string numberText(u64 value, int size, const std::string& form);
// Bu değerin Windows'taki olası sabit adları: 5 -> ERROR_ACCESS_DENIED, SW_SHOW ...
NESTER_API std::vector<std::string> constantsOf(u64 value);

}  // namespace nester
