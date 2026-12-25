// Neşter - emeğin boşa gitmemesi: eski sürümde verilen adları, yorumları ve tipleri yenisine taşıma; adı verilmiş
// fonksiyonları başka dosyalarda tanıma. İkincisi yalnız bu bilgisayardaki bir dosyada tutulur, dışarı bir şey gönderilmez.
#pragma once
#include "nester/program.h"

namespace nester {

// Belgeler\Neşter: notlar, ayarlar, bilinen fonksiyonlar. NESTER_KLASOR ortam değişkeni başka klasör seçer.
NESTER_API std::wstring userFolder();

struct ProgramDiff;  // nester/diff.h

struct TransferResult {
  size_t functions = 0, data = 0, comments = 0, protos = 0, types = 0, locals = 0;
  size_t total() const { return functions + data + comments + protos + types + locals; }
};

// Bilinen fonksiyonlar dosyası: kodun adresten bağımsız özeti -> kullanıcının verdiği ad
class NESTER_API KnownFunctions {
 public:
  struct Entry {
    std::string name, proto, comment, file;  // file: adın verildiği dosya
    u32 insns = 0;
  };
  static std::wstring path();                                   // Belgeler\Neşter\bilinen.txt
  bool load(const std::wstring& file);
  bool save(const std::wstring& file) const;
  // Programda kullanıcının ad verdiği fonksiyonları ekler. Değişiklik olduysa true.
  bool learn(const Program& p);
  bool forget(u64 hash, const std::string& name);               // adı geri alınan
  const Entry* find(u64 hash) const;
  size_t size() const { return all_.size(); }
  static constexpr u32 kLeast = 10;                             // bundan az komutu olan fonksiyon ayırt edilemez

 private:
  std::map<u64, Entry> all_;
};

}  // namespace nester
