// Neşter - paket açıcı: paketlenmiş ya da korunmuş dosyayı emülatörde açar, asıl giriş noktasını bulur, içe aktarma
// tablosunu onarır ve analiz edilebilir yeni bir PE üretir. Dosya gerçek işlemcide hiç çalıştırılmaz.
#pragma once
#include <atomic>

#include "nester/pe.h"

namespace nester {

struct Unpacked {
  enum class State : u8 {
    Plain,    // paketli değil
    Done,     // açıldı
    Partial,  // açıldı ama eksikleri var (notes)
    Failed,   // açılamadı (why)
  };
  State state = State::Plain;
  std::shared_ptr<const Image> img;  // açılmış dosya
  u64 oep = 0;                       // asıl giriş noktası
  u64 insns = 0, apis = 0;           // yürütülen komut ve API çağrısı sayısı
  double seconds = 0;
  std::string why;
  std::vector<std::string> notes;    // olanlar, sırayla
  struct Api {
    std::string dll, name, text;
    u64 from = 0;
    bool known = true;
  };
  std::vector<Api> calls;            // paketleyicinin yaptığı API çağrıları
  std::vector<std::string> messages; // göstermek istediği pencereler
};

using UnpackProgress = std::function<void(float, const std::string&)>;

// Dosya açılınca emülatörde açılması gereken bir paket mi: giriş noktası koruyucunun bölümünde ya da diskte boş bir kod
// bölümü var (çalışınca doldurulacak)
NESTER_API bool packed(const Image& img);

NESTER_API Unpacked unpack(const Image& img, const UnpackProgress& progress = {}, const std::atomic<bool>* cancel = nullptr);

}  // namespace nester
