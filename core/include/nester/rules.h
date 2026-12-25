// Neşter - Detect It Easy kuralları: derleyici, bağlayıcı, kitaplık, paketleyici ve koruyucu tanıma
// Kuralları çalıştıran nester_kural.dll gerektiğinde yüklenir; dosya çalıştırılmaz, yalnız okunur.
#pragma once
#include <atomic>

#include "nester/pe.h"

namespace nester {

struct RuleHit {
  std::string type;     // kuralın yazdığı gibi: "packer", "compiler", "library" ...
  std::string name;     // "UPX"
  std::string version;  // "3.96"
  std::string options;  // "NRV,brute"
  bool guess = false;   // kural kesin değil diyor
  std::string text() const { return name + (version.empty() ? "" : " " + version) + (options.empty() ? "" : " [" + options + "]"); }
};

struct RuleRun {
  std::vector<RuleHit> hits;
  std::vector<std::string> errors;  // çalışmayan kurallar ve nedeni
  size_t rules = 0;                 // çalıştırılan kural sayısı
  double seconds = 0;
  bool cut = false;                 // süre sınırına takıldı; sonuç eksik olabilir
  std::string err;                  // hiç çalışmadıysa nedeni
};

// Yalnız PE dosyalarında, diskteki hâliyle çalışır (I.file)
NESTER_API RuleRun runRules(const Image& I, const std::atomic<bool>* cancel = nullptr);
NESTER_API std::string ruleTypeName(const std::string& type);  // "packer" -> "Paketleyici"
NESTER_API bool ruleShown(const RuleHit& h);                   // işletim sistemi gibi zaten yazılanlar gösterilmez
NESTER_API std::string rulesText(const RuleRun& r);            // satır satır: "  Derleyici: ..."

}  // namespace nester
